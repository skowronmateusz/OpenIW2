// The vote rules (docs/spec/mp-vote.md, src/game/mpvote.cpp): callvote checks and vote types, the yes / no spelling,
// the count before and at the vote time with the abstain weight, the run delay of a passed vote, the configstrings, the
// script path (g_oldVoting 0) and the openiw2 vote types. No game files needed.
#include <iostream>
#include <string>
#include <vector>

#include "game/mpvote.h"

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

using namespace iw2::game;

VoteEnv env(int players, int bots = 0, int spectators = 0) {
    VoteEnv e;
    e.gametype = "dm";
    e.mapname = "mp_toujane";
    e.maxClients = 16;
    int n = 0;
    for (int i = 0; i < players; ++i, ++n) e.clients.push_back({n, "p" + std::to_string(n), true, false, false});
    for (int i = 0; i < spectators; ++i, ++n) e.clients.push_back({n, "s" + std::to_string(n), true, true, false});
    for (int i = 0; i < bots; ++i, ++n) e.clients.push_back({n, "bot" + std::to_string(n), true, false, true});
    e.mapExists = [](const std::string& m) { return m == "mp_toujane" || m == "MP_TOUJANE" || m == "mp_carentan"; }; // the file system ignores case
    e.gametypeInfo = [](const std::string& g, std::string& d) {
        if (g != "dm" && g != "tdm" && g != "DM" && g != "TDM") return false;
        d = g == "dm" || g == "DM" ? "MPUI_DEATHMATCH" : "MPUI_TEAM_DEATHMATCH";
        return true;
    };
    e.botSkill = 3;
    e.botSkillName = [](int n) { return std::string(n == 0 ? "recruit" : "skill" + std::to_string(n)); };
    e.weaponsNow = voteWeaponClasses();
    e.weaponListError = [](const std::string& list) { return list == "smg" ? std::string("bad list") : std::string(); };
    return e;
}

std::vector<std::string> line(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s + " ") {
        if (c == ' ') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else cur += c;
    }
    return out;
}

// The last print to `client` (-1: to everybody), "" when none.
std::string printTo(const VoteOut& o, int client) {
    std::string t;
    for (const auto& [c, text] : o.prints)
        if (c == client) t = text;
    return t;
}

struct Called {
    MpVote v;
    VoteOut out;
};
Called call(const VoteEnv& e, const std::string& text, int client = 0, int time = 1000) {
    Called c;
    c.v.callVote(client, line(text), time, e, c.out);
    return c;
}
} // namespace

int main() {
    // ---- checks in order ----
    {
        VoteEnv e = env(3, 0, 1);
        e.allowVote = false;
        CHECK(printTo(call(e, "callvote map_restart").out, 0) == "GAME_VOTINGNOTENABLED");
        e.allowVote = true;
        CHECK(printTo(call(e, "callvote map_restart", 3).out, 3) == "GAME_NOSPECTATORCALLVOTE");
        CHECK(printTo(call(e, "callvote map mp_carentan;quit").out, 0) == "GAME_INVALIDVOTESTRING");
        Called bad = call(e, "callvote nonsense");
        CHECK(bad.out.prints.size() == 2 && bad.out.prints[0].second == "GAME_INVALIDVOTESTRING");
        // The list of forms: the localized heading, then literal text naming every type the server takes.
        CHECK(bad.out.prints.size() == 2 && bad.out.prints[1].second.rfind("GAME_VOTECOMMANDSARE\x15 map_restart, map_rotate, map <map>, ", 0) == 0);
        for (const char* t : {"g_gametype <gametype>", "typemap <gametype> <map>", "kick <name>", "clientkick <number>", "tempBanUser <name>",
                              "tempBanClient <number>", "bots <0..30>", "botskill <0..3>", "weapon <class> <on|off>", "weapons <preset>"})
            CHECK(bad.out.prints.size() == 2 && bad.out.prints[1].second.find(std::string(", ") + t) != std::string::npos);
        CHECK(!bad.v.running());
        // a second call while a vote runs
        Called c = call(e, "callvote map_restart");
        CHECK(c.v.running());
        VoteOut o2;
        c.v.callVote(1, line("callvote map_rotate"), 2000, e, o2);
        CHECK(printTo(o2, 1) == "GAME_VOTEALREADYINPROGRESS");
        CHECK(c.v.command() == "fast_restart");
    }
    // ---- the start of a vote: time, counts, bit, configstrings, the print to everybody ----
    {
        const VoteEnv e = env(3);
        Called c = call(e, "CallVote MAP_RESTART", 1, 5000); // the type in any case
        CHECK(c.v.time() == 35000 && c.v.yes() == 1 && c.v.no() == 0);
        CHECK(c.v.voted(1) && !c.v.voted(0) && !c.v.voted(2));
        CHECK(c.v.config(0) == "35000" && c.v.config(1) == "GAME_VOTE_MAPRESTART" && c.v.config(2) == "1" && c.v.config(3) == "0");
        CHECK(printTo(c.out, -1) == "GAME_CALLEDAVOTE\x15p1");
        CHECK(c.out.console.empty());
    }
    // ---- the types: command and display text ----
    {
        const VoteEnv e = env(3);
        Called c = call(e, "callvote map_rotate");
        CHECK(c.v.command() == "map_rotate" && c.v.config(1) == "GAME_VOTE_NEXTMAP");
        c = call(e, "callvote map mp_carentan");
        CHECK(c.v.command() == "map mp_carentan" && c.v.config(1) == "GAME_VOTE_MAP\x15mp_carentan");
        CHECK(printTo(call(e, "callvote map mp_nowhere").out, 0) == "\x15the server doesn't have that map");
        c = call(e, "callvote g_gametype tdm");
        CHECK(c.v.command() == "g_gametype tdm; map_restart" && c.v.config(1) == "GAME_VOTE_GAMETYPE\x14MPUI_TEAM_DEATHMATCH");
        CHECK(printTo(call(e, "callvote g_gametype zz").out, 0) == "GAME_INVALIDGAMETYPE");
        c = call(e, "callvote typemap tdm mp_carentan");
        CHECK(c.v.command() == "g_gametype tdm; map mp_carentan");
        CHECK(c.v.config(1) == "GAME_VOTE_GAMETYPE\x14MPUI_TEAM_DEATHMATCH\x15 - \x14GAME_VOTE_MAP\x15mp_carentan");
        c = call(e, "callvote typemap DM mp_carentan"); // the running gametype is dropped
        CHECK(c.v.command() == "map mp_carentan" && c.v.config(1) == "GAME_VOTE_MAP\x15mp_carentan");
        c = call(e, "callvote typemap tdm MP_TOUJANE"); // the running map is dropped
        CHECK(c.v.command() == "g_gametype tdm; map_restart" && c.v.config(1) == "GAME_VOTE_GAMETYPE\x14MPUI_TEAM_DEATHMATCH");
        CHECK(printTo(call(e, "callvote typemap dm mp_toujane").out, 0) == "GAME_TYPEMAP_NOCHANGE");
        CHECK(printTo(call(e, "callvote typemap zz mp_toujane").out, 0) == "GAME_INVALIDGAMETYPE");
        CHECK(printTo(call(e, "callvote typemap tdm").out, 0) == "\x15the server doesn't have that map");
    }
    // ---- kicks ----
    {
        VoteEnv e = env(3);
        e.clients[2].name = "^1Red^7Baron";
        Called c = call(e, "callvote kick redbaron");
        CHECK(c.v.command() == "clientkick \"2\"" && c.v.config(1) == "GAME_VOTE_KICK\x15(2)^1Red^7Baron");
        c = call(e, "callvote tempBanUser p1");
        CHECK(c.v.command() == "tempBanClient \"1\"" && c.v.config(1) == "GAME_VOTE_KICK\x15(1)p1");
        c = call(e, "callvote clientkick 1");
        CHECK(c.v.command() == "clientkick \"1\"");
        c = call(e, "callvote TEMPBANCLIENT 0");
        CHECK(c.v.command() == "tempBanClient \"0\"");
        CHECK(printTo(call(e, "callvote kick nobody").out, 0) == "GAME_CLIENTNOTONSERVER");
        CHECK(printTo(call(e, "callvote clientkick abc").out, 0) == "GAME_CLIENTNOTONSERVER"); // not a number is not client 0
        CHECK(printTo(call(e, "callvote clientkick 9").out, 0) == "GAME_CLIENTNOTONSERVER");
        e.clients[1].connected = false; // still connecting
        CHECK(printTo(call(e, "callvote clientkick 1").out, 0) == "GAME_CLIENTNOTONSERVER");
        e.clients[1].connected = true;
        e.clients[1].name = "RedBaron"; // two clients of one name: the later slot
        e.clients[2].name = "redbaron";
        CHECK(call(e, "callvote kick REDBARON").v.command() == "clientkick \"2\"");
    }
    // ---- vote: checks and the three character tests ----
    {
        const VoteEnv e = env(5, 0, 1);
        MpVote idle;
        VoteOut o;
        idle.vote(1, line("vote yes"), e, o);
        CHECK(printTo(o, 1) == "GAME_NOVOTEINPROGRESS");
        struct Case { const char* text; bool yes; };
        for (const Case k : {Case{"vote yes", true}, {"vote y", true}, {"vote no", false}, {"vote Yes", false}, {"vote 1", false},
                             {"vote", false}, {"vote nY", true}, {"vote x1", true}, {"VOTE yes", true}}) {
            Called c = call(e, "callvote map_restart");
            VoteOut vo;
            c.v.vote(1, line(k.text), e, vo);
            CHECK(printTo(vo, 1) == "GAME_VOTECAST");
            CHECK(c.v.yes() == (k.yes ? 2 : 1) && c.v.no() == (k.yes ? 0 : 1));
            CHECK(c.v.config(2) == std::to_string(c.v.yes()) && c.v.config(3) == std::to_string(c.v.no()));
            CHECK(c.v.voted(1));
            VoteOut again;
            c.v.vote(1, line("vote no"), e, again);
            CHECK(printTo(again, 1) == "GAME_VOTEALREADYCAST");
            VoteOut caller;
            c.v.vote(0, line("vote no"), e, caller); // the caller has voted by calling
            CHECK(printTo(caller, 0) == "GAME_VOTEALREADYCAST");
            VoteOut spec;
            c.v.vote(5, line("vote yes"), e, spec);
            CHECK(printTo(spec, 5) == "GAME_NOSPECTATORVOTE" && !c.v.voted(5));
        }
    }
    // ---- the count before the vote time ----
    {
        const VoteEnv e = env(5, 0, 2); // 5 voting clients: 3 yes pass, 3 no fail
        Called c = call(e, "callvote map_rotate", 0, 1000);
        VoteOut o;
        c.v.check(1050, e, o);
        CHECK(o.prints.empty() && c.v.running());
        c.v.vote(1, line("vote yes"), e, o);
        c.v.check(1100, e, o);
        CHECK(c.v.running());
        c.v.vote(2, line("vote yes"), e, o);
        VoteOut done;
        c.v.check(1150, e, done);
        CHECK(printTo(done, -1) == "GAME_VOTEPASSED" && !c.v.running() && c.v.runTime() == 4150);
        CHECK(c.v.config(0).empty() && c.v.config(1) == "GAME_VOTE_NEXTMAP" && c.v.config(2) == "3");
        // The command runs in the first frame past the run time.
        VoteOut wait;
        c.v.check(4150, e, wait);
        CHECK(wait.console.empty());
        c.v.check(4200, e, wait);
        CHECK(wait.console == std::vector<std::string>{"map_rotate"} && c.v.runTime() == 0);
        VoteOut none;
        c.v.check(4250, e, none);
        CHECK(none.console.empty());

        Called f = call(e, "callvote map_rotate", 0, 1000);
        VoteOut fo;
        f.v.vote(1, line("vote no"), e, fo);
        f.v.vote(2, line("vote no"), e, fo);
        f.v.check(1100, e, fo);
        CHECK(f.v.running()); // 2 no of 5: not above 5 - 3
        f.v.vote(3, line("vote no"), e, fo);
        VoteOut failed;
        f.v.check(1150, e, failed);
        CHECK(printTo(failed, -1) == "GAME_VOTEFAILED" && !f.v.running() && f.v.runTime() == 0 && f.v.config(0).empty());
        // Two voting clients: the caller alone does not pass (needs 2), one no fails it.
        const VoteEnv two = env(2);
        Called t = call(two, "callvote map_rotate", 0, 1000);
        VoteOut to;
        t.v.check(1050, two, to);
        CHECK(t.v.running());
        t.v.vote(1, line("vote no"), two, to);
        VoteOut tf;
        t.v.check(1100, two, tf);
        CHECK(printTo(tf, -1) == "GAME_VOTEFAILED");
    }
    // ---- the count at the vote time: the abstain weight ----
    {
        // 6 voting clients, the caller and one more say yes, nobody says no: 4 abstain.
        auto atEnd = [](float weight, int yesVotes, int noVotes, int voters = 6) {
            VoteEnv e = env(voters);
            e.abstainWeight = weight;
            Called c = call(e, "callvote map_rotate", 0, 1000);
            VoteOut o;
            for (int i = 1; i < yesVotes; ++i) c.v.vote(i, line("vote yes"), e, o);
            for (int i = 0; i < noVotes; ++i) c.v.vote(yesVotes + i, line("vote no"), e, o);
            VoteOut before;
            c.v.check(30950, e, before);
            if (!before.prints.empty()) return std::string("early");
            VoteOut end;
            c.v.check(31000, e, end); // level time == vote time
            return printTo(end, -1);
        };
        CHECK(atEnd(0.5f, 2, 0) == "GAME_VOTEFAILED");  // 2 > ceil(4 * 0.5) = 2 is false
        CHECK(atEnd(0.5f, 3, 0) == "GAME_VOTEPASSED");  // 3 > ceil(3 * 0.5) = 2
        CHECK(atEnd(0.0f, 1, 0) == "GAME_VOTEPASSED");  // abstainers do not count: 1 > 0
        CHECK(atEnd(0.0f, 2, 2) == "GAME_VOTEFAILED");  // 2 > 2 is false
        CHECK(atEnd(0.0f, 3, 2) == "GAME_VOTEPASSED");
        CHECK(atEnd(1.0f, 3, 0) == "GAME_VOTEFAILED");  // every abstainer is a no: 3 > 3 is false
        CHECK(atEnd(0.25f, 2, 0) == "GAME_VOTEPASSED"); // 2 > ceil(1.0) = 1
        CHECK(atEnd(0.3f, 2, 0) == "GAME_VOTEFAILED");  // 2 > ceil(1.2) = 2 is false
        // The product keeps the precision of the float weight: 0.2 is stored a little above 1/5, so 5 abstainers give a
        // product just above 1 and count as 2 (a product rounded to a float first would be exactly 1).
        CHECK(atEnd(0.2f, 2, 0, 7) == "GAME_VOTEFAILED");
        CHECK(atEnd(0.2f, 3, 0, 8) == "GAME_VOTEPASSED");  // 3 > 2
    }
    // ---- a new call while a passed vote waits runs that vote's command at once ----
    {
        const VoteEnv e = env(1);
        Called c = call(e, "callvote map mp_carentan", 0, 1000);
        VoteOut o;
        c.v.check(1050, e, o); // one voting client: passed at once
        CHECK(printTo(o, -1) == "GAME_VOTEPASSED" && c.v.runTime() == 4050);
        VoteOut next;
        c.v.callVote(0, line("callvote map_restart"), 2000, e, next);
        CHECK(next.console == std::vector<std::string>{"map mp_carentan"});
        CHECK(c.v.running() && c.v.command() == "fast_restart" && c.v.runTime() == 0);
        // An unknown type does not run the waiting command.
        Called d = call(e, "callvote map mp_carentan", 0, 1000);
        VoteOut o2;
        d.v.check(1050, e, o2);
        VoteOut bad;
        d.v.callVote(0, line("callvote zz"), 2000, e, bad);
        CHECK(bad.console.empty() && d.v.runTime() == 4050);
    }
    // ---- a connecting client starts without the voted bit ----
    {
        const VoteEnv e = env(3);
        Called c = call(e, "callvote map_rotate", 1);
        CHECK(c.v.voted(1));
        c.v.clientConnected(1);
        CHECK(!c.v.voted(1));
    }
    // ---- g_oldVoting 0: the scripts are told, the engine counts nothing ----
    {
        VoteEnv e = env(3, 0, 1);
        e.oldVoting = false;
        Called c = call(e, "callvote anything at all", 3); // a spectator, an unknown type: the script decides
        CHECK(!c.v.running() && c.out.prints.empty());
        CHECK(c.out.notifies.size() == 1 && c.out.notifies[0].client == 3 && c.out.notifies[0].name == "call_vote");
        CHECK(c.out.notifies.size() == 1 && c.out.notifies[0].args == (std::vector<std::string>{"anything", "at", "all"}));
        CHECK(printTo(call(e, "callvote a;b").out, 0) == "GAME_INVALIDVOTESTRING");
        VoteOut o;
        c.v.vote(1, line("vote yes"), e, o);
        c.v.vote(2, line("vote nope"), e, o);
        CHECK(o.prints.empty() && o.notifies.size() == 2 && o.notifies[0].name == "vote");
        CHECK(o.notifies.size() == 2 && o.notifies[0].args[0] == "yes" && o.notifies[1].args[0] == "no");
        VoteOut none;
        c.v.check(99999, e, none);
        CHECK(none.prints.empty() && none.console.empty());
        // The script's display built-ins.
        c.v.scriptSetString("GAME_VOTE_NEXTMAP");
        CHECK(c.v.config(1) == "GAME_VOTE_NEXTMAP" && c.v.config(0) == "0" && c.v.config(2) == "0" && c.v.config(3) == "0");
        c.v.scriptSetTime(42000);
        CHECK(c.v.config(0) == "42000");
        c.v.scriptSetYes(4);
        c.v.scriptSetNo(2);
        CHECK(c.v.config(2) == "4" && c.v.config(3) == "2");
    }
    // ---- openiw2: bots do not vote and are not counted ----
    {
        const VoteEnv e = env(1, 7); // one player among seven bots
        CHECK(MpVote::votingClients(e) == 1);
        Called c = call(e, "callvote map_rotate", 0, 1000);
        VoteOut o;
        c.v.vote(3, line("vote no"), e, o); // a bot's vote is ignored
        CHECK(o.prints.empty() && c.v.no() == 0 && !c.v.voted(3));
        VoteOut done;
        c.v.check(1050, e, done);
        CHECK(printTo(done, -1) == "GAME_VOTEPASSED");
        Called b = call(e, "callvote map_rotate", 2); // a bot's call is ignored
        CHECK(!b.v.running() && b.out.prints.empty());
        // Two players and bots: both must agree (2 / 2 + 1), the bots change nothing.
        const VoteEnv e2 = env(2, 5);
        Called c2 = call(e2, "callvote bots 0", 0, 1000);
        VoteOut o2;
        c2.v.check(1050, e2, o2);
        CHECK(c2.v.running());
        c2.v.vote(1, line("vote yes"), e2, o2);
        c2.v.check(1100, e2, o2);
        CHECK(printTo(o2, -1) == "GAME_VOTEPASSED");
    }
    // ---- openiw2: the bot votes ----
    {
        const VoteEnv e = env(2, 4); // 16 slots, 2 players, 4 bots
        Called c = call(e, "callvote bots 12");
        CHECK(c.v.command() == "iw2_bots 12" && c.v.config(1) == "\x15" "bots: 12");
        CHECK(call(e, "callvote bots 0").v.command() == "iw2_bots 0");
        CHECK(call(e, "callvote bots 14").v.running());             // 16 - 2 players
        CHECK(!call(e, "callvote bots 15").v.running());            // no room
        CHECK(printTo(call(e, "callvote bots 15").out, 0) == "\x15the server has room for 14 bots at most");
        CHECK(!call(e, "callvote bots 4").v.running());             // no change
        CHECK(!call(e, "callvote bots 31").v.running());            // above the vote's limit
        CHECK(!call(e, "callvote bots -1").v.running() && !call(e, "callvote bots x").v.running() && !call(e, "callvote bots").v.running());
        c = call(e, "callvote botskill 0");
        CHECK(c.v.command() == "iw2_botskill 0" && c.v.config(1) == "\x15" "bot skill: 0 (recruit)");
        CHECK(!call(e, "callvote botskill 3").v.running());         // the skill now
        CHECK(!call(e, "callvote botskill 4").v.running() && !call(e, "callvote botskill").v.running());
    }
    // ---- openiw2: the weapon votes ----
    {
        VoteEnv e = env(2);
        Called c = call(e, "callvote weapon sniper off");
        CHECK(c.v.command() == "iw2_weapons rifle,bolt,smg,mg,shotgun,grenades; fast_restart" && c.v.config(1) == "\x15" "forbid sniper");
        CHECK(call(e, "callvote weapon GRENADES forbid").v.command() == "iw2_weapons rifle,bolt,sniper,smg,mg,shotgun; fast_restart");
        CHECK(!call(e, "callvote weapon sniper on").v.running());   // already allowed
        CHECK(!call(e, "callvote weapon pistol off").v.running() && !call(e, "callvote weapon sniper maybe").v.running());
        e.weaponsNow = {"rifle", "smg", "grenades"};
        c = call(e, "callvote weapon bolt allow");
        CHECK(c.v.command() == "iw2_weapons rifle,bolt,smg,grenades" && c.v.config(1) == "\x15" "allow bolt");
        e.weaponsNow = {"smg", "rifle"};
        Called bad = call(e, "callvote weapon rifle off"); // the list "smg" is refused by the server's check
        CHECK(!bad.v.running() && printTo(bad.out, 0) == "\x15" "bad list");
        // presets
        e.weaponsNow = voteWeaponClasses();
        CHECK(!call(e, "callvote weapons all").v.running());        // no change
        c = call(e, "callvote weapons nosnipers");
        CHECK(c.v.command() == "iw2_weapons rifle,bolt,smg,mg,shotgun,grenades; fast_restart" && c.v.config(1) == "\x15weapons: no snipers");
        CHECK(call(e, "callvote weapons rifles").v.command() == "iw2_weapons rifle,bolt,grenades; fast_restart");
        CHECK(call(e, "callvote weapons NoGrenades").v.command() == "iw2_weapons rifle,bolt,sniper,smg,mg,shotgun; fast_restart");
        CHECK(call(e, "callvote weapons smg").v.command() == "iw2_weapons smg,grenades; fast_restart");
        CHECK(!call(e, "callvote weapons everything").v.running());
        CHECK(voteWeaponPresets().size() == 5);
        e.weaponsNow = {"rifle"};
        CHECK(call(e, "callvote weapons all").v.command() == "iw2_weapons rifle,bolt,sniper,smg,mg,shotgun,grenades");
        // A restart only when a class that is allowed now would be forbidden: allowing more, or the same classes, needs none.
        CHECK(call(e, "callvote weapon sniper on").v.command() == "iw2_weapons rifle,sniper");
        e.weaponsNow = {"rifle", "smg"};
        CHECK(call(e, "callvote weapons rifles").v.command() == "iw2_weapons rifle,bolt,grenades; fast_restart"); // smg goes, others come
        e.weaponsNow = {"mg"};
        CHECK(call(e, "callvote weapon smg on").v.command() == "iw2_weapons smg,mg"); // "mg" is not matched inside "smg"
        e.weaponsNow = {"smg", "grenades"};
        CHECK(call(e, "callvote weapon mg on").v.command() == "iw2_weapons smg,mg,grenades");
        CHECK(call(e, "callvote weapons nogrenades").v.command() == "iw2_weapons rifle,bolt,sniper,smg,mg,shotgun; fast_restart");
        e.weaponsNow = {"smg"};
        CHECK(call(e, "callvote weapons smg").v.command() == "iw2_weapons smg,grenades"); // grenades added only
    }
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "mpvote: ok\n";
    return 0;
}
