// iw2view client: buildHud, which assembles the HUD and menu overlay of a frame, and its menu layer.
#include "client_hud.h"

namespace iw2view {

void hudDrawScreenFade(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    auto& screenFade = ctx.setup.screenFade;
    auto& out = hf.out;
    auto& fadeDrawn = hf.fadeDrawn;
    screenFade.update(cgNowMs(ctx), int64_t(SDL_GetTicks()));
    if (screenFade.alpha() > 0) {
        Quad2D q{0, 0, float(w), float(h)};
        q.rgba[0] = q.rgba[1] = q.rgba[2] = 0;
        q.rgba[3] = uint8_t(std::min(screenFade.alpha(), 1.0f) * 255.0f + 0.5f);
        out.push_back(q);
    }
    fadeDrawn = true;
}

// HUD: the screen fade, the intermission scoreboard and the open menus.
void hudMenuLayer(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    auto& lanBrowser = ctx.opt.lanBrowser;
    auto& vfs = ctx.session.vfs;
    auto& input = ctx.setup.input;
    auto& mpIntermissionView = ctx.setup.mpIntermissionView;
    auto& world = ctx.setup.world;
    auto& loc = ctx.items.loc;
    auto& menuMx = ctx.console.menuMx;
    auto& menuMy = ctx.console.menuMy;
    auto& mpLoadText = ctx.console.mpLoadText;
    auto& menuEnv = ctx.console.menuEnv;
    auto& mpFrontEnd = ctx.console.mpFrontEnd;
    auto& mpSetup = ctx.console.mpSetup;
    auto& saveRows = ctx.console.saveRows;
    auto& saveDetail = ctx.console.saveDetail;
    auto& saveSelName = ctx.console.saveSelName;
    auto& saveSel = ctx.console.saveSel;
    auto& frontStack = *ctx.frontend.frontStack;
    auto& out = hf.out;
    auto& front = hf.front;
    auto& scopeQuads = hf.scopeQuads;
    auto& hudElemStart = hf.hudElemStart;
    const auto& sc = hf.sc;
    const auto& left43 = hf.left43;
    // The fade to black belongs to the cgame's 2D pass (CG_DrawActive 0x4bfaa4: 0x4bda70 after the HUD); the UI menus are drawn
    // after the cgame (the victory screen over the level-end fade), so with menus open it goes below them.
    [[maybe_unused]] auto& fadeDrawn = hf.fadeDrawn = false;
    // Intermission (pm_type 5): the cgame 2D pass draws only the forced scoreboard (0x4cbca0 -> 0x4cb810). The UI paints the
    // menus after it (0x414a37 -> 0x532540): a menu that survives the intermission ESC presses (a fullScreen one, see
    // MenuStack::intermissionEscape) lies over the scoreboard.
    if (world && world->multiplayer() && mpIntermissionView) {
        std::vector<Quad2D> board;
        drawMpScoreboard(ctx, board, w, h);
        game::intermission2D(out, front, scopeQuads, board);
        hudElemStart = 0;
    }
    if (!frontStack.empty()) {
        out.insert(out.end(), front.begin(), front.end());
        front.clear();
        hudDrawScreenFade(ctx, hf);
    }
    if (!frontStack.empty()) {
        // Menus on the stack (front end and script menus), items laid out relative to the menu rect in the 640x480 virtual
        // screen. Window style 1 (FILLED) draws backColor, 3 (SHADER) the background material, 6 (DVAR_SHADER) the material
        // named by the item's dvar; text items draw their (localized) text, the focused item in the menu's focusColor.
        // TODO(spec): [generic Item_Paint order not walked] item/menu alignment, draw order (the font is menuFont, exe 0x4c38e0).
        auto col8 = [](const ui::Color& c) { return std::array<uint8_t, 4>{uint8_t(std::clamp(c[0], 0.0f, 1.0f) * 255), uint8_t(std::clamp(c[1], 0.0f, 1.0f) * 255), uint8_t(std::clamp(c[2], 0.0f, 1.0f) * 255), uint8_t(std::clamp(c[3], 0.0f, 1.0f) * 255)}; };
        std::vector<const ui::Menu*> order;
        // No forced background: the menu "bg" is an ordinary menu that "main" opens and closes in its own onOpen / onClose
        // (docs/spec/ui.md "Background menu"), so in-game script menus draw over the world only.
        for (const ui::Menu* m : frontStack.menus()) order.push_back(m);
        for (const ui::Menu* mp : order) {
            const ui::Menu& menu = *mp;
            // HORIZONTAL_ALIGN_FULLSCREEN (4) menus span the whole window; the others the centred 4:3 area.
            const bool full = menu.rect.horzAlign == 4;
            const float xs = full ? float(w) / 640.0f : sc, x0 = full ? 0.0f : left43;
            auto quad = [&](float rx, float ry, float rw, float rh, const std::array<uint8_t, 4>& c, const std::string& mat) {
                Quad2D q{x0 + rx * xs, ry * sc, x0 + (rx + rw) * xs, (ry + rh) * sc};
                std::memcpy(q.rgba, c.data(), 4);
                q.texture = mat.empty() ? 0 : materialTexture(ctx, mat);
                out.push_back(q);
            };
            // Window_Paint FILLED (MP 0x539f9c..0x53a081): with a background material that material is drawn in the back
            // colour (the MP load screen "connect": $levelBriefing), else the back colour fills the rect.
            if (menu.style == 1) quad(menu.rect.x, menu.rect.y, menu.rect.w, menu.rect.h, col8(menu.backColor), menu.background);
            else if (menu.style == 3 && !menu.background.empty()) quad(menu.rect.x, menu.rect.y, menu.rect.w, menu.rect.h, col8(menu.foreColor), menu.background);
            for (const auto& itp : menu.items) {
                const ui::Item& it = *itp;
                if (!frontStack.itemVisible(it)) continue;
                const float ix = menu.rect.x + it.rect.x, iy = menu.rect.y + it.rect.y;
                // Window_Paint FILLED (0x4c725c): with a background material the back colour's alpha fades (fadein / fadeout).
                if (it.style == 1 && !it.background.empty()) frontStack.paintFade(menu, it, true);
                if (it.style == 1 && !frontStack.itemVisible(it)) continue; // the fade-out just ended
                // An item rect with HORIZONTAL_ALIGN_FULLSCREEN (4) spans the whole window like such a menu (victoryscreen, briefing bars).
                auto itemQuad = [&](float rx, float ry, float rw, float rh, const std::array<uint8_t, 4>& c, const std::string& mat) {
                    if (it.rect.horzAlign != 4 || full) return quad(rx, ry, rw, rh, c, mat);
                    const float fx = float(w) / 640.0f, lx = rx - menu.rect.x; // the item's own x, in full-width units
                    Quad2D q{lx * fx, ry * sc, (lx + rw) * fx, (ry + rh) * sc};
                    std::memcpy(q.rgba, c.data(), 4);
                    q.texture = mat.empty() ? 0 : materialTexture(ctx, mat);
                    out.push_back(q);
                };
                if (it.style == 1) itemQuad(ix, iy, it.rect.w, it.rect.h, col8(frontStack.backColor(it)), "");
                else if (it.style == 3 || it.style == 6) {
                    std::string mat = it.background;
                    if (it.style == 6 || (mat.empty() && !it.dvar.empty())) mat = menuEnv.getCvar(it.dvar);
                    if (!mat.empty()) itemQuad(ix, iy, it.rect.w, it.rect.h, col8(frontStack.foreColor(it)), mat);
                }
                for (const ui::BorderBar& b : ui::borderBars(it.border, ix, iy, it.rect.w, it.rect.h, it.borderSize))
                    itemQuad(b.x, b.y, b.w, b.h, col8(frontStack.borderColor(it)), "");
                if (it.type == 6) { // LISTBOX paint, exe 0x4ce280 (vertical, text columns)
                    const assets::Font* lf = menuFont(ctx, it.textScale, it.textFont);
                    const auto white = std::array<uint8_t, 4>{255, 255, 255, 255};
                    const float xa = ix + it.rect.w - 17.0f;
                    quad(xa, iy + 1.0f, 16.0f, 16.0f, white, "ui/assets/scrollbar_arrow_up_a.tga");
                    quad(xa, iy + 16.0f, 16.0f, it.rect.h - 31.0f, white, "ui/assets/scrollbar.tga");
                    quad(xa, iy + it.rect.h - 16.0f, 16.0f, 16.0f, white, "ui/assets/scrollbar_arrow_dwn_a.tga");
                    quad(xa, std::min(frontStack.listThumbY(menu, it), iy + it.rect.h - 17.0f), 16.0f, 16.0f, white, "ui/assets/scrollbar_thumb.tga");
                    const auto lay = frontStack.listLayout(it);
                    const int cursor = frontStack.listState(it).cursor;
                    const int total = menuEnv.feederCount ? menuEnv.feederCount(it.feeder) : 0;
                    for (int r = 0; r < lay.rows && lay.first + r < total; ++r) {
                        const float rowTop = iy + 1.0f + float(r) * it.elementHeight;
                        if (lay.first + r == cursor)
                            quad(ix + 3.0f, rowTop + 2.0f, it.rect.w - 16.0f - 4.0f, it.elementHeight, col8(it.outlineColor), "white");
                        if (!lf) continue;
                        const float lgs = it.textScale * 48.0f / float(lf->pixelHeight);
                        auto lc = col8(it.foreColor);
                        const size_t ncol = std::max<size_t>(1, it.columns.size());
                        for (size_t ci = 0; ci < ncol; ++ci) {
                            std::string cell = menuEnv.feederText(it.feeder, lay.first + r, int(ci));
                            const int maxc = it.columns.empty() ? 0 : it.columns[ci].maxChars;
                            if (maxc > 0 && cell.size() > size_t(maxc)) cell.resize(size_t(maxc));
                            const float cx = ix + 1.0f + (it.columns.empty() ? 0.0f : it.columns[ci].pos) + 4.0f;
                            if (!cell.empty() && !(ci < it.columns.size() && it.columns[ci].hidden))
                                hudText(ctx, out, cell, x0 + cx * xs, (rowTop + it.elementHeight) * sc, lgs * sc, *lf, lc.data(), 0.0f, 1.0f, it.textStyle);
                        }
                    }
                    continue;
                }
                // UI_SAVEGAME_SHOT (258, 0x4c3c00): the material named by the selected entry's image (+8 = header +0x320,
                // script default "$default"); no selection, an empty name or a material that does not load -> "unknownsave".
                // Drawn over the item rect (0x4d4790). TODO(spec): the colour argument of the ownerdraw call (item fore colour here).
                // UI_STARTMAPCINEMATIC (255) on the create-server screen: the selected map's load screen image (arena entry +8,
                // "loadscreen_<map>"). TODO(spec): the ownerdraw's cinematic path; only the still image is drawn.
                if (it.ownerDraw == ui::kOwnerDrawNetMapCinematic && mpFrontEnd) { // the selected server's map (MP UI_NETMAPCINEMATIC)
                    const net::LanServer* srv = lanBrowser.rowServer(lanBrowser.selected);
                    const std::string mat = srv && !srv->map().empty() ? "loadscreen_" + srv->map() : std::string();
                    if (!mat.empty() && vfs.exists("materials/" + mat)) quad(ix, iy, it.rect.w, it.rect.h, std::array<uint8_t, 4>{255, 255, 255, 255}, mat);
                    continue;
                }
                if (it.ownerDraw == ui::MpServerSetup::kOwnerDrawStartMapCinematic && mpMenus(ctx)) { // create server; the vote menus draw it across the screen
                    const std::string mat = mpSetup.loadScreenOfCurrent(menuEnv.getCvar);
                    if (!mat.empty() && vfs.exists("materials/" + mat)) quad(ix, iy, it.rect.w, it.rect.h, std::array<uint8_t, 4>{255, 255, 255, 255}, mat);
                    continue;
                }
                if (it.ownerDraw == 258) {
                    std::string mat = "unknownsave";
                    if (saveSel >= 0 && size_t(saveSel) < saveRows.size() && !saveRows[size_t(saveSel)].info.image.empty() &&
                        (vfs.exists("materials/" + saveRows[size_t(saveSel)].info.image)))
                        mat = saveRows[size_t(saveSel)].info.image;
                    quad(ix, iy, it.rect.w, it.rect.h, col8(it.foreColor), mat);
                    continue;
                }
                // UI_SAVEGAMENAME (262) shows UI state +0x31e, a textsavegame item UI state +0x41e (0x4c6050 fills both).
                // TODO(spec): [handlers not read] the ownerdraw / textsavegame draw handlers are not decoded; drawn with the item's text settings.
                const bool saveText = it.ownerDraw == 262 || it.textSaveGame;
                if (saveText && (it.ownerDraw == 262 ? saveSelName : saveDetail).empty()) continue;
                // Item_Text_Paint (0x4ccf60): an item without text shows its dvar's value (0x2c0 -> 0x4314b0), localized when it
                // starts with '@' (0x4c6a20); e.g. victoryscreen's "quote" (dvar ui_victoryquote).
                const bool dvarText = !saveText && it.text.empty() && !it.dvar.empty() && it.type != 4 && it.type != 9 && it.type != 16 && it.type != 11 &&
                                      it.type != 12 && it.type != 13 && it.type != 14 && it.type != 17;
                const std::string ownerText = it.type == 0 && it.ownerDraw && mpMenus(ctx) ? menuEnv.ownerDrawText(it.ownerDraw) : std::string();
                if (!saveText && !dvarText && ownerText.empty() && it.text.empty() && it.type != 4 && it.type != 9 && it.type != 16 && it.type != 11 && it.type != 12 && it.type != 13 && it.type != 14 && it.type != 17) continue;
                const std::string dv = dvarText ? menuEnv.getCvar(it.dvar) : std::string();
                const std::string text = saveText ? (it.ownerDraw == 262 ? saveSelName : saveDetail)
                                         : !ownerText.empty() ? (it.text.empty() ? std::string() : menuLocalized(ctx, it.text) + " ") + menuLocalized(ctx, ownerText)
                                         : dvarText ? (!dv.empty() && dv[0] == '@' ? menuLocalized(ctx, dv) : dv) : menuLocalized(ctx, it.text);
                if (dvarText && text.empty()) continue;
                frontStack.paintFade(menu, it, false); // text fade on the fore colour (0x4cd025 -> 0x4cc450)
                const float ts = it.textScale;
                const assets::Font* f = menuFont(ctx, ts, it.textFont);
                if (!f) continue;
                const float gs = ts * 48.0f / float(f->pixelHeight);
                auto c = col8(&it == frontStack.focus() ? menu.focusColor : frontStack.foreColor(it));
                if (it.type == 14 && &it == frontStack.focus()) {
                    c = col8(ui::focusPulseColor(menu.focusColor, &it == frontStack.captureItem(), SDL_GetTicks()));
                }
                const float ax = it.textAlign == 1 || it.textAlign == 3 ? 0.5f : it.textAlign == 2 ? 1.0f : 0.0f;
                if (it.autoWrapped) {
                    // exe 0x4cc950 (item flag 0x800000, keyword "autowrapped"): the text is broken at spaces, tabs and LF so that
                    // each line fits the item rect width; each line is drawn by textalign one line height + 5 lower than the
                    // previous. TODO(spec): [0x4c3790 result is in screen units, conversion unread] the exact break rule and line step of 0x4cc950 (taken from the dead quote's 0x4cc6a0).
                    auto width = [&](const std::string& str) {
                        float wd = 0;
                        for (unsigned char ch : str)
                            if (const auto* g = f->find(ch)) wd += float(g->dx) * gs;
                        return wd;
                    };
                    std::vector<std::string> lines;
                    std::string line, word;
                    auto flushWord = [&] {
                        if (!line.empty() && width(line + " " + word) > it.rect.w) { lines.push_back(line); line.clear(); }
                        line += (line.empty() ? "" : " ") + word;
                        word.clear();
                    };
                    for (char ch : text) {
                        if (ch == ' ' || ch == '\t') { if (!word.empty()) flushWord(); }
                        else if (ch == '\n') { if (!word.empty()) flushWord(); lines.push_back(line); line.clear(); }
                        else word += ch;
                    }
                    if (!word.empty()) flushWord();
                    if (!line.empty()) lines.push_back(line);
                    float ly = iy + it.textAlignY;
                    for (const auto& l : lines) {
                        hudText(ctx, out, l, x0 + (ix + it.textAlignX) * xs, ly * sc, gs * sc, *f, c.data(), ax, 1.0f, it.textStyle);
                        ly += float(int(ts * 48.0f) + 5);
                    }
                } else if (it.wrapped) {
                    // exe 0x4ccc70 (item flag 0x400000, keyword "wrapped"): split only at CR (0xd), each line drawn by textalign; the
                    // next line starts one line height + 5 lower. TODO(spec): [0x4c3790 result is in screen units, conversion unread] exact line step (the exe adds 5 to the result of 0x4c3790).
                    float ly = iy + it.textAlignY;
                    size_t pos = 0;
                    while (true) {
                        const size_t e = text.find('\r', pos);
                        hudText(ctx, out, text.substr(pos, e == std::string::npos ? e : e - pos), x0 + (ix + it.textAlignX) * xs, ly * sc, gs * sc, *f, c.data(), ax, 1.0f, it.textStyle);
                        if (e == std::string::npos) break;
                        pos = e + 1;
                        ly += ts * 48.0f + 5.0f;
                    }
                } else
                hudText(ctx, out, text, x0 + (ix + it.textAlignX) * xs, (iy + it.textAlignY) * sc, gs * sc, *f, c.data(), ax, 1.0f, it.textStyle);
                if (it.type == 4 || it.type == 9 || it.type == 16) { // edit field value (exe 0x4cd0e0, the item window is painted above); colour codes: hudText
                    const std::string val = menuEnv.getCvar(it.dvar);
                    const int off = frontStack.editItem() == &it ? frontStack.editOffset() : 0;
                    std::string shown = off < int(val.size()) ? val.substr(size_t(off)) : std::string();
                    if (it.maxPaintChars > 0 && shown.size() > size_t(it.maxPaintChars)) shown.resize(size_t(it.maxPaintChars));
                    const float vx = frontStack.valueTextX(menu, it);
                    auto widthOf = [&](const std::string& str) {
                        float wd = 0;
                        for (size_t k = 0; k < str.size(); ++k) { // "^N" colour codes take no width (renderer 0x100329a0)
                            if (str[k] == '^' && k + 1 < str.size() && str[k + 1] >= '0' && str[k + 1] <= '9') { ++k; continue; }
                            if (const auto* g = f->find((unsigned char)str[k])) wd += float(g->dx) * gs;
                        }
                        return wd;
                    };
                    const auto vc = &it == frontStack.focus() ? col8(ui::focusPulseColor(menu.focusColor, false, SDL_GetTicks())) : c;
                    hudText(ctx, front, shown, x0 + vx * xs, (iy + it.textAlignY) * sc, gs * sc, *f, vc.data(), 0.0f, 1.0f, it.textStyle);
                    if (frontStack.editItem() == &it) { // cursor glyph: '_' overstrike, '|' insert (drawn over the character)
                        const int rel = std::clamp(frontStack.editCursor() - off, 0, int(shown.size()));
                        hudText(ctx, front, frontStack.editOverstrike() ? "_" : "|", x0 + (vx + widthOf(shown.substr(0, size_t(rel)))) * xs,
                                (iy + it.textAlignY) * sc, gs * sc, *f, c.data(), 0.0f, 1.0f, it.textStyle);
                    }
                }
                if (it.type == 14) { // key names (exe 0x4cd980): "k1 KEY_OR k2", KEY_UNBOUND; x after the text + 8 (0x592010)
                    const std::string label = ui::keyBindingLabel(input.keysFor(it.dvar), [&](const std::string& k) { return loc.find(k); });
                    hudText(ctx, front, label, x0 + frontStack.valueTextX(menu, it) * xs, (iy + it.textAlignY) * sc, gs * sc, *f, c.data(), 0.0f, 1.0f, it.textStyle);
                }
                if (it.type == 11 || it.type == 12 || it.type == 13 || it.type == 17) { // value text, exe 0x4cd3a0 / 0x4cd570: same font, colour and baseline
                    const std::string label = frontStack.valueLabel(it);
                    if (!label.empty())
                        hudText(ctx, front, menuLocalized(ctx, label), x0 + frontStack.valueTextX(menu, it) * xs,
                                (iy + it.textAlignY) * sc, gs * sc, *f, c.data(), 0.0f, 1.0f, it.textStyle);
                }
            }
            // Sliders: track ui/assets/slider2 (96x16) and thumb ui/assets/sliderbutt_1 (10x20), exe 0x4cdd20..0x4cded0.
            for (const auto& itp : menu.items) {
                const ui::Item& it = *itp;
                if (it.type != 10 || !it.hasRange || !frontStack.itemVisible(it)) continue;
                const float tx = frontStack.sliderTrackX(menu, it), ty = menu.rect.y + it.rect.y;
                const auto white = std::array<uint8_t, 4>{255, 255, 255, 255};
                quad(tx, ty, ui::MenuStack::kSliderTrackWidth, 16.0f, white, "ui/assets/slider2.tga");
                quad(tx + 6.0f + frontStack.sliderFraction(it) * 84.0f - 5.0f, ty - 2.0f, 10.0f, 20.0f, white, "ui/assets/sliderbutt_1");
            }
            // MP load screen text (0x5390c0, docs/spec/mp-ui.md "Load screen"): the gametype's display string and the map's long
            // name, centred at x 320, scale 0.5, white, text style 6, over the connect menu.
            if (menu.name == "connect" && mpLoadText) {
                const auto white = std::array<uint8_t, 4>{255, 255, 255, 255};
                if (const assets::Font* f = menuFont(ctx, ui::kMpLoadScreenTextScale, 0)) {
                    const float gs = ui::kMpLoadScreenTextScale * 48.0f / float(f->pixelHeight) * sc;
                    hudText(ctx, front, menuLocalized(ctx, mpLoadText->gametype), left43 + 320.0f * sc, ui::kMpLoadScreenGametypeY * sc, gs, *f, white.data(), 0.5f, 1.0f, 6);
                    hudText(ctx, front, mpLoadText->map, left43 + 320.0f * sc, ui::kMpLoadScreenMapY * sc, gs, *f, white.data(), 0.5f, 1.0f, 6);
                }
            }
        }
        if (!menuBypassesInput(ctx)) {   // the cursor (none while a keyboard-only menu leaves the mouse to the game)
            Quad2D q{left43 + (menuMx - 8.0f) * sc, (menuMy - 8.0f) * sc, left43 + (menuMx + 8.0f) * sc, (menuMy + 8.0f) * sc};
            std::memset(q.rgba, 255, 4);
            q.texture = materialTexture(ctx, "ui/assets/3_cursor3");
            front.push_back(q);
        }
    }
}

std::vector<Quad2D> buildHud(ClientState& ctx, uint32_t w, uint32_t h, const Camera& c) {
    auto& netClient = ctx.opt.netClient;
    auto& mpIntermissionView = ctx.setup.mpIntermissionView;
    auto& world = ctx.setup.world;
    auto& loc = ctx.items.loc;
    auto& frontStack = *ctx.frontend.frontStack;
    auto& menuScreenH = ctx.hud.menuScreenH;
    auto& fpsShown = ctx.hud.fpsShown;
    HudFrame hf{w, h, c};
    menuScreenH = float(h);
    if (world && world->multiplayer() && !netClient) mpIntermissionView = world->mpSessionState(world->mpLocalClient()) == 3;
    [[maybe_unused]] auto& out = hf.out;
    [[maybe_unused]] auto& front = hf.front; // front: foreground script elements, drawn last
    [[maybe_unused]] auto& scopeQuads = hf.scopeQuads; // scope / binocular overlay: drawn below the script HUD elements and subtitles (see below)
    [[maybe_unused]] auto& hudElemStart = hf.hudElemStart = 0;
    [[maybe_unused]] const auto& sc = hf.sc = float(h) / 480.0f;               // virtual pixel to screen pixel
    [[maybe_unused]] const auto& left43 = hf.left43 = (float(w) - 640.0f * sc) * 0.5f; // left edge of the 4:3 area
    [[maybe_unused]] const auto& place = hf.place = ui::ScrPlace::forWindow(float(w), float(h)); // docs/spec/screen-placement.md
    hudWorldSprites(ctx, hf);
    hudScriptElements(ctx, hf);
    hudMessageWindows(ctx, hf);
    hudCenterPrint(ctx, hf);
    hudCrosshairNames(ctx, hf);
    hudVote(ctx, hf);
    hudSubtitles(ctx, hf);
    hudScopeOverlay(ctx, hf);
    hudCursorHint(ctx, hf);
    hudDamage(ctx, hf);
    hudUseHints(ctx, hf);
    hudScoreboard(ctx, hf);
    hudChat(ctx, hf);
    hudObjectives(ctx, hf);
    hudDeadQuote(ctx, hf);
    hudCrosshair(ctx, hf);
    hudGrenadeIndicator(ctx, hf);
    hudHitMarker(ctx, hf);
    hudTargetNames(ctx, hf);
    hudWeaponInfo(ctx, hf);
    hudHealth(ctx, hf);
    hudStance(ctx, hf);
    hudTank(ctx, hf);
    hudCompass(ctx, hf);
    hudMenuLayer(ctx, hf);
    auto& fadeDrawn = hf.fadeDrawn;
    if (const char* key = std::getenv("IW2_HUD_TEXT")) { // debug: show a localized string
        const std::string* t = loc.find(key);
        const uint8_t yellow[4] = {255, 230, 120, 255};
        if (const assets::Font* f = font(ctx, "bigfont")) hudText(ctx, out, t ? *t : key, float(w) * 0.5f, 80 * sc, 0.8f * sc, *f, yellow, 0.5f, 0);
    }
    // Draw order of CG_DrawActive (0x4bfa70): damage icons, crosshair + scope overlay (0x4bd760 -> 0x4bcdd0), then the hud
    // elements of both layers (0x4c3030), the HUD menus, the subtitles and the rest: the overlay lies below all of them.
    game::insertBelow(out, hudElemStart, scopeQuads);
    out.insert(out.end(), front.begin(), front.end());
    // Without menus the fade to black is drawn last, over the HUD (CG_DrawActive 0x4bfaa4: 0x4bda70 after the 2D elements).
    if (!fadeDrawn) hudDrawScreenFade(ctx, hf);
    if (showFpsOn(ctx))
        if (const assets::Font* f = font(ctx, "normalFont")) {
            const float fpsSc = float(h) / 480.0f;
            const uint8_t yellow[4] = {255, 255, 0, 255};
            hudText(ctx, out, std::to_string(fpsShown) + " FPS", float(w) - 8.0f * fpsSc, 20.0f * fpsSc, 0.3f * 48.0f / float(f->pixelHeight) * fpsSc, *f, yellow, 1.0f, 1.0f, 3);
        }
    // The version in the bottom right corner of the main menu (openiw2 addition, src/ui/appversion.h), outside a level.
    if (!world && std::any_of(frontStack.menus().begin(), frontStack.menus().end(), [](const ui::Menu* m) { return m->name == "main"; }))
        if (const assets::Font* f = font(ctx, "normalFont")) {
            const float vSc = float(h) / 480.0f;
            const uint8_t grey[4] = {200, 200, 200, 160};
            hudText(ctx, out, ui::versionLabel(IW2_VERSION), float(w) - 8.0f * vSc, float(h) - 6.0f * vSc, 0.22f * 48.0f / float(f->pixelHeight) * vSc,
                    *f, grey, 1.0f, 1.0f, 0);
        }
    return std::move(out);
}

void setupHud(ClientState& ctx) {
    auto& pos = ctx.opt.pos;
    auto& yaw = ctx.opt.yaw;
    auto& pitch = ctx.opt.pitch;
    auto& scene = ctx.setup.scene;
    [[maybe_unused]] auto& cam = ctx.hud.cam = scene.start;
    if (pos) cam.pos = *pos;
    if (yaw) cam.yaw = *yaw;
    if (pitch) cam.pitch = *pitch;
}

} // namespace iw2view
