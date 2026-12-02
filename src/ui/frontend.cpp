#include "ui/frontend.h"

#include "util/codepage.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace iw2::ui {

namespace {
std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool inList(const std::vector<std::string>& l, const std::string& v) {
    for (const auto& s : l)
        if (lower(s) == lower(v)) return true;
    return false;
}
// The open-menu stack (0x4c7e80: list at uiInfo +0x130, count +0x170) holds 16; opening a 17th raises Com_Error(1, "Too many menus
// opened", 0x5819f8) - a drop error in the exe; here the open is refused.
constexpr size_t kMaxOpenMenus = 16;
} // namespace

MenuStack::MenuStack(MenuLibrary& lib, MenuEnv& env) : lib_(lib), env_(env) {
    env_.open = [this](const std::string& n) { open(n); };
    env_.close = [this](const std::string& n) { close(n); };
    env_.closeAll = [this] { closeAll(); };
    env_.setFocus = [this](const std::string& n) {
        // setfocus (0x4c8880): the FIRST item of that name (0x4c7b40, case-insensitive compare 0x43f6d0; none -> "setFocus: could not
        // find widget named '%s'"); Item_SetFocus (0x4c9100) refuses an item that is not visible (window flag 0x04, dvar test) ->
        // "setFocus: error focusing widget '%s' (widget was found but could not accept focus)" and the focus stays.
        if (Menu* m = scriptMenu())
            for (const auto& it : m->items)
                if (lower(it->name) == lower(n)) {
                    if (itemVisible(*it)) setFocusItem(it.get());
                    break;
                }
    };
    env_.setFocusByDvar = [this](const std::string& dvar) {
        // Items with `dvarTest <dvar>` and `focusDvar {values}` get the focus when the dvar value is in the list.
        Menu* m = scriptMenu();
        if (!m) return;
        const std::string v = env_.getCvar ? env_.getCvar(dvar) : std::string();
        for (const auto& it : m->items)
            if (lower(it->dvarTest) == lower(dvar) && inList(it->focusDvar, v)) setFocusItem(it.get());
    };
    env_.showItem = [this](const std::string& n, bool show) {
        if (Menu* m = scriptMenu())
            for (const auto& it : m->items)
                if (it->name == n || (!it->group.empty() && it->group == n)) shownOverrides_.emplace_back(it.get(), show);
    };
    // fadein / fadeout (0x4c7d80): every matching item gets visible | fading-in (0x24, fading-out cleared) or visible | fading-out
    // (0x14, fading-in cleared).
    env_.fadeItem = [this](const std::string& n, bool out) {
        for (const Item* it : matching(n)) {
            auto& r = runtime_[it];
            r.fadingOut = out, r.fadingIn = !out;
            shownOverrides_.emplace_back(it, true);
        }
    };
    // setitemcolor (0x4c7ba0): the named colour of every matching item: backcolor -> item +0x1dc, forecolor -> +0x1cc plus item flag
    // 0xe8 |= 0x10000 (0x4c7c94), bordercolor -> +0x1ec. The 0x10000 flag only decides whether the item background paint (0x4c7346,
    // 0x4c7478) passes the forecolor on or null (white).
    env_.setItemColor = [this](const std::string& n, const std::string& which, const Color& c) {
        for (const Item* it : matching(n)) {
            auto& r = runtime_[it];
            if (which == "forecolor") r.hasFore = true, r.fore = c;
            else if (which == "backcolor") r.hasBack = true, r.back = c;
            else if (which == "bordercolor") r.hasBorder = true, r.border = c;
        }
    };
}

void MenuStack::settleFades() {
    for (auto& [it, r] : runtime_) {
        if (r.fadingOut) shownOverrides_.emplace_back(it, false);
        if (r.fadingIn) {
            // The fade-in of 0x4cc450 ends with alpha = the item's menu fadeClamp (menu +0x234, parsed by 0x4d1760).
            float clamp = 1.0f;
            for (const Menu* m : stack_)
                for (const auto& mi : m->items)
                    if (mi.get() == it) clamp = m->fadeClamp;
            (r.hasFore ? r.fore : r.back)[3] = clamp;
        }
        r.fadingIn = r.fadingOut = false;
    }
}

std::vector<const Item*> MenuStack::matching(const std::string& n) const {
    std::vector<const Item*> out;
    // The menu of the running script (0x4c7f6d, 0x4c7fef: createserver's buttons hide/show items of their own menu while another
    // menu is on top), else the focused menu.
    if (const Menu* m = scriptMenu())
        for (const auto& it : m->items)
            if (lower(it->name) == lower(n) || (!it->group.empty() && lower(it->group) == lower(n))) out.push_back(it.get());
    return out;
}

Color MenuStack::foreColor(const Item& it) const {
    const auto r = runtime_.find(&it);
    return r != runtime_.end() && r->second.hasFore ? r->second.fore : it.foreColor;
}

Color MenuStack::borderColor(const Item& it) const {
    const auto r = runtime_.find(&it);
    return r != runtime_.end() && r->second.hasBorder ? r->second.border : it.borderColor;
}

std::vector<BorderBar> borderBars(int border, float x, float y, float w, float h, float size) {
    std::vector<BorderBar> bars;
    if (border == 1 || border == 2) {
        bars.push_back({x, y, w, size});
        bars.push_back({x, y + h - size, w, size});
    }
    if (border == 1 || border == 3) {
        bars.push_back({x, y, size, h});
        bars.push_back({x + w - size, y, size, h});
    }
    return bars;
}

Color MenuStack::backColor(const Item& it) const {
    const auto r = runtime_.find(&it);
    return r != runtime_.end() && r->second.hasBack ? r->second.back : it.backColor;
}

void MenuStack::paintFade(const Menu& m, const Item& it, bool back) {
    const auto f = runtime_.find(&it);
    if (f == runtime_.end() || (!f->second.fadingIn && !f->second.fadingOut)) return;
    ItemRuntime& r = f->second;
    if (now_ <= r.nextTime) return;
    r.nextTime = now_ + m.fadeCycle;
    Color& c = back ? (r.hasBack ? r.back : (r.back = it.backColor)) : (r.hasFore ? r.fore : (r.fore = it.foreColor));
    (back ? r.hasBack : r.hasFore) = true;
    if (r.fadingOut) {
        c[3] -= m.fadeAmount;
        if (c[3] <= 0.0f) { // flags &= ~0x14: no longer visible, fade done (alpha is left as computed)
            r.fadingOut = false;
            shownOverrides_.emplace_back(&it, false);
        }
    } else {
        c[3] += m.fadeInAmount;
        if (c[3] >= m.fadeClamp) c[3] = m.fadeClamp, r.fadingIn = false;
    }
}

bool MenuStack::open(const std::string& name) {
    // The refused start (docs/spec/mp-ui.md) shows error_popmenu over the create-server screen; its "open main" is skipped once.
    if (errorKeepsScreen_ && name == "main") { errorKeepsScreen_ = false; return true; }
    Menu* m = lib_.find(name);
    if (!m || stack_.size() >= kMaxOpenMenus) return false;
    std::erase(stack_, m);
    stack_.push_back(m);
    focusMenu_ = m; // 0x4cb760: every other menu loses the focus bit, the opened one gets visible + focus
    focus_ = nullptr;
    if (!m->soundLoop.empty() && lower(m->soundLoop) != loopAlias_ && env_.startLoop) {
        loopAlias_ = lower(m->soundLoop);
        env_.startLoop(m->soundLoop);
    }
    runItem(*m, m->onOpen);
    if (!focus_) {
        const auto sel = selectable(*m);
        if (!sel.empty()) setFocusItem(sel.front());
    }
    return true;
}

void MenuStack::resumeLoop() {
    if (!loopAlias_.empty() || !env_.startLoop) return;
    for (auto m = stack_.rbegin(); m != stack_.rend(); ++m)
        if (!(*m)->soundLoop.empty()) {
            loopAlias_ = lower((*m)->soundLoop);
            env_.startLoop((*m)->soundLoop);
            return;
        }
}

void MenuStack::close(const std::string& name) {
    Menu* m = lib_.find(name);
    if (!m) return;
    const auto it = std::find(stack_.begin(), stack_.end(), m);
    if (it == stack_.end()) return;
    const bool hadFocus = focusMenu_ == m; // 0x4c7f90: only the focused menu passes the focus on
    const Item* before = focus_;
    stack_.erase(it);
    // The exe has no explicit stop on close: Menu_Paint (0x4cf92c, 0x4cfb40, 0x4cfd20) re-submits the loop through 0x40fff0 ->
    // 0x4423d0 for every open menu (flag 0xe8 bit 2) with a soundLoop (+0x254), so it ends when the last such menu is gone.
    // The next sweep (0x443510) then stops it, at most one frame later (docs/spec/sound.md); the loop stops at once here.
    if (!loopAlias_.empty() && lower(m->soundLoop) == loopAlias_) {
        bool still = false;
        for (const Menu* o : stack_) still = still || lower(o->soundLoop) == loopAlias_;
        if (!still) {
            loopAlias_.clear();
            if (env_.stopLoop) env_.stopLoop();
        }
    }
    runItem(*m, m->onClose);
    if (hadFocus) {
        // The last remaining menu takes the focus (0x4c8014..0x4c8041), unless the onClose script opened one that already has it.
        if (focusMenu_ == m || std::find(stack_.begin(), stack_.end(), focusMenu_) == stack_.end()) focusMenu_ = stack_.empty() ? nullptr : stack_.back();
        if (focus_ == before) focus_ = nullptr;
    } else if (focus_ && ownerOf(*focus_) == m) {
        focus_ = nullptr;
    }
    if (!stack_.empty() && !focus_ && focusMenu_) {
        const auto sel = selectable(*focusMenu_);
        if (!sel.empty()) setFocusItem(sel.front());
    }
}

void MenuStack::closeAll() {
    // Close-all (0x4c8080): one sweep over the loaded menu table (uiInfo +0x2c, count +0x12c) in load order; each entry goes
    // through close() below (the 0x4c7f90 of the exe), which does nothing for a menu that is not open. Visiting each entry once
    // ends the sweep even when an onClose reopens a menu: a menu behind the sweep stays open, one ahead of it is closed again
    // (the profile popups of ui/playerprofile.menu reopen each other while no profile exists; docs/spec/ui.md).
    for (size_t i = 0; i < lib_.menus().size(); ++i) {
        Menu* m = lib_.menus()[i].get();
        if (std::find(stack_.begin(), stack_.end(), m) != stack_.end()) close(m->name);
    }
}

bool MenuStack::flagVisible(const Item& it) const {
    bool flag = it.visible;
    for (auto o = shownOverrides_.rbegin(); o != shownOverrides_.rend(); ++o)
        if (o->first == &it) { flag = o->second; break; }
    return flag;
}

bool MenuStack::itemVisible(const Item& it) const {
    if (it.ownerDrawFlag && env_.ownerDrawFlagShown && !env_.ownerDrawFlagShown(it.ownerDrawFlag)) return false;
    // show/hide commands set the item's visible flag; the dvarTest/showDvar/hideDvar gate still applies on top (the pause menu
    // has "newgame" and "restart" at the same rect, separated only by sv_running).
    if (!flagVisible(it)) return false;
    if (!it.dvarTest.empty()) {
        const std::string v = env_.getCvar ? env_.getCvar(it.dvarTest) : std::string();
        // 0x4d4070(item, 4): showDvar (flag 0x4) and hideDvar (0x8) share one list (item +0x2cc, parsed by 0x4d2cb0 / 0x4d2ce0) and
        // the dvarTest name (+0x2c4); both must be non-empty. The dvar string is compared case-insensitively with each list entry
        // (";" entries skipped). With showDvar the item shows only when listed; with hideDvar alone it hides when listed. An item
        // with both keys would use the last list read (no shipped menu has both active).
        if (!it.showDvar.empty() && !inList(it.showDvar, v)) return false;
        if (!it.hideDvar.empty() && inList(it.hideDvar, v)) return false;
    }
    return true;
}

std::vector<const Item*> MenuStack::selectable(const Menu& m) const {
    std::vector<const Item*> out;
    for (const auto& it : m.items)
        if ((it->type == 1 || it->type == 4 || it->type == 6 || it->type == 9 || it->type == 16 || it->type == 10 || it->type == 11 || it->type == 12 || it->type == 13 || it->type == 14 || (it->type == 0 && it->ownerDraw && env_.ownerDrawKeyed && env_.ownerDrawKeyed(it->ownerDraw))) && !it->decoration && itemVisible(*it)) out.push_back(it.get());
    return out;
}

namespace {
// Rect_ContainsPoint (0x4c7720): the left and top edges are inside, so are the right and bottom ones.
bool inRect(const Rect& r, float x, float y) { return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h; }
} // namespace

const Menu* MenuStack::ownerOf(const Item& it) const {
    for (const Menu* m : stack_)
        for (const auto& mi : m->items)
            if (mi.get() == &it) return m;
    return nullptr;
}

const Item* MenuStack::itemAt(const Menu& m, float x, float y) const {
    for (const Item* it : selectable(m)) {
        const float ix = m.rect.x + it->rect.x, iy = m.rect.y + it->rect.y;
        if (x >= ix && x < ix + it->rect.w && y >= iy && y < iy + it->rect.h) return it;
    }
    return nullptr;
}

void MenuStack::reset() {
    stack_.clear();
    focus_ = nullptr;
    focusMenu_ = nullptr;
    ctx_ = nullptr;
    routing_ = false;
    lists_.clear();
    listDrag_ = {};
    repeat_ = {};
    editing_ = false;
    editItem_ = nullptr;
    capture_ = nullptr;
    dragItem_ = nullptr;
    dragMenu_ = nullptr;
    shownOverrides_.clear();
    runtime_.clear();
    if (!loopAlias_.empty() && env_.stopLoop) env_.stopLoop();
    loopAlias_.clear();
}

// Focus moved by the pointer or the keys. Item_SetFocus (MP exe 0x53be40) marks the new item focused and runs its onFocus script
// (item +0x2b8) on the menu that owns it; the weapon, team and quick-command menus show and hide their preview items this way.
// The old item's leaveFocus runs first (the difficulty menu hides its description there). TODO(spec): the exact place where the
// exe runs leaveFocus and whether the default focus on menu open also runs onFocus; the focus sound (item focusSound, else the
// global itemFocusSound) is still the fixed "mouse_over" alias played by the callers.
void MenuStack::changeFocus(const Item* it) {
    const Item* old = focus_;
    if (old == it) return;
    if (old && !old->leaveFocus.empty())
        if (const Menu* m = ownerOf(*old)) runItem(*m, old->leaveFocus);
    setFocusItem(it);
    if (it && !it->onFocus.empty())
        if (const Menu* m = ownerOf(*it)) runItem(*m, it->onFocus);
}

const Item* MenuStack::hover(float x, float y, const Menu** owner) const {
    if (owner) *owner = nullptr;
    // 0x4d0060: a focused popup alone gets the pointer; otherwise the open menus from the top down, the first with a hit wins.
    const Menu* fm = focusMenu_;
    if (fm && fm->popup) {
        const Item* it = itemAt(*fm, x, y);
        if (it && owner) *owner = fm;
        return it;
    }
    for (auto m = stack_.rbegin(); m != stack_.rend(); ++m) {
        const Item* it = itemAt(**m, x, y);
        if (!it) continue;
        // 0x4c915c..0x4c9198: an item of a menu that is not the focused one is refused while the pointer is inside the focused
        // menu's rect (and inside its own).
        if (fm && *m != fm && inRect(fm->rect, x, y) && inRect((*m)->rect, x, y)) continue;
        if (owner) *owner = *m;
        return it;
    }
    return nullptr;
}

// 0x4d0170: the menu is visible, the pointer is in its rect and over a visible, non-decoration item. An item whose type is 0 (ANY)
// and that has text counts only inside its text rect (0x4cbae0 returns the rect 0x4cc170 stored at item +0x210: x, y, width and
// height of the label, y lowered by the height when the width is not 0); every other item counts by its full rect. The text rect
// needs the label height (MenuEnv::textHeight); without it the full rect is used.
bool MenuStack::overActiveItem(const Menu& m, float x, float y) const {
    if (!inRect(m.rect, x, y)) return false;
    for (const auto& it : m.items) {
        if (it->decoration || !flagVisible(*it)) continue;
        const float ix = m.rect.x + it->rect.x, iy = m.rect.y + it->rect.y;
        if (it->type == 0 && !it->text.empty() && env_.textWidth && env_.textHeight) {
            const float w = env_.textWidth(*it), h = env_.textHeight(*it);
            const float tx = it->textAlign == 2 ? ix + it->textAlignX - w : it->textAlign == 1 || it->textAlign == 3 ? ix + it->textAlignX - w * 0.5f : ix + it->textAlignX;
            const float ty = iy + it->textAlignY - (w != 0.0f ? h : 0.0f);
            if (x >= tx && x <= tx + w && y >= ty && y <= ty + h) return true;
            continue;
        }
        if (x >= ix && x <= ix + it->rect.w && y >= iy && y <= iy + it->rect.h) return true;
    }
    return false;
}

// 0x4cbd48..0x4cbdaf: a mouse button press while the focused menu is neither a popup nor fullScreen and the pointer is outside its rect.
bool MenuStack::outOfBounds(float x, float y) const {
    const Menu* fm = focusMenu_;
    return fm && !routing_ && !fm->popup && !fm->fullScreen && !inRect(fm->rect, x, y);
}

// Menu_HandleOutOfBounds (0x4cb8e0). Returns the result of delivering the button to the menu under the pointer.
bool MenuStack::routeOutOfBounds(float x, float y, bool back) {
    if (Menu* fm = focusMenu_; fm && fm->outOfBoundsClick) {
        // 0x4c7f50 runs onClose and clears the visible and focus bits; the menu stays listed hidden in the exe (see docs/spec/ui.md).
        std::erase(stack_, fm);
        runItem(*fm, fm->onClose);
        if (focus_ && ownerOf(*focus_) == nullptr) focus_ = nullptr;
        if (focusMenu_ == fm) focusMenu_ = nullptr;
    }
    for (auto m = stack_.rbegin(); m != stack_.rend(); ++m) {
        if (!overActiveItem(**m, x, y)) continue;
        focusMenu_ = *m; // the list order stays; no onOpen
        mouseMove(x, y);
        routing_ = true;
        const bool r = back ? clickBack(x, y) : click(x, y);
        routing_ = false;
        return r;
    }
    if (!focusMenu_ && !stack_.empty()) { // deliberate: the original leaves no focused menu here (docs/spec/ui.md, simplifications)
        focusMenu_ = stack_.back();
        if (!focus_) {
            const auto sel = selectable(*focusMenu_);
            if (!sel.empty()) setFocusItem(sel.front());
        }
    }
    return false;
}

void MenuStack::setFocusItem(const Item* it) {
    focus_ = it;
    if (it && isEditType(it->type)) startEdit(it);
    else editing_ = false;
}

void MenuStack::runItem(const Menu& m, const Script& s) {
    Menu* const prev = ctx_;
    ctx_ = const_cast<Menu*>(&m); // the script's menu context (0x4c7f6d, 0x4c7fef)
    runScript(s, m.name, env_);
    ctx_ = prev;
}

void MenuStack::runItemAction(const Menu& m, const Item& it) {
    // openForGameType / closeForGameType read the dvar of the item whose action runs (MP exe 0x53af80: item +0x2c0).
    const std::string saved = std::exchange(env_.itemDvar, it.dvar);
    runItem(m, it.action);
    env_.itemDvar = saved;
}

void MenuStack::mouseMove(float x, float y) {
    if (dragItem_) {
        dragTo(x);
        return;
    }
    if (listDrag_.item) { // thumb drag (0x4cb100): startPos from the pointer
        listDrag_.mouseY = y;
        const Item& li = *listDrag_.item;
        const int maxScroll = listMaxScroll(li);
        const float range = li.rect.h - 32.0f - 2.0f - 16.0f;
        if (range > 0)
            lists_[&li].startPos = std::clamp(int((y - (listDrag_.menu->rect.y + li.rect.y + 17.0f) - 8.0f) * float(maxScroll) / range), 0, maxScroll);
        return;
    }
    const Menu* owner = nullptr;
    const Item* it = hover(x, y, &owner);
    if (it && it != focus_) {
        changeFocus(it);
        if (env_.play) env_.play("mouse_over"); // alias name of the menu hover sound
    }
    if (it && it->type == 6 && owner) listHover(*owner, *it, x, y);
}

float MenuStack::cvarValue(const Item& it) const {
    const std::string v = env_.getCvar ? env_.getCvar(it.dvar) : std::string();
    if (v.empty()) return it.hasRange ? it.dvarDef : 0.0f; // dvarfloat registers the dvar with its default
    return std::strtof(v.c_str(), nullptr);
}

float MenuStack::sliderTrackX(const Menu& m, const Item& it) const {
    // exe 0x4c9520: with text, the track starts 8 after the text rect (x + w); otherwise at the item rect x.
    const float x = m.rect.x + it.rect.x;
    if (it.text.empty()) return x;
    return x + it.textAlignX + (env_.textWidth ? env_.textWidth(it) : 0.0f) + 8.0f;
}

float MenuStack::sliderFraction(const Item& it) const {
    if (it.dvarMax == it.dvarMin) return 0.0f;
    const float v = std::clamp(cvarValue(it), it.dvarMin, it.dvarMax);
    return (v - it.dvarMin) / (it.dvarMax - it.dvarMin);
}

float MenuStack::valueTextX(const Menu& m, const Item& it) const {
    // The value starts 8 after the end of the label's text rect (SP 0x4cd29d: textRect.x + textRect.w + 8, 0 without a label).
    // The text rect (0x4cc170) starts at textalignx for left alignment, textalignx - w for right (2) and textalignx - w / 2
    // for center (1, 3), so a right-aligned label puts every value at the same column (serverinfo_dm.menu:71-104).
    // 0x4cc170: for a centred (1) edit-family item (types 4, 9, 16, 17, 18) with a dvar, the width used for centring also counts the
    // width of the dvar's current value (0x4c3720), so label and value are centred together; the label's own width stays the
    // value's offset. (The exe adds a caller-supplied string for alignment 3; no caller passes one.) TODO(spec): the other
    // addition there, for an ownerdraw (type 8) item with alignment 1 or 2, is a width from 0x4c3f40 not yet identified.
    const float x = m.rect.x + it.rect.x + it.textAlignX;
    float vx = x;
    if (!it.text.empty()) {
        const float w = env_.textWidth ? env_.textWidth(it) : 0.0f;
        float cw = w;
        if (it.textAlign == 1 && !it.dvar.empty() && env_.textWidth && env_.getCvar &&
            (it.type == 4 || it.type == 9 || it.type == 16 || it.type == 17 || it.type == 18)) {
            Item val;
            val.textScale = it.textScale;
            val.textFont = it.textFont;
            val.text = env_.getCvar(it.dvar);
            cw += env_.textWidth(val);
        }
        const float start = it.textAlign == 2 ? x - w : it.textAlign == 1 || it.textAlign == 3 ? x - cw * 0.5f : x;
        vx = start + w + 8.0f;
    }
    // A decimal field that shows the value of a slider (same dvar, same row; options_look "Mouse sensitivity") lies right of the
    // slider's track. The shipped layout puts the field's rect start inside the 96-wide track (the track starts after the label
    // column), which drew the number over the track's end; the value is moved to 8 after the track end then.
    // TODO(spec): the original's own placement of this field is not traced (deliberate deviation for readability).
    if (it.type == 17 && !it.dvar.empty())
        for (const auto& o : m.items) {
            if (o->type != 10 || !o->hasRange || o->dvar != it.dvar || std::fabs(o->rect.y - it.rect.y) > 0.01f) continue;
            const float tx = sliderTrackX(m, *o);
            if (vx >= tx && vx < tx + kSliderTrackWidth) vx = tx + kSliderTrackWidth + 8.0f;
        }
    return vx;
}

// Index of the dvar's string in the item's dvarStrList (exe 0x4ca370: case-insensitive compare 0x43f6d0, no match = 0).
size_t MenuStack::strIndex(const Item& it) const {
    std::string cur = env_.getCvar ? env_.getCvar(it.dvar) : std::string();
    auto low = [](std::string x) { for (auto& c : x) c = char(std::tolower(static_cast<unsigned char>(c))); return x; };
    cur = low(cur);
    for (size_t i = 0; i < it.strList.size(); ++i)
        if (low(it.strList[i].second) == cur) return i;
    return 0;
}

std::string MenuStack::valueLabel(const Item& it) const {
    if (it.ownerDraw && env_.ownerDrawText) {
        const std::string t = env_.ownerDrawText(it.ownerDraw);
        if (!t.empty()) return t;
    }
    if (it.type == 11) return cvarValue(it) == 0.0f ? "EXE_NO" : "EXE_YES";
    if (it.type == 17) { // exe 0x4cd0e0: a float dvar is printed with "%.*f", precision 2 (0x42f3e0)
        // 0x4cd0e0 formats only a dvar whose type byte (+6) is 1 (float); any other dvar type, or a missing dvar, leaves the label empty
        // (0x4cd13e). The language id is the value of dvar loc_language (pointer 0xc4d2ec, registered at 0x4968a2..0x4968df, int 0..14),
        // which env_.language mirrors. The port's cvars carry no type, so a numeric dvar (or the unset default) is formatted and other
        // strings are shown as they are (a deliberate difference).
        const std::string raw = env_.getCvar ? env_.getCvar(it.dvar) : std::string();
        char* end = nullptr;
        double v = std::strtod(raw.c_str(), &end);
        if (raw.empty()) v = double(cvarValue(it));
        else if (end == raw.c_str() || *end) return raw;
        char buf[64];
        std::snprintf(buf, sizeof buf, "%.2f", v);
        std::string s = buf;
        const int lang = env_.language ? env_.language() : 0;
        if (lang == 1 || lang == 2 || lang == 3 || lang == 4 || lang == 6 || lang == 7 || lang == 14) // 0x42f410..0x42f429
            if (const size_t dot = s.find('.'); dot != std::string::npos) s[dot] = ',';
        return s;
    }
    if (it.type == 13) { // exe 0x4cd720: the domain string of the enum dvar at the item's current index
        if (it.enumList.empty()) return "<dvarEnumList not set>";
        if (!env_.enumValues) return "<not an enum dvar>";
        const auto names = env_.enumValues(it.enumList);
        // 0x4ca510: atoi of the dvar's string; outside 0..count-1 the domain is searched for that string (case-insensitive,
        // 0x43f6d0), no match gives index 0.
        const std::string raw = env_.getCvar ? env_.getCvar(it.dvar) : std::string();
        int i = std::atoi(raw.c_str());
        if (i < 0 || size_t(i) >= names.size()) {
            i = 0;
            auto low = [](std::string v) { for (char& ch : v) ch = char(std::tolower(static_cast<unsigned char>(ch))); return v; };
            for (size_t k = 0; k < names.size(); ++k)
                if (low(names[k]) == low(raw)) { i = int(k); break; }
        }
        return names.empty() ? std::string() : names[size_t(i)];
    }
    if (it.type == 12 && !it.strList.empty()) return it.strList[strIndex(it)].first;
    if (it.type == 12 && !it.floatList.empty()) {
        const float v = cvarValue(it);
        for (const auto& e : it.floatList)
            if (e.second == v) return e.first;
        return it.floatList.front().first; // exe 0x4ca370: no match -> index 0
    }
    return {};
}

void MenuStack::dragTo(float x) {
    if (!dragItem_ || !dragMenu_) return;
    // exe 0x4cafb0: fraction = clamp((x - (trackX + 6)) / 84), value = min + fraction * (max - min), set as "%g".
    const float f = std::clamp((x - (sliderTrackX(*dragMenu_, *dragItem_) + 6.0f)) / 84.0f, 0.0f, 1.0f);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", double(dragItem_->dvarMin + f * (dragItem_->dvarMax - dragItem_->dvarMin)));
    if (env_.setCvar) env_.setCvar(dragItem_->dvar, buf);
}

// One activation of a widget: step +1/-1 for YESNO/MULTI, a pointer press for SLIDER (mouseX in virtual pixels).
bool MenuStack::activate(const Menu& m, const Item& it, int step, float mouseX, bool pointer) {
    // Ownerdraw items take their keys in the ownerdraw key handler (MP exe 0x533b70 for UI_NETGAMETYPE).
    if (it.ownerDraw && env_.ownerDrawKey && env_.ownerDrawKey(it.ownerDraw, step)) return true;
    if (it.type == 11) { // exe 0x4ca270: dvar = (dvar == 0), written as "%i"
        if (env_.setCvar) env_.setCvar(it.dvar, cvarValue(it) == 0.0f ? "1" : "0");
        return true;
    }
    if (it.type == 12 && !it.strList.empty()) { // string list: same stepping, the dvar gets the value string
        const int n = int(it.strList.size());
        const int next = ((int(strIndex(it)) + step) % n + n) % n;
        if (env_.setCvar) env_.setCvar(it.dvar, it.strList[size_t(next)].second);
        return true;
    }
    if (it.type == 12 && !it.floatList.empty()) { // exe 0x4ca640 / 0x4ca5e0: next/previous list value, wrapping
        const int n = int(it.floatList.size());
        const float v = cvarValue(it);
        int cur = 0;
        for (int i = 0; i < n; ++i)
            if (it.floatList[size_t(i)].second == v) {
                cur = i;
                break;
            }
        const int next = ((cur + step) % n + n) % n;
        char buf[64];
        std::snprintf(buf, sizeof buf, "%g", double(it.floatList[size_t(next)].second));
        if (env_.setCvar) env_.setCvar(it.dvar, buf);
        return true;
    }
    if (it.type == 13) { // exe 0x4ca6f0: next/previous domain entry (0x4ca5e0), dvar set as "%i"
        const int n = env_.enumValues && !it.enumList.empty() ? int(env_.enumValues(it.enumList).size()) : 0;
        if (n == 0) return false;
        const int next = ((int(cvarValue(it)) + step) % n + n) % n;
        if (env_.setCvar) env_.setCvar(it.dvar, std::to_string(next));
        return true;
    }
    if (it.type == 14) { // exe 0x4ce100: Enter / mouse1 on a BIND item starts the capture
        capture_ = &it;
        return true;
    }
    if (it.type == 10 && it.hasRange) {
        if (pointer) { // exe 0x4cb323: a mouse key sets the value from the pointer; dragging starts on the thumb (0x4cb100)
            dragItem_ = &it;
            dragMenu_ = &m;
            dragTo(mouseX);
        } else { // exe 0x4cb261: arrow keys move by (max - min) * 0.05, clamped
            const float v = std::clamp(cvarValue(it) + float(step) * (it.dvarMax - it.dvarMin) * 0.05f, it.dvarMin, it.dvarMax);
            char buf[64];
            std::snprintf(buf, sizeof buf, "%g", double(v));
            if (env_.setCvar) env_.setCvar(it.dvar, buf);
        }
        return true;
    }
    return false;
}

bool MenuStack::click(float x, float y) {
    if (outOfBounds(x, y)) return routeOutOfBounds(x, y, false);
    // The press goes to the focused menu's item under the pointer (0x4cbf63..0x4cbfc9).
    const Menu* m = focusMenu_;
    const Item* it = m ? itemAt(*m, x, y) : nullptr;
    if (!it) return false;
    if (focus_ != it) changeFocus(it);
    if (m && it->type == 6) { // list: scrollbar zones or a row (sounds come from the item's own scripts)
        const int zone = listZone(*m, *it, x, y);
        if (zone) {
            listMouse(*m, *it, zone, y);
            if (zone == 0x400) listDrag_ = {it, m, y};
            else if (zone & 0x300) repeat_ = {it, m, zone, now_ + 500, 500, now_};
        } else {
            listHover(*m, *it, x, y);
            ListState& st = lists_[it];
            const ListLayout lay = listLayout(*it);
            const int count = env_.feederCount ? env_.feederCount(it->feeder) : 0;
            // 0x4c9c60, mouse key without a scrollbar zone: a second click within 300 ms on the selected, visible row runs doubleclick.
            if (now_ < st.lastClick && !it->doubleClick.empty() && st.cursor == st.hover && st.hover < lay.endPos && st.hover >= st.startPos)
                runItem(*m, it->doubleClick);
            st.lastClick = now_ + 300;
            if (st.cursor != st.hover) {
                if (st.cursor < 0) st.cursor = st.hover;
                if (st.hover < count) st.cursor = st.hover;
                if (env_.feederSelect && st.cursor >= 0 && st.cursor < count) env_.feederSelect(it->feeder, st.cursor);
            }
        }
        return true;
    }
    if (m && isEditType(it->type)) { // Menu_HandleKey mouse1 (0x4cbf6e..0x4cbfc9): a text-like item starts editing
        startEdit(it);
        return true;
    }
    if (env_.play) env_.play("mouse_click");
    if (m) {
        if (it->type == 1) runItemAction(*m, *it);
        else activate(*m, *it, 1, x, true);
    }
    return true;
}

bool MenuStack::clickBack(float x, float y) {
    if (outOfBounds(x, y)) return routeOutOfBounds(x, y, true);
    const Menu* m = focusMenu_;
    const Item* it = m ? itemAt(*m, x, y) : nullptr;
    if (!it || it->type != 12) return false;
    setFocusItem(it);
    if (env_.play) env_.play("mouse_click");
    activate(*m, *it, -1, x, false);
    return true;
}

void MenuStack::captureKey(const std::string& name) {
    if (!capture_) return;
    // exe 0x4ce156: flag 0x400 keys and the console key (0x60) are swallowed; Escape (0x1b) ends the capture; Del (0x7f)
    // clears the command's keys (0x4ce1ea); any other key is bound (0x4ce215..0x4ce257).
    if (name == "GRAVE" || name == "`") return;
    if (name == "ESCAPE") {
        capture_ = nullptr;
        return;
    }
    if (env_.bindKey) env_.bindKey(capture_->dvar, name == "DEL" ? std::string() : name);
    capture_ = nullptr;
}

bool MenuStack::execKey(char ch) {
    Menu* m = top();
    if (!m || capture_) return false;
    const char lc = char(std::tolower(static_cast<unsigned char>(ch)));
    for (const auto& [k, script] : m->execKeys)
        if (!k.empty() && char(std::tolower(static_cast<unsigned char>(k[0]))) == lc) {
            runItem(*m, script);
            return true;
        }
    return false;
}

bool MenuStack::fullScreenOpen() const {
    return std::any_of(stack_.begin(), stack_.end(), [](const Menu* m) { return m->fullScreen; });
}

int MenuStack::intermissionEscape() {
    if (fullScreenOpen()) return 0; // tested once, before the presses (0x4cb817)
    for (int i = 0; i < kIntermissionEscPresses; ++i) key(Key::Escape); // key 0x1b, down (0x4cb820..0x4cb83b -> 0x538380)
    return kIntermissionEscPresses;
}

void MenuStack::key(Key k) {
    Menu* m = focusMenu_;
    if (!m) return;
    if (capture_) return;
    if (editing_ && editItem_ && focus_ == editItem_ && editKey(*m, k)) return;
    if (focus_ && focus_->type == 6 && listKey(*m, *focus_, k)) return;
    if (k == Key::Backspace || k == Key::Delete || k == Key::Home || k == Key::End || k == Key::Insert || k == Key::PageUp ||
        k == Key::PageDown || k == Key::WheelUp || k == Key::WheelDown)
        return;
    if (k == Key::Escape) {
        // UI_KeyEvent (0x4c63c0) on ESC down: when no open visible menu is fullScreen (0x4cf6a0, menu +0x214) and the focused menu has
        // no onESC (+0x24c), the menu table is swept once (0x4c8080, closeAll below); otherwise the key goes to the menu handler
        // (0x4cbf2a), which runs onESC if set (nothing for a fullScreen menu without one, e.g. main). After closing the last menu the exe also clears the
        // UI key catcher and, when the byte behind pointer 0x59b724 is 0, sets cl_paused to 0 (0x4c6455); the port has no key catcher
        // and its caller owns cl_paused (uiScript ingameclose clears it, menurun.cpp).
        if (m->onEsc.empty() && !fullScreenOpen()) closeAll();
        else runItem(*m, m->onEsc);
        return;
    }
    const auto sel = selectable(*m);
    if (sel.empty()) return;
    const auto at = std::find(sel.begin(), sel.end(), focus_);
    if (k == Key::Enter || k == Key::Left || k == Key::Right) {
        if (at == sel.end()) return;
        const Item& it = **at;
        if (it.type == 1) {
            if (k == Key::Enter) runItemAction(*m, it);
        } else if (it.type == 10) {
            if (k != Key::Enter) activate(*m, it, k == Key::Right ? 1 : -1, 0, false);
        } else {
            activate(*m, it, k == Key::Left ? -1 : 1, 0, false); // exe 0x4ca5e0: Enter/right -> next, left -> previous
        }
        return;
    }
    size_t i = 0;
    if (at != sel.end()) i = k == Key::Down || k == Key::Tab ? size_t(at - sel.begin() + 1) % sel.size() : (size_t(at - sel.begin()) + sel.size() - 1) % sel.size();
    changeFocus(sel[i]);
    if (env_.play) env_.play("mouse_over");
}

} // namespace iw2::ui

namespace iw2::ui {

void MenuStack::release() {
    dragItem_ = nullptr;
    listDrag_ = {};
    repeat_ = {};
}

// Scrollbar button auto-repeat (0x4cb100): the first repeat 500 ms after the press, then every `interval`, which starts at 500 and
// drops by 40 every 150 ms while it is above 20.
void MenuStack::tick(int nowMs) {
    now_ = nowMs;
    if (!repeat_.item) return;
    while (repeat_.interval > 20 && now_ - repeat_.lastDrop >= 150) {
        repeat_.interval -= 40;
        repeat_.lastDrop += 150;
    }
    if (now_ >= repeat_.nextFire) {
        listMouse(*repeat_.menu, *repeat_.item, repeat_.zone, 0);
        repeat_.nextFire = now_ + repeat_.interval;
    }
}

MenuStack::ListState MenuStack::listState(const Item& it) const {
    const auto f = lists_.find(&it);
    return f == lists_.end() ? ListState{} : f->second;
}

int MenuStack::listVisible(const Item& it) const { return it.elementHeight > 0 ? int(it.rect.h / it.elementHeight) : 0; }

int MenuStack::listMaxScroll(const Item& it) const {
    const int count = env_.feederCount ? env_.feederCount(it.feeder) : 0;
    return std::max(0, count - listVisible(it) + 1);
}

// 0x4ce280: rows from startPos while the remaining height (h - 2, minus elementHeight per row) allows; the row that leaves less
// than one element height is the last one drawn (it sets the padding); a list that runs out of rows leaves endPos one past the last.
MenuStack::ListLayout MenuStack::listLayout(const Item& it) const {
    ListLayout l;
    const ListState st = listState(it);
    l.first = l.endPos = st.startPos;
    if (it.elementHeight <= 0) return l;
    const int count = env_.feederCount ? env_.feederCount(it.feeder) : 0;
    float size = it.rect.h - 2.0f;
    for (int r = st.startPos; r < count; ++r) {
        ++l.rows;
        size -= it.elementHeight;
        if (size < it.elementHeight) {
            l.drawPadding = int(it.elementHeight - size);
            break;
        }
        ++l.endPos;
    }
    return l;
}

float MenuStack::listThumbY(const Menu& m, const Item& it) const {
    const float y = m.rect.y + it.rect.y;
    // 0x4c9480: while dragged the thumb is drawn at pointerY - 8 as long as ftol(y+17)+8 <= pointerY <= ftol(y+h-34)+8, else at the startPos position.
    if (listDrag_.item == &it) {
        const int lo = int(y + 17.0f) + 8, hi = int(y + it.rect.h - 32.0f - 2.0f) + 8;
        const int my = int(listDrag_.mouseY);
        if (my >= lo && my <= hi) return float(my - 8);
    }
    const int maxScroll = listMaxScroll(it);
    const float step = maxScroll > 0 ? (it.rect.h - 32.0f - 2.0f - 16.0f) / float(maxScroll) : 0.0f;
    return float(int(float(listState(it).startPos) * step + y + 17.0f)); // 0x4c93a0
}

int MenuStack::listZone(const Menu& m, const Item& it, float px, float py) const {
    const float ax = m.rect.x + it.rect.x + it.rect.w - 16.0f, y = m.rect.y + it.rect.y, h = it.rect.h;
    if (px < ax || px >= ax + 16.0f) return 0;
    const float thumb = listThumbY(m, it);
    if (py >= y && py < y + 16.0f) return 0x100;
    if (py >= y + h - 16.0f && py < y + h) return 0x200;
    if (py >= thumb && py < thumb + 16.0f) return 0x400;
    if (py >= y + 16.0f && py < thumb) return 0x800;
    if (py >= thumb + 16.0f && py < y + h - 16.0f) return 0x1000;
    return 0;
}

// 0x4c9880: pointer in the row area {x, y, w - 16, h - drawPadding} (no scrollbar zone): hover row = (y - 2 - top) / elementHeight +
// startPos, at most endPos.
void MenuStack::listHover(const Menu& m, const Item& it, float px, float py) {
    if (listZone(m, it, px, py) || it.elementHeight <= 0) return;
    const float x = m.rect.x + it.rect.x, y = m.rect.y + it.rect.y;
    const ListLayout lay = listLayout(it);
    if (px < x || px >= x + it.rect.w - 16.0f || py < y || py >= y + it.rect.h - float(lay.drawPadding)) return;
    ListState& st = lists_[&it];
    st.hover = std::min(int((py - 2.0f - y) / it.elementHeight) + st.startPos, lay.endPos);
}

// Scrollbar buttons of a mouse press (0x4c9c60 with the zone flags set).
void MenuStack::listMouse(const Menu&, const Item& it, int zone, float) {
    ListState& st = lists_[&it];
    const int vis = listVisible(it), maxScroll = listMaxScroll(it);
    if (zone & 0x100) st.startPos = std::max(0, st.startPos - 1);
    else if (zone & 0x200) st.startPos = std::min(maxScroll, st.startPos + 1);
    else if (zone & 0x800) st.startPos = std::max(0, st.startPos - vis);
    else if (zone & 0x1000) st.startPos = std::min(maxScroll, st.startPos + vis);
}

void MenuStack::listClampVisible(const Item& it, ListState& st) const {
    const int vis = listVisible(it);
    st.startPos = std::min(st.startPos, st.cursor);
    if (vis > 0 && st.cursor >= st.startPos + vis) st.startPos = st.cursor - vis + 1;
}

// Vertical listbox keys (0x4c9c60): up/down (and the wheel) move the selection, Home/End/PageUp/PageDown jump; the selection stays
// visible and the feeder is told. Checked against 0x4c9ee2 (PageDown), 0x4c9f54 (PageUp), 0x4c9f7b (End) and 0x4c9fe1 (Home):
// PageDown/PageUp move the cursor by the visible row count (clamped to 0..count-1) and the first shown row follows; End puts the
// cursor on the last row and scrolls so it is the bottom one; Home resets both.
bool MenuStack::listKey(const Menu&, const Item& it, Key k) {
    ListState& st = lists_[&it];
    const int count = env_.feederCount ? env_.feederCount(it.feeder) : 0;
    const int vis = listVisible(it);
    if (it.notSelectable) { // 0x4c9c60 with def+0x108 set: the keys move startPos only
        const int maxScroll = listMaxScroll(it);
        switch (k) {
        case Key::Up:
        case Key::Left:
        case Key::WheelUp: st.startPos = std::max(st.startPos - 1, 0); break;
        case Key::Down: // 0x4c9d9a: clamped to count - 1
        case Key::WheelDown: st.startPos = std::min(st.startPos + 1, count - 1); break;
        case Key::Right: st.startPos = std::min(st.startPos + 1, maxScroll); break; // 0x4ca166
        case Key::PageUp: st.startPos = std::max(st.startPos - vis, 0); break;
        case Key::PageDown: st.startPos = std::min(st.startPos + vis, maxScroll); break;
        case Key::Home: st.startPos = 0; break;
        case Key::End: st.startPos = maxScroll; break;
        default: return false;
        }
        return true;
    }
    int cur = st.cursor;
    switch (k) {
    case Key::Up:
    case Key::Left: // 0x9a/0xb7/0xce go to the same code as Up/Down (0x4ca183 / 0x4ca0e5)
    case Key::WheelUp: --cur; break;
    case Key::Down:
    case Key::Right:
    case Key::WheelDown: ++cur; break;
    case Key::PageUp: cur -= vis; break;
    case Key::PageDown: cur += vis; break;
    case Key::Home: cur = 0; st.startPos = 0; break;
    case Key::End: cur = count - 1; break;
    default: return false;
    }
    st.cursor = std::clamp(cur, 0, std::max(count - 1, 0));
    listClampVisible(it, st);
    if (env_.feederSelect && count > 0) env_.feederSelect(it.feeder, st.cursor);
    return true;
}

// Menu_SetFeederSelection (0x4cf5b0) on the open menu: every list of that feeder gets the selection; row 0 resets the scroll,
// a row above the first shown one scrolls up to it.
void MenuStack::setFeederSelection(int feeder, int row) {
    // The profile scripts (0x4c4c42..0x4c4c7f) walk the open menus from the top of the stack down and select in each one
    // (a popup may be on top of the list's menu). The exe only visits menus whose flag word 0xe8 bit 2 (visible) is set; Menu_Open
    // sets bits 1 and 2 (0x4cb7e0, orl 6), so every menu on this stack qualifies.
    for (size_t mi = stack_.size(); mi-- > 0;) {
        Menu* m = stack_[mi];
        for (const auto& itp : m->items) {
            if (itp->type != 6 || itp->feeder != feeder) continue;
            ListState& st = lists_[itp.get()];
            st.cursor = row;
            if (env_.feederSelect) env_.feederSelect(feeder, row);
            if (row == 0) st.hover = st.startPos = 0;
            else if (row < st.startPos) st.startPos = row;
        }
    }
}

void MenuStack::startEdit(const Item* it) {
    editing_ = true;
    editItem_ = it;
    editCursor_ = 0;
    editOffset_ = 0;
    overstrike_ = true;
}

// "^N" colour code at i: '^' followed by a digit 0..9 (0x4d41c0: not '^', not NUL).
static bool isColorCode(const std::string& s, int i) {
    return i >= 0 && i + 1 < int(s.size()) && s[size_t(i)] == '^' && s[size_t(i) + 1] >= '0' && s[size_t(i) + 1] <= '9';
}

// 0x4d41c0: moves the edit cursor by n visible characters, colour code pairs count for nothing. n > 0 (right): skip the codes at the cursor,
// stop at the end of the text, else step one character and repeat; n <= 0 (left): while the cursor is above 0, a code pair right before it is
// skipped for free, any other character costs one step.
int MenuStack::editStep(const std::string& s, int cur, int n) {
    if (n > 0) {
        while (true) {
            while (isColorCode(s, cur)) cur += 2;
            if (cur >= int(s.size())) return cur;
            ++cur;
            if (--n == 0) return cur;
        }
    }
    while (cur != 0 && n != 0) {
        if (cur >= 2 && isColorCode(s, cur - 2)) cur -= 2;
        else --cur, ++n;
    }
    return cur;
}

void MenuStack::editStore(const Item& it, const std::string& v) {
    if (env_.setCvar) env_.setCvar(it.dvar, v);
    // 0x4ca7e0: the paint offset never passes the cursor and never lags more than maxPaintChars visible characters behind it.
    if (editOffset_ > editCursor_) editOffset_ = editCursor_;
    else if (it.maxPaintChars > 0) editOffset_ = std::max(editOffset_, editStep(v, editCursor_, -it.maxPaintChars));
}

void MenuStack::moveFocus(const Menu& m, int dir) {
    const auto sel = selectable(m);
    if (sel.empty()) return;
    const auto at = std::find(sel.begin(), sel.end(), focus_);
    size_t i = 0;
    if (at != sel.end()) i = dir > 0 ? size_t(at - sel.begin() + 1) % sel.size() : (size_t(at - sel.begin()) + sel.size() - 1) % sel.size();
    changeFocus(sel[i]);
    if (env_.play) env_.play("mouse_over");
}

// Text field keys (0x4ca820). Enter runs the item's `accept` script and ends editing, Escape ends editing and still reaches the
// menu's onESC (returns false); Tab/Down and Up move the focus (0x4cb560 / 0x4cb480).
bool MenuStack::editKey(const Menu& m, Key k) {
    const Item& it = *editItem_;
    std::string s = env_.getCvar ? env_.getCvar(it.dvar) : std::string();
    const int len = int(s.size());
    editCursor_ = std::clamp(editCursor_, 0, len);
    switch (k) {
    case Key::Escape: editing_ = false; return false;
    case Key::Enter: editing_ = false; runItem(m, it.accept); return true;
    case Key::Left: editCursor_ = editStep(s, editCursor_, -1); break; // 0x4cad02
    case Key::Right: editCursor_ = editStep(s, editCursor_, 1); break; // 0x4cad6a
    case Key::Home: editCursor_ = 0; editOffset_ = 0; break;
    case Key::End: editCursor_ = len; break;
    case Key::Insert: overstrike_ = !overstrike_; return true;
    case Key::Backspace: // 0x4ca8c0: removes the character before the cursor, then the cursor steps left by one visible character on the new text
        if (editCursor_ > 0) {
            s.erase(size_t(editCursor_ - 1), 1);
            editCursor_ = editStep(s, editCursor_, -1);
            editStore(it, s);
        }
        return true;
    case Key::Delete:
        if (editCursor_ < len) {
            s.erase(size_t(editCursor_), 1);
            editStore(it, s);
        }
        return true;
    case Key::Down:
    case Key::Tab: moveFocus(m, 1); return true;
    case Key::Up: moveFocus(m, -1); return true;
    default: return false;
    }
    editStore(it, s);
    return true;
}

// Printable characters (0x4ca820, flag 0x400 events): VALIDFILEFIELD only takes [A-Za-z0-9_-] (0x43f670); an insert needs room
// (maxChars, 0 = none, at most 0xff), overstrike replaces the character under the cursor.
void MenuStack::textInput(const std::string& text) {
    if (!editItem()) return;
    const Item& it = *editItem_;
    // The exe accepts any character code >= 0x20 (0x4ca993) and stores its low byte (0x4caa5a): it gets the typed character
    // as one byte of the ANSI code page (Win32 char message), the same bytes the localized strings and the fonts use. The port
    // receives UTF-8 text and converts it to the language's code page first (util/codepage.h).
    const std::string bytes = util::utf8ToCodePage(text, textCodePage_);
    for (unsigned char c : bytes) {
        if (c < 0x20 || c == 0x7f) continue;
        if (it.type == 16 && !(std::isalnum(c) || c == '_' || c == '-')) continue;
        if (it.type == 9 && !std::isdigit(c)) continue; // NUMERICFIELD: digits only (SP exe 0x4ca9aa -> 0x43f620)
        std::string s = env_.getCvar ? env_.getCvar(it.dvar) : std::string();
        const int len = int(s.size());
        editCursor_ = std::clamp(editCursor_, 0, len);
        if (!overstrike_) {
            if (len >= 0xff || (it.maxChars > 0 && len >= it.maxChars)) continue;
            s.insert(size_t(editCursor_), 1, char(c));
        } else {
            if (it.maxChars > 0 && editCursor_ >= it.maxChars) continue;
            if (editCursor_ < len) s[size_t(editCursor_)] = char(c);
            else s.push_back(char(c));
        }
        editCursor_ = editStep(s, editCursor_, 1); // 0x4caa9b
        editStore(it, s);
    }
}

} // namespace iw2::ui
