// The vote menus (docs/spec/mp-vote.md "Menus", "Menu entries"): the vote HUD rows, the display text's map names and the
// kick menu's player list without game files; with the game files (IW2_MAIN) the shipped ui_mp/scriptmenus/callvote.menu
// loads with its four menus, its lists are fed with the maps, gametypes and players, its buttons run the callvote lines,
// and openiw2's two entries and two menus load and fit.
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/clientinput.h"
#include "ui/frontend.h"
#include "ui/menu.h"
#include "ui/menuhide.h"
#include "ui/mpserver.h"
#include "ui/mpvoteui.h"

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

using namespace iw2;
using namespace iw2::ui;

const Item* byName(const Menu& m, const std::string& n) {
    for (const auto& it : m.items)
        if (it->name == n) return it.get();
    return nullptr;
}
const Item* byText(const Menu& m, const std::string& t) {
    for (const auto& it : m.items)
        if (it->text == t) return it.get();
    return nullptr;
}
bool overlap(const Rect& a, const Rect& b) { return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h; }

// The clickable items of a menu lie inside the 640x480 screen above the bottom bar and do not cover each other.
void checkFits(const Menu& m) {
    std::vector<const Item*> rows;
    for (const auto& it : m.items)
        if ((it->type == 1 || it->type == 12 || it->type == 6) && !it->decoration) rows.push_back(it.get());
    CHECK(!rows.empty());
    for (const Item* it : rows) {
        if (!(it->rect.x >= 0 && it->rect.y >= 64 && it->rect.x + it->rect.w <= 640 && it->rect.y + it->rect.h <= 416))
            std::cerr << m.name << ": " << it->name << " does not fit\n", ++failures;
        for (const Item* o : rows)
            if (o != it && overlap(it->rect, o->rect)) std::cerr << m.name << ": " << it->name << " covers " << o->name << "\n", ++failures;
    }
}
} // namespace

int main() {
    // ---- the HUD rows (MP 0x4cb5b0) ----
    {
        VoteHud h = voteHudRows(35000, 5400, "Restart Map", 1, 0, false, "Vote", "Yes", "No", "F1", "F2");
        CHECK(h.row1 == "Vote(29):Restart Map" && h.row2 == "Yes(F1):1, No(F2):0");
        h = voteHudRows(35000, 34999, "Next Map", 3, 2, true, "Vote", "Yes", "No", "F1", "F2");
        CHECK(h.row1 == "Vote(0):Next Map" && h.row2 == "Yes:3, No:2");
        h = voteHudRows(35000, 36000, "x", 1, 1, false, "Vote", "Yes", "No", "vote yes", "vote no"); // past the time: 0, unbound: the commands
        CHECK(h.row1 == "Vote(0):x" && h.row2 == "Yes(vote yes):1, No(vote no):1");
        CHECK(kVoteHudX == 8.0f && kVoteHudY1 == 200.0f && kVoteHudY2 == 210.0f && std::abs(kVoteHudScale - 10.0f / 48.0f) < 1e-6f);
    }
    CHECK(mpRegisteredDefault("g_allowvote") == "1"); // the "allow voting" row of the create-server screen starts at Yes
    // ---- the vote keys: a key bound to `vote yes` / `vote no` hands that line to the front end, once per press ----
    {
        game::ClientInput in;
        in.loadConfig("unbindall\nbind F1 \"vote yes\"\nbind F2 \"vote no\"\nbind F5 \"callvote map_restart\"\n");
        in.key("F1", true);
        in.key("F1", false);
        in.key("F2", true);
        in.key("F2", false);
        in.key("F5", true);
        CHECK((in.takeConsoleCommands() == std::vector<std::string>{"vote yes", "vote no", "callvote map_restart"}));
        CHECK(in.takeConsoleCommands().empty());
        CHECK((in.keysFor("vote yes") == std::vector<std::string>{"F1"}) && in.keysFor("vote no").size() == 1); // the HUD's key names
    }
    // ---- map file names in the display text become long names (MP 0x4d0b70) ----
    {
        const std::vector<std::pair<std::string, std::string>> maps = {{"mp_toujane", "Toujane, Tunisia"}, {"mp_carentan", "Carentan, France"}};
        CHECK(voteDisplayMapNames("GAME_VOTE_MAP\x15mp_carentan", maps) == "GAME_VOTE_MAP\x15" "Carentan, France");
        CHECK(voteDisplayMapNames("GAME_VOTE_MAP\x15MP_Toujane", maps) == "GAME_VOTE_MAP\x15Toujane, Tunisia");
        CHECK(voteDisplayMapNames("GAME_VOTE_MAPRESTART", maps) == "GAME_VOTE_MAPRESTART");
        CHECK(voteDisplayMapNames("a mp_toujane b mp_toujane", maps) == "a Toujane, Tunisia b Toujane, Tunisia");
    }
    // ---- FEEDER_PLAYER_LIST (MP 0x533020): names without colours in client order, rebuilt after 3000 ms ----
    {
        VotePlayerList list;
        std::vector<std::string> names = {"host", "", "^1Red^7Baron", "anna"};
        const auto src = [&] { return names; };
        CHECK(list.count(1000, src) == 3);
        CHECK(list.text(0) == "host" && list.text(1) == "RedBaron" && list.text(2) == "anna" && list.text(3).empty());
        CHECK(list.kickCommand(true) == "callvote tempBanUser \"host\""); // the selection starts at row 0
        list.select(1);
        CHECK(list.kickCommand(true) == "callvote tempBanUser \"RedBaron\"" && list.kickCommand(false) == "callvote kick \"RedBaron\"");
        names.push_back("late");
        CHECK(list.count(3999, src) == 3); // not yet
        CHECK(list.count(4001, src) == 4 && list.text(3) == "late");
        list.select(7);
        CHECK(list.kickCommand(true).empty()); // no such row
    }
    // ---- openiw2's menu scripts ----
    {
        std::map<std::string, std::string> cv;
        const auto get = [&](const std::string& n) { return cv.count(n) ? cv[n] : std::string(); };
        const auto set = [&](const std::string& n, const std::string& v) { cv[n] = v; };
        voteext::initCvars(get, set, 6, 2);
        CHECK(cv["ui_iw2_vote_bots"] == "6" && cv["ui_iw2_vote_botskill"] == "2" && cv["ui_iw2_vote_class"] == "sniper" && cv["ui_iw2_vote_allow"] == "0");
        CHECK(voteext::botsCommand(get) == "callvote bots 6" && voteext::botSkillCommand(get) == "callvote botskill 2");
        CHECK(voteext::weaponCommand(get) == "callvote weapon sniper off");
        voteext::stepBots(5, get, set);
        voteext::stepBots(5, get, set);
        CHECK(cv["ui_iw2_vote_bots"] == "16");
        for (int i = 0; i < 4; ++i) voteext::stepBots(5, get, set);
        CHECK(cv["ui_iw2_vote_bots"] == "30"); // the vote's limit
        for (int i = 0; i < 8; ++i) voteext::stepBots(-5, get, set);
        CHECK(cv["ui_iw2_vote_bots"] == "0");
        cv["ui_iw2_vote_class"] = "grenades";
        cv["ui_iw2_vote_allow"] = "1";
        CHECK(voteext::weaponCommand(get) == "callvote weapon grenades on");
        voteext::initCvars(get, set, -1, -1); // a network client: the values stay
        CHECK(cv["ui_iw2_vote_bots"] == "0" && cv["ui_iw2_vote_class"] == "grenades");
        std::map<std::string, std::string> en, pl;
        for (const auto& [k, t] : voteext::localizedStrings("english")) en[k] = t;
        for (const auto& [k, t] : voteext::localizedStrings("polish")) pl[k] = t;
        CHECK(en.size() == pl.size() && en["IW2_VOTE_6_BOTS"] == "6. Bots" && pl["IW2_VOTE_6_BOTS"] == "6. Boty");
    }

    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << (failures ? "mpvotemenus: FAILED\n" : "mpvotemenus: ok (IW2_MAIN not set, the shipped menus were skipped)\n");
        return failures ? 1 : 0;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    MenuLibrary lib(vfs);
    CHECK(lib.loadFile("ui_mp/scriptmenus/callvote.menu"));
    for (const auto& e : lib.errors()) std::cerr << "menu error: " << e << "\n";
    CHECK(lib.errors().empty());
    for (const char* n : {"callvote", "changemap", "changegametype", "kickplayer", "iw2_votebots", "iw2_voteweapons"}) {
        CHECK(lib.find(n) != nullptr && !menuIsHidden(n));
        if (!lib.find(n)) return 1;
        checkFits(*lib.find(n));
    }
    const Menu& callvote = *lib.find("callvote");
    // The five shipped entries and openiw2's two below them, 24 apart, in the same column and look.
    {
        const Item* kick = byName(callvote, "button_kickplayer");
        const Item* bots = byName(callvote, "button_iw2_votebots");
        const Item* weapons = byName(callvote, "button_iw2_voteweapons");
        CHECK(kick && bots && weapons);
        if (kick && bots && weapons) {
            CHECK(bots->rect.x == kick->rect.x && weapons->rect.x == kick->rect.x);
            CHECK(bots->rect.y == kick->rect.y + 24 && weapons->rect.y == kick->rect.y + 48 && bots->rect.h == kick->rect.h);
            CHECK(bots->textScale == kick->textScale && bots->textStyle == kick->textStyle && bots->type == kick->type);
            CHECK(bots->text == "@IW2_VOTE_6_BOTS" && weapons->text == "@IW2_VOTE_7_WEAPONS");
        }
        std::string keys;
        for (const auto& k : callvote.execKeys) keys += k.first;
        CHECK(keys == "1234567");
    }

    // The lists behind the menus: the map list and the gametype row (create-server model), the player list.
    MpServerSetup setup;
    std::map<std::string, std::string> cv;
    std::vector<std::string> lines, opened;
    std::vector<std::string> players = {"host", "anna", "^2bot0"};
    VotePlayerList playerList;
    MenuEnv env;
    env.getCvar = [&](const std::string& n) { return cv.count(n) ? cv[n] : std::string(); };
    env.setCvar = [&](const std::string& n, const std::string& v) { cv[n] = v; };
    env.exec = [&](const std::string& t) { lines.push_back(t); };
    env.feederCount = [&](int f) {
        if (f == MpServerSetup::kFeederAllMaps) return setup.mapCount();
        if (f == kFeederPlayerList) return playerList.count(0, [&] { return players; });
        return 0;
    };
    env.feederText = [&](int f, int row, int) {
        if (f == MpServerSetup::kFeederAllMaps) return setup.mapText(row);
        if (f == kFeederPlayerList) return playerList.text(row);
        return std::string();
    };
    env.feederSelect = [&](int f, int row) {
        if (f == MpServerSetup::kFeederAllMaps) setup.selectMap(row, env.setCvar);
        if (f == kFeederPlayerList) playerList.select(row);
    };
    env.ownerDrawKeyed = [](int od) { return od == MpServerSetup::kOwnerDrawNetGametype; };
    env.ownerDrawKey = [&](int od, int step) {
        if (od != MpServerSetup::kOwnerDrawNetGametype) return false;
        setup.cycleGametype(step, env.getCvar, env.setCvar);
        return true;
    };
    env.uiScript = [&](const std::string& name, const Command&) {
        if (name == "votemap") lines.push_back(setup.voteMapCommand(env.getCvar));
        else if (name == "votetypemap") lines.push_back(setup.voteTypeMapCommand(env.getCvar));
        else if (name == "votetempban") lines.push_back(playerList.kickCommand(true));
        else if (name == "iw2votebots") lines.push_back(voteext::botsCommand(env.getCvar));
        else if (name == "iw2votebotskill") lines.push_back(voteext::botSkillCommand(env.getCvar));
        else if (name == "iw2voteweapon") lines.push_back(voteext::weaponCommand(env.getCvar));
        else if (name == "iw2votebotsminus5") voteext::stepBots(-5, env.getCvar, env.setCvar);
        else if (name == "iw2votebotsplus5") voteext::stepBots(5, env.getCvar, env.setCvar);
        else lines.push_back("uiScript " + name);
    };
    MenuStack st(lib, env);

    // A client that never opened the create-server screen: the lists are prepared when the vote menu opens.
    CHECK(setup.mapCount() == 0);
    const int row = setup.prepareVoteLists(vfs, "tdm", "mp_carentan", env.getCvar, env.setCvar);
    voteext::initCvars(env.getCvar, env.setCvar, 4, 3);
    CHECK(setup.gametypes().size() >= 5 && setup.mapCount() >= 15);
    CHECK(setup.gametypes()[size_t(std::atoi(cv["ui_netGametype"].c_str()))].name == "tdm");
    CHECK(row > 0 && setup.arenas()[size_t(setup.arenaOfRow(row))].map == "mp_carentan" && cv["ui_currentNetMap"] == std::to_string(setup.arenaOfRow(row)));
    CHECK(!setup.mapText(0).empty() && setup.mapText(0).rfind("mp_", 0) != 0); // long names, not file names
    CHECK(setup.voteMapCommand(env.getCvar) == "callvote map mp_carentan");
    CHECK(setup.voteTypeMapCommand(env.getCvar) == "callvote typemap tdm mp_carentan" && setup.voteGameCommand(env.getCvar) == "callvote g_gametype tdm");
    CHECK(voteDisplayMapNames("GAME_VOTE_MAP\x15mp_carentan", setup.mapLongNames()) == "GAME_VOTE_MAP\x15" + setup.mapText(row));

    // callvote: keys 1 and 2 run the lines, 3..7 open the other menus.
    CHECK(st.open("callvote"));
    CHECK(st.execKey('1') && lines.size() == 1 && lines[0] == "cmd callvote map_restart" && st.empty());
    CHECK(st.open("callvote") && st.execKey('2') && lines.back() == "cmd callvote map_rotate");
    lines.clear();
    // changemap: the list has the maps; a click on a row selects it; OK votes for it.
    CHECK(st.open("callvote") && st.execKey('3') && st.top() && st.top()->name == "changemap");
    {
        const Menu& m = *lib.find("changemap");
        const Item* list = nullptr;
        for (const auto& it : m.items)
            if (it->type == 6) list = it.get();
        CHECK(list && list->feeder == MpServerSetup::kFeederAllMaps && env.feederCount(list->feeder) == setup.mapCount());
        if (list) {
            st.setFeederSelection(MpServerSetup::kFeederAllMaps, 0);
            CHECK(st.click(list->rect.x + 20, list->rect.y + list->elementHeight * 2.5f)); // the third row
            CHECK(cv["ui_currentNetMap"] == std::to_string(setup.arenaOfRow(2)));
        }
        const Item* ok = byText(m, "@MPUI_OK");
        CHECK(ok && st.click(ok->rect.x + 5, ok->rect.y + 12));
        CHECK(lines.size() == 1 && lines[0] == "callvote map " + setup.arenas()[size_t(setup.arenaOfRow(2))].map && st.empty());
    }
    lines.clear();
    // changegametype: a click on the gametype row steps the gametype; OK votes for the gametype and the map.
    CHECK(st.open("callvote") && st.execKey('4') && st.top() && st.top()->name == "changegametype");
    {
        const Menu& m = *lib.find("changegametype");
        const Item* gt = nullptr;
        for (const auto& it : m.items)
            if (it->ownerDraw == MpServerSetup::kOwnerDrawNetGametype) gt = it.get();
        CHECK(gt != nullptr);
        const std::string before = cv["ui_netGametype"];
        if (gt) CHECK(st.click(gt->rect.x + 5, gt->rect.y + 12));
        CHECK(cv["ui_netGametype"] != before);
        const Item* ok = byText(m, "@MPUI_OK");
        CHECK(ok && st.click(ok->rect.x + 5, ok->rect.y + 12));
        CHECK(lines.size() == 1 && lines[0] == setup.voteTypeMapCommand(env.getCvar) && lines[0].rfind("callvote typemap ", 0) == 0);
    }
    lines.clear();
    // kickplayer: the list has the players; OK votes for the selected one.
    CHECK(st.open("callvote") && st.execKey('5') && st.top() && st.top()->name == "kickplayer");
    {
        const Menu& m = *lib.find("kickplayer");
        const Item* list = nullptr;
        for (const auto& it : m.items)
            if (it->type == 6) list = it.get();
        CHECK(list && list->feeder == kFeederPlayerList && env.feederCount(kFeederPlayerList) == 3);
        CHECK(env.feederText(kFeederPlayerList, 2, 0) == "bot0");
        if (list) CHECK(st.click(list->rect.x + 20, list->rect.y + list->elementHeight * 1.5f)); // the second row
        const Item* ok = byText(m, "@MPUI_OK");
        CHECK(ok && st.click(ok->rect.x + 5, ok->rect.y + 12));
        CHECK(lines.size() == 1 && lines[0] == "callvote tempBanUser \"anna\"");
    }
    lines.clear();
    // openiw2: bots (the value row steps by one, the buttons by five, OK votes) and bot skill.
    CHECK(st.open("callvote") && st.execKey('6') && st.top() && st.top()->name == "iw2_votebots");
    {
        const Menu& m = *lib.find("iw2_votebots");
        const Item* value = byName(m, "iw2_vote_bots");
        const Item* plus = byName(m, "iw2_vote_bots_plus");
        const Item* minus = byName(m, "iw2_vote_bots_minus");
        const Item* ok = byName(m, "iw2_vote_bots_ok");
        CHECK(value && plus && minus && ok && value->floatList.size() == 31);
        if (value && plus && minus && ok) {
            CHECK(st.click(value->rect.x + 5, value->rect.y + 12) && cv["ui_iw2_vote_bots"] == "5");
            CHECK(st.click(plus->rect.x + 5, plus->rect.y + 12) && cv["ui_iw2_vote_bots"] == "10");
            CHECK(st.click(minus->rect.x + 5, minus->rect.y + 12) && st.click(minus->rect.x + 5, minus->rect.y + 12) && cv["ui_iw2_vote_bots"] == "0");
            CHECK(st.click(plus->rect.x + 5, plus->rect.y + 12));
            CHECK(st.click(ok->rect.x + 5, ok->rect.y + 12) && lines.size() == 1 && lines[0] == "callvote bots 5" && st.empty());
        }
        lines.clear();
        CHECK(st.open("iw2_votebots"));
        const Item* skill = byName(m, "iw2_vote_botskill");
        const Item* skillOk = byName(m, "iw2_vote_botskill_ok");
        CHECK(skill && skillOk && skill->floatList.size() == 4);
        if (skill && skillOk) {
            CHECK(st.click(skill->rect.x + 5, skill->rect.y + 12) && cv["ui_iw2_vote_botskill"] == "0"); // 3 wraps to 0
            CHECK(st.click(skillOk->rect.x + 5, skillOk->rect.y + 12) && lines.size() == 1 && lines[0] == "callvote botskill 0");
        }
    }
    lines.clear();
    // openiw2: weapons (five presets, one class with allow / forbid).
    CHECK(st.open("callvote") && st.execKey('7') && st.top() && st.top()->name == "iw2_voteweapons");
    {
        const Menu& m = *lib.find("iw2_voteweapons");
        const Item* preset = byName(m, "iw2_vote_preset_nosnipers");
        CHECK(preset && st.click(preset->rect.x + 5, preset->rect.y + 12));
        CHECK(lines.size() == 1 && lines[0] == "cmd callvote weapons nosnipers" && st.empty());
        int presets = 0;
        for (const auto& it : m.items) presets += it->name.rfind("iw2_vote_preset_", 0) == 0;
        CHECK(presets == 5);
        lines.clear();
        CHECK(st.open("iw2_voteweapons"));
        const Item* cls = byName(m, "iw2_vote_class");
        const Item* allow = byName(m, "iw2_vote_allow");
        const Item* ok = byName(m, "iw2_vote_weapon_ok");
        CHECK(cls && allow && ok && cls->strList.size() == 7 && allow->floatList.size() == 2);
        if (cls && allow && ok) {
            CHECK(st.click(cls->rect.x + 5, cls->rect.y + 12) && cv["ui_iw2_vote_class"] == "smg"); // sniper -> the next class
            CHECK(st.click(allow->rect.x + 5, allow->rect.y + 12) && cv["ui_iw2_vote_allow"] == "1");
            CHECK(st.click(ok->rect.x + 5, ok->rect.y + 12) && lines.size() == 1 && lines[0] == "callvote weapon smg on");
        }
    }
    // The in-game menu leads to the vote menu again (the hide table keeps the entry) and the settings pages keep "allow voting".
    {
        MenuLibrary mp(vfs);
        mp.loadFile("ui_mp/scriptmenus/ingame.menu");
        const Menu* ingame = mp.find("ingame");
        CHECK(ingame && byName(*ingame, "button_callvote"));
        mp.loadFile("ui_mp/createserver.menu");
        mp.loadFile("ui_mp/options_multi.menu");
        bool allowRow = false, yesKey = false, noKey = false;
        for (const auto& m : mp.menus())
            for (const auto& it : m->items) {
                allowRow = allowRow || it->dvar == "g_allowvote";
                yesKey = yesKey || it->dvar == "vote yes";
                noKey = noKey || it->dvar == "vote no";
            }
        CHECK(allowRow && yesKey && noKey);
    }
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "mpvotemenus: ok\n";
    return 0;
}
