// Voting in a multiplayer world (docs/spec/mp-vote.md): a server with its own player and two network clients on
// mp_toujane (dm). The client commands through the network game, the prints each client gets, the four configstrings and
// their announcements, the voted bit of the player state, pass, fail and the vote time with the abstain weight, the
// command a passed vote hands to the server console, the intermission rule, and the openiw2 vote commands (bot number,
// bot skill, weapon list, and the restart a weapon vote that forbids a class causes) on the world. Needs IW2_MAIN (and IW2_NAV_CACHE for the bots' graph).
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/mpbots.h"
#include "game/world.h"
#include "netgame/worldgame.h"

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
using game::World;

int32_t getI(const std::vector<uint8_t>& v, size_t off) {
    int32_t i = 0;
    if (v.size() >= off + 4) std::memcpy(&i, v.data() + off, 4);
    return i;
}

struct Server {
    World host;
    netgame::WorldGame game;
    int local = -1;
    std::vector<std::pair<int, std::string>> sent; // (slot, server command)
    std::vector<std::string> localPrints;

    explicit Server(const fs::Vfs& vfs) : host(vfs, "mp_toujane", true), game(nullptr, "", "", 7, 8) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = "mp_toujane";
        host.cvars["sv_maxclients"] = "8";
        host.mpStart("dm");
        local = host.mpConnect("host");
        host.mpBegin(local);
        host.frame();
        game.setWorld(&host, "mp_toujane", "dm", 7);
        game.worldOwnedByHost = true;
        game.sendCommand = [this](int slot, const std::string& t) { sent.push_back({slot, t}); };
    }
    int join(int slot, const std::string& name) {
        CHECK(game.clientConnect(slot, "\\name\\" + name));
        const int n = game.clientNumber(slot);
        host.mpBegin(n);
        host.frame();
        return n;
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) {
            host.frame();
            game.runFrame(0);
            for (const auto& c : host.takeClientCommands())
                if (c.name == "print") localPrints.push_back(c.arg);
        }
    }
    bool sentTo(int slot, const std::string& text) const {
        return std::find(sent.begin(), sent.end(), std::make_pair(slot, text)) != sent.end();
    }
    bool localPrint(const std::string& text) const { return std::find(localPrints.begin(), localPrints.end(), text) != localPrints.end(); }
    void clear() {
        sent.clear();
        localPrints.clear();
    }
};

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "IW2_MAIN not set, skipped\n";
        return 0;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);

    Server s(vfs);
    World& w = s.host;
    const int a = s.join(1, "anna"), b = s.join(2, "^1bo^7b");
    s.frames(2);
    // Before they join the game the clients are on the spectator team: no call, no vote.
    s.clear();
    s.game.clientCommand(1, "callvote map_restart");
    s.frames(1);
    CHECK(s.sentTo(1, "e \"GAME_NOSPECTATORCALLVOTE\"") && w.mpVoteConfig(0).empty());
    w.mpAutoJoin(s.local);
    w.mpAutoJoin(a);
    w.mpAutoJoin(b);
    s.frames(5);
    CHECK(w.mpTeamOf(w.mpClientEntity(a)) != 3);

    // ---- a call from a network client: prints, configstrings, the voted bit ----
    s.clear();
    const int t0 = int(w.timeMs());
    s.game.clientCommand(1, "callvote map mp_carentan");
    CHECK(w.mpVoteConfig(0) == std::to_string(t0 + 30000) && w.mpVoteConfig(1) == "GAME_VOTE_MAP\x15mp_carentan");
    CHECK(w.mpVoteConfig(2) == "1" && w.mpVoteConfig(3) == "0");
    CHECK(w.mpVoted(a) && !w.mpVoted(b) && !w.mpVoted(s.local));
    s.frames(1);
    CHECK(s.sentTo(1, "e \"GAME_CALLEDAVOTE\x15" "anna\"") && s.sentTo(2, "e \"GAME_CALLEDAVOTE\x15" "anna\"") && s.localPrint("GAME_CALLEDAVOTE\x15" "anna"));
    // The four configstrings go to the clients as they change and are in a new client's gamestate.
    CHECK(s.sentTo(-1, "d 15 " + std::to_string(t0 + 30000)) && s.sentTo(-1, "d 16 GAME_VOTE_MAP\x15mp_carentan"));
    CHECK(s.sentTo(-1, "d 17 1") && s.sentTo(-1, "d 18 0"));
    {
        const auto cs = s.game.configstrings();
        CHECK(cs.count(15) && cs.at(15) == std::to_string(t0 + 30000) && cs.count(16) && cs.count(17) && cs.count(18));
    }
    // The player state's eFlags bit 0x100000: set for the caller only.
    CHECK((getI(s.game.snapshot(1).ps, 160) & game::kVotedFlag) != 0);
    CHECK((getI(s.game.snapshot(2).ps, 160) & game::kVotedFlag) == 0);
    // A second call, a second vote of the caller, an unknown type.
    s.clear();
    s.game.clientCommand(2, "callvote map_rotate");
    s.game.clientCommand(1, "vote yes");
    s.frames(1);
    CHECK(s.sentTo(2, "e \"GAME_VOTEALREADYINPROGRESS\"") && s.sentTo(1, "e \"GAME_VOTEALREADYCAST\""));
    // The host votes no from its own process, the third client yes: 2 of 3 pass.
    s.clear();
    CHECK(w.mpClientCommand(s.local, "vote no"));
    CHECK(w.mpVoteConfig(3) == "1" && w.mpVoted(s.local));
    s.frames(1);
    CHECK(s.localPrint("GAME_VOTECAST") && !w.mpVoteConfig(0).empty());
    CHECK(s.sentTo(-1, "d 18 1"));
    s.game.clientCommand(2, "vote yes");
    s.frames(1);
    CHECK(s.sentTo(2, "e \"GAME_VOTECAST\"") && s.sentTo(1, "e \"GAME_VOTEPASSED\"") && s.sentTo(2, "e \"GAME_VOTEPASSED\"") && s.localPrint("GAME_VOTEPASSED"));
    CHECK(w.mpVoteConfig(0).empty() && w.mpVoteConfig(2) == "2");
    CHECK(s.sentTo(-1, "d 15 ") && s.sentTo(-1, "d 17 2"));
    CHECK(!s.game.configstrings().count(15));
    // The command waits 3000 ms, then it is handed to the server console.
    CHECK(w.mpTakeConsoleCommands().empty());
    s.frames(58);
    CHECK(w.mpTakeConsoleCommands().empty());
    s.frames(4);
    CHECK(w.mpTakeConsoleCommands() == std::vector<std::string>{"map mp_carentan"});
    s.frames(2);
    CHECK(w.mpTakeConsoleCommands().empty());

    // ---- a no fails it at once with three voting clients only when two say no ----
    s.clear();
    CHECK(w.mpClientCommand(s.local, "callvote kick BOB")); // the name without its colour codes, any case
    CHECK(w.mpVoteConfig(1) == "GAME_VOTE_KICK\x15(" + std::to_string(b) + ")^1bo^7b");
    s.game.clientCommand(1, "vote no");
    s.frames(1);
    CHECK(!w.mpVoteConfig(0).empty());
    s.game.clientCommand(2, "vote no");
    s.frames(1);
    CHECK(s.sentTo(1, "e \"GAME_VOTEFAILED\"") && w.mpVoteConfig(0).empty());
    s.frames(70);
    CHECK(w.mpTakeConsoleCommands().empty()); // a failed vote runs nothing

    // ---- the vote time: nobody else votes, the abstain weight decides ----
    s.clear();
    s.game.clientCommand(1, "callvote map_restart");
    s.frames(598);
    CHECK(!w.mpVoteConfig(0).empty() && s.sent.end() == std::find_if(s.sent.begin(), s.sent.end(), [](const auto& c) { return c.second == "e \"GAME_VOTEPASSED\"" || c.second == "e \"GAME_VOTEFAILED\""; }));
    s.frames(4);
    CHECK(s.sentTo(1, "e \"GAME_VOTEFAILED\"") && w.mpVoteConfig(0).empty()); // 1 > ceil(2 * 0.5) is false
    w.cvars["g_voteAbstainWeight"] = "0";
    s.clear();
    s.game.clientCommand(1, "callvote map_restart");
    s.frames(602);
    CHECK(s.sentTo(1, "e \"GAME_VOTEPASSED\""));
    s.frames(62);
    CHECK(w.mpTakeConsoleCommands() == std::vector<std::string>{"fast_restart"});
    w.cvars["g_voteAbstainWeight"] = "0.5";

    // ---- g_allowVote off; the intermission screen takes no vote commands ----
    w.cvars["g_allowVote"] = "0";
    s.clear();
    s.game.clientCommand(1, "callvote map_restart");
    s.frames(1);
    CHECK(s.sentTo(1, "e \"GAME_VOTINGNOTENABLED\"") && w.mpVoteConfig(0).empty());
    w.cvars["g_allowVote"] = "1";
    {
        const auto state = w.mpClientEntity(a)->obj->get("sessionstate");
        w.mpClientEntity(a)->obj->set("sessionstate", script::Value("intermission"));
        s.clear();
        s.game.clientCommand(1, "callvote map_restart");
        s.frames(1);
        CHECK(w.mpVoteConfig(0).empty() && s.sent.end() == std::find_if(s.sent.begin(), s.sent.end(), [](const auto& c) { return c.first == 1 && c.second[0] == 'e'; }));
        w.mpClientEntity(a)->obj->set("sessionstate", state);
    }
    // A command that is neither is not taken.
    CHECK(!w.mpClientCommand(s.local, "say hello") && !w.mpClientCommand(99, "vote yes"));

    // ---- openiw2: bots are not voting clients; the bot and weapon votes and their commands ----
    w.mpSetBotSkill(3);
    CHECK(w.mpStepBotCount(2) && w.mpBotCount() == 1);
    s.frames(1);
    CHECK(w.mpStepBotCount(2) && w.mpBotCount() == 2);
    s.frames(1);
    CHECK(!w.mpStepBotCount(2));
    // Three players and two bots: two yes still pass at once (the bots are not counted).
    s.clear();
    s.game.clientCommand(1, "callvote bots 4");
    CHECK(w.mpVoteConfig(1) == "\x15" "bots: 4");
    s.game.clientCommand(2, "vote yes");
    s.frames(1);
    CHECK(s.sentTo(2, "e \"GAME_VOTEPASSED\""));
    s.frames(62);
    CHECK(w.mpTakeConsoleCommands() == std::vector<std::string>{"iw2_bots 4"});
    // Limits: 8 slots, 3 players.
    s.clear();
    s.game.clientCommand(1, "callvote bots 6");
    s.frames(1);
    CHECK(w.mpVoteConfig(0).empty() && s.sentTo(1, "e \"\x15the server has room for 5 bots at most\""));
    s.game.clientCommand(1, "callvote bots 2");
    s.frames(1);
    CHECK(w.mpVoteConfig(0).empty() && s.sentTo(1, "e \"\x15the server already has 2 bots\""));
    // The number is reached one bot at a time; the newest bot leaves first.
    while (w.mpStepBotCount(4)) s.frames(1);
    CHECK(w.mpBotCount() == 4);
    int highest = -1;
    for (size_t i = 0; i < w.mpState().clients.size(); ++i)
        if (w.mpIsBot(int(i))) highest = int(i);
    CHECK(w.mpStepBotCount(3) && w.mpBotCount() == 3 && !w.mpIsBot(highest));
    while (w.mpStepBotCount(0)) s.frames(1);
    CHECK(w.mpBotCount() == 0);
    while (w.mpStepBotCount(20)) s.frames(1); // the slots stop it: 8 - 3 players
    CHECK(w.mpBotCount() == 5);
    // The skill: every bot and the later ones.
    s.clear();
    s.game.clientCommand(1, "callvote botskill 1");
    CHECK(w.mpVoteConfig(1).rfind("\x15" "bot skill: 1 (", 0) == 0);
    s.game.clientCommand(2, "vote no");
    CHECK(w.mpClientCommand(s.local, "vote no"));
    s.frames(1);
    CHECK(w.mpVoteConfig(0).empty());
    w.mpApplyBotSkill(1);
    CHECK(w.mpBotSkillNow() == 1 && w.mpBotDescribe(highest).find(std::string("skill ") + game::botSkill(1).name) != std::string::npos);
    while (w.mpStepBotCount(0)) s.frames(1);

    // Weapons: everything is allowed at the start.
    {
        const auto now = w.mpWeaponClassesNow();
        CHECK(now.size() == 7);
        s.clear();
        s.game.clientCommand(1, "callvote weapon sniper off");
        CHECK(w.mpVoteConfig(1) == "\x15" "forbid sniper");
        s.game.clientCommand(2, "vote yes");
        s.frames(64);
        const auto cmds = w.mpTakeConsoleCommands();
        CHECK(cmds == std::vector<std::string>{"iw2_weapons rifle,bolt,smg,mg,shotgun,grenades; fast_restart"});
        CHECK(w.mpApplyWeaponList("rifle,bolt,smg,mg,shotgun,grenades").empty());
        CHECK(w.cvars["scr_allow_springfield"] == "0" && w.cvars["scr_allow_kar98ksniper"] == "0" && w.cvars["scr_allow_kar98k"] == "1");
        CHECK(w.cvars["iw2_weaponclasses"] == "rifle,bolt,smg,mg,shotgun" && w.cvars["scr_allow_fraggrenades"] == "1");
        const auto after = w.mpWeaponClassesNow();
        CHECK(after.size() == 6 && std::find(after.begin(), after.end(), "sniper") == after.end());
        // The same vote again changes nothing and is refused; a preset; a list a nation has no weapon for.
        s.clear();
        s.game.clientCommand(1, "callvote weapon sniper off");
        s.frames(1);
        CHECK(w.mpVoteConfig(0).empty() && s.sentTo(1, "e \"\x15sniper is already forbidden\""));
        s.game.clientCommand(1, "callvote weapons nogrenades");
        CHECK(w.mpVoteConfig(1) == "\x15weapons: no grenades" && !w.mpVoteConfig(0).empty());
        s.game.clientCommand(2, "vote no");
        CHECK(w.mpClientCommand(s.local, "vote no"));
        s.frames(1);
        CHECK(w.mpApplyWeaponList("bolt,grenades").find("american") != std::string::npos); // refused: nothing changes
        CHECK(w.cvars["iw2_weaponclasses"] == "rifle,bolt,smg,mg,shotgun");
        CHECK(w.mpApplyWeaponList("bolt,sniper").empty());
        CHECK(w.cvars["scr_allow_fraggrenades"] == "0" && w.cvars["scr_allow_smokegrenades"] == "0" && w.cvars["scr_allow_m1garand"] == "0");
        s.clear();
        s.game.clientCommand(1, "callvote weapon sniper off"); // would leave "bolt": the Americans have none
        s.frames(1);
        CHECK(w.mpVoteConfig(0).empty() && !s.sent.empty());
        CHECK(w.mpApplyWeaponList("all").empty() && w.mpWeaponClassesNow().size() == 7);
    }
    // A passed vote that forbids a class restarts the round, so the player who holds that class has to choose again; one that
    // only allows more weapons changes only the list.
    {
        auto persWeapon = [&](int n) {
            const script::Value pers = w.mpClientEntity(n)->obj->get("pers");
            if (!pers.isArray()) return std::string("<none>");
            for (const auto& [k, v] : std::get<script::ArrayPtr>(pers.v)->items)
                if (k.isString && k.s == "weapon") return v.toString();
            return std::string("<undefined>");
        };
        // The weapon the player holds at the start is thompson_mp (class smg); the others joined with their own.
        CHECK(persWeapon(a) == "thompson_mp");
        while (w.mpStepBotCount(2)) s.frames(1); // two bots that prefer a class that is forbidden below
        for (size_t i = 0; i < w.mpState().clients.size(); ++i)
            if (w.mpIsBot(int(i))) w.mpBotSetWeaponClass(int(i), "smg");
        s.frames(100);
        const int restarts = w.mpRestarts();
        s.clear();
        s.game.clientCommand(1, "callvote weapon smg off");
        CHECK(w.mpVoteConfig(1) == "\x15" "forbid smg");
        s.game.clientCommand(2, "vote yes");
        s.frames(64);
        const auto cmds = w.mpTakeConsoleCommands();
        CHECK(cmds == std::vector<std::string>{"iw2_weapons rifle,bolt,sniper,mg,shotgun,grenades; fast_restart"});
        // The host runs the two commands in order: the list, then the restart in place.
        CHECK(w.mpApplyWeaponList("rifle,bolt,sniper,mg,shotgun,grenades").empty() && w.mpQueueFastRestart());
        s.frames(8);
        CHECK(w.mpRestarts() == restarts + 1);
        CHECK(persWeapon(a) == "<undefined>" || persWeapon(a) == "<none>"); // the round began again: he chooses anew
        CHECK(w.cvars["scr_allow_thompson"] == "0" && w.cvars["scr_allow_greasegun"] == "0");
        // The menu's client dvars show the new set (the restart keeps each client's dvars, so the gametype must have set them again).
        {
            const auto& cv = w.mpState().clients[size_t(a)].cvars;
            const auto get = [&](const char* k) { const auto it = cv.find(k); return it == cv.end() ? std::string("<none>") : it->second; };
            CHECK(get("ui_allow_thompson") == "0" && get("ui_allow_kar98k") != "0" && get("ui_allow_kar98k") != "<none>");
        }
        // The weapon menu he gets refuses the forbidden weapon and takes an allowed one.
        const std::string wm = w.mpState().clients[size_t(a)].openMenu;
        w.mpMenuResponse(a, wm, "close");
        s.frames(2);
        w.mpMenuResponse(a, w.mpState().clients[size_t(a)].openMenu, "autoassign");
        s.frames(2);
        const std::string wmenu = w.mpState().clients[size_t(a)].openMenu;
        CHECK(wmenu.rfind("weapon_", 0) == 0 && persWeapon(a) == "<undefined>"); // the weapon menu opens
        for (const char* smg : {"greasegun_mp", "thompson_mp", "sten_mp", "PPS42_mp", "ppsh_mp", "mp40_mp"}) {
            w.mpMenuResponse(a, wmenu, smg); // every submachine gun is refused: the menu stays open, nothing is chosen
            s.frames(2);
            CHECK(persWeapon(a) == "<undefined>" && w.mpState().clients[size_t(a)].openMenu == wmenu);
        }
        for (const char* rifle : {"m1garand_mp", "enfield_mp", "mosin_nagant_mp", "kar98k_mp"}) {
            w.mpMenuResponse(a, wmenu, rifle); // the one that belongs to his nation is taken
            s.frames(2);
        }
        CHECK(persWeapon(a) != "<undefined>" && persWeapon(a) != "thompson_mp");
        // The bots choose again at their next weapon menu and take only allowed weapons.
        s.frames(200);
        int botsChosen = 0;
        for (size_t i = 0; i < w.mpState().clients.size(); ++i) {
            if (!w.mpIsBot(int(i))) continue;
            const std::string bw = persWeapon(int(i));
            CHECK(bw != "<undefined>" && bw != "greasegun_mp" && bw != "thompson_mp" && bw != "sten_mp" && bw != "PPS42_mp" && bw != "ppsh_mp" && bw != "mp40_mp");
            ++botsChosen;
        }
        CHECK(botsChosen == w.mpBotCount() && botsChosen > 0);
        // A vote that only allows more needs no restart.
        s.clear();
        s.game.clientCommand(1, "callvote weapons all");
        s.game.clientCommand(2, "vote yes");
        s.frames(64);
        CHECK(w.mpTakeConsoleCommands() == std::vector<std::string>{"iw2_weapons rifle,bolt,sniper,smg,mg,shotgun,grenades"});
        CHECK(w.mpApplyWeaponList("all").empty() && w.mpWeaponClassesNow().size() == 7);
    }

    // ---- g_oldVoting 0: the engine counts nothing ----
    w.cvars["g_oldVoting"] = "0";
    s.clear();
    s.game.clientCommand(1, "callvote map_restart");
    s.game.clientCommand(2, "vote yes");
    s.frames(2);
    CHECK(w.mpVoteConfig(0).empty() && s.sent.end() == std::find_if(s.sent.begin(), s.sent.end(), [](const auto& c) { return c.second[0] == 'e'; }));
    w.cvars["g_oldVoting"] = "1";

    // A client that leaves and a new one in its slot: no voted bit from the old one.
    s.game.clientCommand(1, "callvote map_restart");
    CHECK(w.mpVoted(a));
    s.game.clientDisconnect(1);
    const int a2 = s.join(1, "carl");
    CHECK(a2 == a && !w.mpVoted(a2));

    for (const std::string& e : w.vm().errors()) std::cerr << "script error: " << e << "\n";
    CHECK(w.vm().errors().empty());
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "mpvote_world: ok\n";
    return 0;
}
