// Client side of multiplayer voting, implemented from the spec in docs/spec/mp-vote.md.
#include "ui/mpvoteui.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <strings.h>

namespace iw2::ui {
namespace {

std::string withoutColors(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '^' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
            ++i;
            continue;
        }
        if (static_cast<unsigned char>(s[i]) >= 0x20 && static_cast<unsigned char>(s[i]) <= 0x7e) o += s[i]; // 0x44a8d0
    }
    return o;
}

} // namespace

int VotePlayerList::count(int64_t nowMs, const Names& names) {
    if (!built_ || nowMs > nextMs_) {
        built_ = true;
        nextMs_ = nowMs + 3000;
        rows_.clear();
        if (names)
            for (const std::string& n : names())
                if (!n.empty()) rows_.push_back(withoutColors(n).substr(0, 31));
    }
    return int(rows_.size());
}

std::string VotePlayerList::text(int row) const { return row >= 0 && size_t(row) < rows_.size() ? rows_[size_t(row)] : std::string(); }

std::string VotePlayerList::kickCommand(bool tempBan) const {
    if (selected_ < 0 || size_t(selected_) >= rows_.size()) return {};
    return std::string(tempBan ? "callvote tempBanUser \"" : "callvote kick \"") + rows_[size_t(selected_)] + "\"";
}

VoteHud voteHudRows(int voteTime, int clientTime, const std::string& display, int yes, int no, bool voted, const std::string& voteWord,
                    const std::string& yesWord, const std::string& noWord, const std::string& yesKey, const std::string& noKey) {
    VoteHud h;
    const int sec = std::max(0, (voteTime - clientTime) / 1000);
    h.row1 = voteWord + "(" + std::to_string(sec) + "):" + display;
    if (voted) h.row2 = yesWord + ":" + std::to_string(yes) + ", " + noWord + ":" + std::to_string(no);
    else h.row2 = yesWord + "(" + yesKey + "):" + std::to_string(yes) + ", " + noWord + "(" + noKey + "):" + std::to_string(no);
    return h;
}

std::string voteDisplayMapNames(const std::string& text, const std::vector<std::pair<std::string, std::string>>& maps) {
    std::string out;
    for (size_t i = 0; i < text.size();) {
        bool hit = false;
        for (const auto& [map, longName] : maps) {
            if (map.empty() || text.size() - i < map.size() || strncasecmp(text.c_str() + i, map.c_str(), map.size()) != 0) continue;
            out += longName;
            i += map.size();
            hit = true;
            break;
        }
        if (!hit) out += text[i++];
    }
    return out;
}

namespace voteext {
namespace {

struct ClassRow {
    const char* id;
    const char* key;
};
const ClassRow kClasses[] = {{"rifle", "IW2_VOTE_CLASS_RIFLE"}, {"bolt", "IW2_VOTE_CLASS_BOLT"}, {"sniper", "IW2_VOTE_CLASS_SNIPER"},
                             {"smg", "IW2_VOTE_CLASS_SMG"},     {"mg", "IW2_VOTE_CLASS_MG"},     {"shotgun", "IW2_VOTE_CLASS_SHOTGUN"},
                             {"grenades", "IW2_VOTE_CLASS_GRENADES"}};
struct PresetRow {
    const char* id;
    const char* key;
};
const PresetRow kPresets[] = {{"all", "IW2_VOTE_PRESET_ALL"}, {"nosnipers", "IW2_VOTE_PRESET_NOSNIPERS"}, {"rifles", "IW2_VOTE_PRESET_RIFLES"},
                              {"smg", "IW2_VOTE_PRESET_SMG"}, {"nogrenades", "IW2_VOTE_PRESET_NOGRENADES"}};

// A text button of the callvote menus' look (ui_mp/scriptmenus/callvote.menu: 24-high rows from 80 84, text size .35, shadowed).
std::string button(const std::string& name, const std::string& text, int x, int y, int w, const std::string& action) {
    return "\t\titemDef\n\t\t{\n\t\t\tname \"" + name + "\"\n\t\t\tvisible 1\n\t\t\trect 0 0 " + std::to_string(w) + " 24\n\t\t\torigin " +
           std::to_string(x) + " " + std::to_string(y) +
           "\n\t\t\tforecolor 1 1 1 1\n\t\t\ttype 1\n\t\t\ttext \"" + text +
           "\"\n\t\t\ttextfont 1\n\t\t\ttextscale .35\n\t\t\ttextstyle 3\n\t\t\ttextaligny 20\n\t\t\taction { play \"mouse_click\"; " + action +
           " }\n\t\t\tonFocus { play \"mouse_over\"; }\n\t\t}\n";
}
// A value row (type 12): click steps the value.
std::string valueRow(const std::string& name, const std::string& text, int x, int y, int w, const std::string& dvar, const std::string& list) {
    return "\t\titemDef\n\t\t{\n\t\t\tname \"" + name + "\"\n\t\t\tvisible 1\n\t\t\trect 0 0 " + std::to_string(w) + " 24\n\t\t\torigin " +
           std::to_string(x) + " " + std::to_string(y) + "\n\t\t\tforecolor 1 1 1 1\n\t\t\ttype 12\n\t\t\ttext \"" + text + "\"\n\t\t\tdvar \"" + dvar +
           "\"\n\t\t\t" + list +
           "\n\t\t\ttextfont 1\n\t\t\ttextscale .35\n\t\t\ttextstyle 3\n\t\t\ttextaligny 20\n\t\t\taction { play \"mouse_click\"; }\n\t\t\tonFocus { play "
           "\"mouse_over\"; }\n\t\t}\n";
}
std::string frame(const std::string& name, const std::string& title, const std::string& body) {
    return "\tmenuDef\n\t{\n\t\tname \"" + name +
           "\"\n\t\trect 0 0 640 480\n\t\tfocuscolor .98 .827 .58 1\n\t\tstyle 0\n\t\tblurWorld 5.0\n\t\tonEsc { close " + name +
           "; }\n"
           "\t\titemDef\n\t\t{\n\t\t\tstyle 3\n\t\t\trect 0 0 640 480 4 4\n\t\t\tbackground \"gradient\"\n\t\t\tvisible 1\n\t\t\tdecoration\n\t\t}\n"
           "\t\t#include \"ui/bars.menu\"\n"
           "\t\titemDef\n\t\t{\n\t\t\ttype 0\n\t\t\tvisible 1\n\t\t\torigin 48 64\n\t\t\tforecolor 1 1 1 1\n\t\t\ttext \"" +
           title + "\"\n\t\t\ttextfont 1\n\t\t\ttextscale .5\n\t\t\tdecoration\n\t\t}\n" + body + "\t}\n";
}

} // namespace

std::string menuSource() {
    std::string numbers = "dvarFloatList {";
    for (int i = 0; i <= 30; ++i) numbers += " \"" + std::to_string(i) + "\" " + std::to_string(i);
    numbers += " }";
    std::string bots;
    bots += valueRow("iw2_vote_bots", "@IW2_BOTS", 80, 84, 150, "ui_iw2_vote_bots", numbers);
    bots += button("iw2_vote_bots_minus", "-5", 240, 84, 34, "uiScript iw2VoteBotsMinus5;");
    bots += button("iw2_vote_bots_plus", "+5", 280, 84, 34, "uiScript iw2VoteBotsPlus5;");
    bots += button("iw2_vote_bots_ok", "@IW2_VOTE_CALL_BOTS", 80, 108, 230, "uiScript iw2VoteBots; close iw2_votebots;");
    bots += valueRow("iw2_vote_botskill", "@IW2_BOT_SKILL", 80, 156, 300, "ui_iw2_vote_botskill",
                     "dvarFloatList { \"@IW2_SKILL_EASY\" 0 \"@IW2_SKILL_MEDIUM\" 1 \"@IW2_SKILL_HARD\" 2 \"@IW2_SKILL_VETERAN\" 3 }");
    bots += button("iw2_vote_botskill_ok", "@IW2_VOTE_CALL_BOTSKILL", 80, 180, 230, "uiScript iw2VoteBotSkill; close iw2_votebots;");

    std::string weapons;
    int y = 84;
    for (const PresetRow& p : kPresets) {
        weapons += button(std::string("iw2_vote_preset_") + p.id, std::string("@") + p.key, 80, y, 230,
                          std::string("exec \"cmd callvote weapons ") + p.id + "\"; close iw2_voteweapons;");
        y += 24;
    }
    y += 24; // 228: the single class
    std::string classes = "dvarStrList {";
    for (const ClassRow& c : kClasses) classes += std::string(" \"@") + c.key + "\" \"" + c.id + "\"";
    classes += " }";
    weapons += valueRow("iw2_vote_class", "@IW2_VOTE_CLASS", 80, y, 300, "ui_iw2_vote_class", classes);
    weapons += valueRow("iw2_vote_allow", "@IW2_VOTE_CHANGE", 80, y + 24, 300, "ui_iw2_vote_allow",
                        "dvarFloatList { \"@IW2_VOTE_FORBID\" 0 \"@IW2_VOTE_ALLOW\" 1 }");
    weapons += button("iw2_vote_weapon_ok", "@IW2_VOTE_CALL_WEAPON", 80, y + 48, 230, "uiScript iw2VoteWeapon; close iw2_voteweapons;");
    // The game's menu definitions give the included bars their constants (the shipped vote menus include the same two files).
    return "#include \"ui_mp/menudef.h\"\n{\n" + frame("iw2_votebots", "@IW2_VOTE_BOTS_TITLE", bots) +
           frame("iw2_voteweapons", "@IW2_VOTE_WEAPONS_TITLE", weapons) + "}\n";
}

void addCallVoteEntries(Menu& m) {
    for (const auto& it : m.items)
        if (it->name == "button_iw2_votebots") return; // already added
    // The look of the shipped entries: the first text button of the menu is the model (rect, colours, text settings).
    const Item* model = nullptr;
    float lastY = 0;
    for (const auto& it : m.items)
        if (it->type == 1 && !it->decoration) {
            if (!model) model = it.get();
            lastY = std::max(lastY, it->rect.y);
        }
    if (!model) return;
    struct Entry {
        const char *name, *text, *menu, *key;
    };
    int row = 1;
    for (const Entry e : {Entry{"button_iw2_votebots", "@IW2_VOTE_6_BOTS", "iw2_votebots", "6"},
                          Entry{"button_iw2_voteweapons", "@IW2_VOTE_7_WEAPONS", "iw2_voteweapons", "7"}}) {
        auto it = std::make_unique<Item>(*model);
        it->name = e.name;
        it->text = e.text;
        it->rect.y = lastY + 24.0f * float(row++);
        it->rect.w = std::max(it->rect.w, 174.0f);
        it->execKeys.clear();
        const Script script = {{"play", "mouse_click"}, {"close", m.name}, {"open", e.menu}};
        it->action = script;
        m.execKeys.push_back({e.key, script});
        m.items.push_back(std::move(it));
    }
}

std::vector<std::pair<std::string, std::string>> localizedStrings(const std::string& language) {
    struct Text {
        const char *key, *en, *pl;
    };
    static const Text texts[] = {
        {"IW2_VOTE_6_BOTS", "6. Bots", "6. Boty"},
        {"IW2_VOTE_7_WEAPONS", "7. Weapons", "7. Bro\xf1"},
        {"IW2_VOTE_BOTS_TITLE", "Bots", "Boty"},
        {"IW2_VOTE_WEAPONS_TITLE", "Weapons", "Bro\xf1"},
        {"IW2_VOTE_CALL_BOTS", "Vote: number of bots", "G\xb3osuj: liczba bot\xf3w"},
        {"IW2_VOTE_CALL_BOTSKILL", "Vote: bot skill", "G\xb3osuj: poziom bot\xf3w"},
        {"IW2_VOTE_CALL_WEAPON", "Vote: this class", "G\xb3osuj: ta klasa"},
        {"IW2_VOTE_PRESET_ALL", "All weapons", "Wszystkie bronie"},
        {"IW2_VOTE_PRESET_NOSNIPERS", "No snipers", "Bez snajperek"},
        {"IW2_VOTE_PRESET_RIFLES", "Rifles only", "Tylko karabiny"},
        {"IW2_VOTE_PRESET_SMG", "SMG only", "Tylko pistolety maszynowe"},
        {"IW2_VOTE_PRESET_NOGRENADES", "No grenades", "Bez granat\xf3w"},
        {"IW2_VOTE_CLASS", "Class:", "Klasa:"},
        {"IW2_VOTE_CHANGE", "Change:", "Zmiana:"},
        {"IW2_VOTE_ALLOW", "Allow", "Dozw\xf3l"},
        {"IW2_VOTE_FORBID", "Forbid", "Zabro\xf1"},
        {"IW2_VOTE_CLASS_RIFLE", "Semi-auto rifles", "Karabiny samopowtarzalne"},
        {"IW2_VOTE_CLASS_BOLT", "Bolt-action rifles", "Karabiny powtarzalne"},
        {"IW2_VOTE_CLASS_SNIPER", "Sniper rifles", "Karabiny snajperskie"},
        {"IW2_VOTE_CLASS_SMG", "Submachine guns", "Pistolety maszynowe"},
        {"IW2_VOTE_CLASS_MG", "Automatic rifles / MG", "Karabiny automatyczne / MG"},
        {"IW2_VOTE_CLASS_SHOTGUN", "Shotgun", "Strzelba"},
        {"IW2_VOTE_CLASS_GRENADES", "Grenades", "Granaty"},
    };
    std::vector<std::pair<std::string, std::string>> out;
    const bool pl = language == "polish";
    for (const Text& t : texts) out.emplace_back(t.key, pl ? t.pl : t.en);
    return out;
}

std::string botsCommand(const GetCvar& get) { return "callvote bots " + std::to_string(std::clamp(std::atoi(get("ui_iw2_vote_bots").c_str()), 0, 30)); }
std::string botSkillCommand(const GetCvar& get) {
    return "callvote botskill " + std::to_string(std::clamp(std::atoi(get("ui_iw2_vote_botskill").c_str()), 0, 3));
}
std::string weaponCommand(const GetCvar& get) {
    std::string cls = get("ui_iw2_vote_class");
    bool known = false;
    for (const ClassRow& c : kClasses) known = known || cls == c.id;
    if (!known) cls = kClasses[0].id;
    return "callvote weapon " + cls + (std::atoi(get("ui_iw2_vote_allow").c_str()) != 0 ? " on" : " off");
}
void stepBots(int delta, const GetCvar& get, const SetCvar& set) {
    set("ui_iw2_vote_bots", std::to_string(std::clamp(std::atoi(get("ui_iw2_vote_bots").c_str()) + delta, 0, 30)));
}
void initCvars(const GetCvar& get, const SetCvar& set, int bots, int skill) {
    if (bots >= 0) set("ui_iw2_vote_bots", std::to_string(std::clamp(bots, 0, 30)));
    else if (get("ui_iw2_vote_bots").empty()) set("ui_iw2_vote_bots", "0");
    if (skill >= 0) set("ui_iw2_vote_botskill", std::to_string(std::clamp(skill, 0, 3)));
    else if (get("ui_iw2_vote_botskill").empty()) set("ui_iw2_vote_botskill", "1");
    if (get("ui_iw2_vote_class").empty()) set("ui_iw2_vote_class", kClasses[2].id); // sniper
    if (get("ui_iw2_vote_allow").empty()) set("ui_iw2_vote_allow", "0");
}

} // namespace voteext
} // namespace iw2::ui
