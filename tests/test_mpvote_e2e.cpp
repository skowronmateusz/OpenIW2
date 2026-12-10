// Voting end to end (docs/spec/mp-vote.md): a dedicated server on mp_toujane (dm) with two bots and three network clients.
// The clients call votes and vote with the client commands; every client must see the vote in configstrings 15..18 (the
// HUD's data), its own voted bit in the player state and the server's prints; a passed vote's command must run on the
// server about 3 s later. Covered: a refused call, the openiw2 bot vote (the server gets the bots), an openiw2 weapon
// vote (the round restarts in place and the gametype tells the clients the weapon is off), a kick vote (the player is dropped with the kick reason) and
// a map vote (both remaining clients get the new map and the voted bot number is kept on it).
// Needs IW2_MAIN (and IW2_NAV_CACHE for the bots' graph).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "fs/vfs.h"
#include "game/mpvote.h"
#include "net/gameclient.h"
#include "net/oob.h"
#include "net/server.h"
#include "netgame/dedicated.h"
#include "netgame/netmove.h"

using namespace iw2;

namespace {

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

struct Console {
    std::mutex m;
    std::deque<std::string> lines;
    void push(const std::string& s) {
        std::lock_guard<std::mutex> l(m);
        lines.push_back(s);
    }
    std::vector<std::string> take() {
        std::lock_guard<std::mutex> l(m);
        std::vector<std::string> out(lines.begin(), lines.end());
        lines.clear();
        return out;
    }
};

struct Player {
    net::GameClient client;
    bool alive = false;
    int gamestates = 0;
    int weaponMenus = 0;                        // the weapon menus answered so far
    std::vector<std::string> prints;            // the texts of the server's print commands (e)
    std::map<std::string, std::string> cvars;   // setClientCvar values (v)
    int64_t lastCommandMs = 0;                  // when the last client command was sent
    std::string map() const {
        auto it = client.configstrings.find(0);
        return it == client.configstrings.end() ? std::string() : net::infoValueForKey(it->second, "mapname");
    }
    std::string cs(int i) const {
        auto it = client.configstrings.find(i);
        return it == client.configstrings.end() ? std::string() : it->second;
    }
    bool printed(const std::string& text) const { return std::find(prints.begin(), prints.end(), text) != prints.end(); }
    bool voted() const {
        const net::ClientSnapshot* snap = client.latest();
        int32_t ef = 0;
        if (snap && snap->ps.size() >= 164) std::memcpy(&ef, snap->ps.data() + 160, 4);
        return (ef & game::kVotedFlag) != 0;
    }
    // The clients the newest snapshot knows (players and bots).
    int clientsSeen() const {
        const net::ClientSnapshot* snap = client.latest();
        return snap ? int(snap->clients.size()) : 0;
    }
    // Answers the gametype's menus as a player would (team, then weapon), sends a command, keeps prints and cvars.
    void step(int64_t now) {
        client.poll(now, 0);
        for (const std::string& sc : client.takeServerCommands()) {
            const auto tok = net::tokenize(sc);
            if (tok.size() >= 2 && tok[0] == "t") {
                const auto c = client.configstrings.find(netgame::kMenuConfigstrings + std::atoi(tok[1].c_str()));
                const std::string name = c == client.configstrings.end() ? "" : c->second;
                const std::string resp = name.rfind("team_", 0) == 0 ? "autoassign"
                                         : name == "weapon_german" ? "mp40_mp"
                                         : name.rfind("weapon_", 0) == 0 ? "thompson_mp" : "close";
                if (name.rfind("weapon_", 0) == 0) ++weaponMenus;
                client.addReliableCommand("mr " + std::to_string(client.serverId) + " " + tok[1] + " " + resp);
            } else if (tok.size() >= 2 && tok[0] == "e") {
                prints.push_back(tok[1]);
            } else if (tok.size() >= 3 && tok[0] == "v") {
                cvars[tok[1]] = tok[2];
            }
        }
        if (client.gamestates != gamestates) {
            gamestates = client.gamestates;
            alive = false;
        }
        if (client.state() < net::ClientState::Primed) return;
        client.sendCommand(netgame::makeUserCmd(client.commandTime(now), 0u, 0, 0, 0, 0, 0), now);
        const net::ClientSnapshot* snap = client.latest();
        if (!snap) return;
        const netgame::PsFields f = netgame::readPs(snap->ps);
        alive = f.pmType == 0 && (f.origin[0] != 0.0f || f.origin[1] != 0.0f || f.origin[2] != 0.0f);
    }
};

} // namespace

int main() {
    const char* mainDir = std::getenv("IW2_MAIN");
    if (!mainDir) {
        std::cout << "IW2_MAIN not set, skipped\n";
        return 0;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(mainDir);
    if (!vfs.exists("maps/mp/mp_toujane.d3dbsp") || !vfs.exists("maps/mp/mp_carentan.d3dbsp")) {
        std::cout << "mp_toujane or mp_carentan missing, skipped\n";
        return 0;
    }

    Console console;
    std::atomic<int> port{0};
    netgame::DedicatedSettings s;
    s.map = "mp_toujane";
    s.gametype = "dm";
    s.port = 0;
    s.maxClients = 12;
    s.bots = 2;
    s.botSkill = 0;
    s.seconds = 280; // a deadline only: the test quits it
    s.readStdin = false;
    s.cvars = {{"scr_dm_timelimit", "0"}, {"scr_dm_scorelimit", "0"}};
    s.frontEnd = [&] { return console.take(); };
    s.onStarted = [&](int p) { port = p; };
    int rc = -1;
    std::thread server([&] { rc = netgame::runDedicated(vfs, s); });
    for (int64_t end = nowMs() + 120000; nowMs() < end && port == 0;) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(port != 0);
    if (port == 0) {
        console.push("quit");
        server.join();
        return 1;
    }

    net::NetAddress addr;
    net::NetAddress::parse("127.0.0.1:" + std::to_string(port.load()), addr, 28960);
    std::vector<std::unique_ptr<Player>> players;
    for (const char* name : {"alpha", "beta", "gamma"}) {
        players.push_back(std::make_unique<Player>());
        players.back()->client.name = name;
        players.back()->client.connect(addr, nowMs());
    }
    Player &alpha = *players[0], &beta = *players[1], &gamma = *players[2];
    // Runs the clients at about 60 frames a second until `done` holds or `ms` have passed.
    auto run = [&](int ms, const std::function<bool()>& done) {
        for (int64_t end = nowMs() + ms; nowMs() < end;) {
            for (auto& p : players) p->step(nowMs());
            if (done && done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        return false;
    };
    auto allOn = [&](std::vector<Player*> who, const std::string& map) {
        return [who, map] {
            for (const Player* p : who)
                if (p->client.state() != net::ClientState::Active || p->map() != map || !p->alive) return false;
            return true;
        };
    };
    // Sends a client command. The server drops a client's command that comes within 800 ms of its last one (flood
    // protection, docs/spec/net.md section 4a), so the client waits like a player's hands would.
    auto command = [&](Player& p, const std::string& text) {
        run(2000, [&] { return nowMs() - p.lastCommandMs > 1000; });
        p.client.addReliableCommand(text);
        p.lastCommandMs = nowMs();
    };
    auto clearPrints = [&] {
        for (auto& p : players) p->prints.clear();
    };
    CHECK(run(40000, allOn({&alpha, &beta, &gamma}, "mp_toujane")));
    CHECK(run(5000, [&] { return alpha.clientsSeen() == 5; })); // three players and the two bots
    // The server's vote setting reaches the clients as the dvar the in-game menu tests (ui_allowvote, made a server-info
    // dvar by the gametype scripts): a dvar name among the gamestate's synced dvars, its value 96 configstrings later.
    {
        std::string allow;
        for (int i = 142; i < 142 + 96; ++i)
            if (alpha.cs(i) == "ui_allowvote") allow = alpha.cs(i + 96);
        CHECK(allow == "1");
    }
    CHECK(alpha.cs(netgame::kVoteConfigstrings).empty()); // no vote yet

    // ---- a refused call: only the caller is told, no vote starts ----
    command(alpha, "callvote map mp_nowhere");
    CHECK(run(5000, [&] { return alpha.printed("\x15the server doesn't have that map"); }));
    CHECK(alpha.cs(15).empty() && beta.prints.empty());
    command(beta, "vote yes");
    CHECK(run(5000, [&] { return beta.printed("GAME_NOVOTEINPROGRESS"); }));

    // ---- the bot vote (openiw2): call, the HUD's configstrings on every client, the votes, the bots arrive ----
    clearPrints();
    command(alpha, "callvote bots 4");
    CHECK(run(5000, [&] {
        for (const auto& p : players)
            if (p->cs(15).empty() || p->cs(16) != "\x15" "bots: 4" || p->cs(17) != "1" || p->cs(18) != "0" || !p->printed("GAME_CALLEDAVOTE\x15" "alpha")) return false;
        return alpha.voted();
    }));
    {
        // The vote time is 30 s past the server time of the call.
        const net::ClientSnapshot* snap = alpha.client.latest();
        const int left = std::atoi(alpha.cs(15).c_str()) - (snap ? snap->serverTime : 0);
        CHECK(left > 25000 && left <= 30000);
        CHECK(!beta.voted() && !gamma.voted());
    }
    command(gamma, "vote no");
    CHECK(run(5000, [&] { return alpha.cs(18) == "1" && beta.cs(18) == "1" && gamma.printed("GAME_VOTECAST") && gamma.voted(); }));
    CHECK(!alpha.cs(15).empty()); // one yes, one no of three: still open
    command(gamma, "vote yes");
    CHECK(run(5000, [&] { return gamma.printed("GAME_VOTEALREADYCAST"); }));
    command(beta, "vote yes");
    CHECK(run(5000, [&] {
        for (const auto& p : players)
            if (!p->cs(15).empty() || p->cs(17) != "2" || !p->printed("GAME_VOTEPASSED")) return false;
        return true;
    }));
    CHECK(alpha.clientsSeen() == 5); // the command waits 3 s
    CHECK(run(10000, [&] { return alpha.clientsSeen() == 7 && beta.clientsSeen() == 7; }));

    // ---- a weapon vote (openiw2): forbid sniper rifles; the gametype tells the clients within its 5 s check ----
    clearPrints();
    const int menusBefore[3] = {alpha.weaponMenus, beta.weaponMenus, gamma.weaponMenus};
    command(beta, "callvote weapon sniper off");
    CHECK(run(5000, [&] { return gamma.cs(16) == "\x15" "forbid sniper" && !gamma.cs(15).empty() && beta.voted() && !alpha.voted(); }));
    command(alpha, "vote yes");
    CHECK(run(5000, [&] { return gamma.printed("GAME_VOTEPASSED") && gamma.cs(15).empty(); }));
    CHECK(run(15000, [&] {
        for (const auto& p : players) {
            const auto it = p->cvars.find("ui_allow_springfield");
            if (it == p->cvars.end() || it->second != "0") return false;
        }
        return true;
    }));
    CHECK(alpha.cvars["ui_allow_kar98ksniper"] == "0" && alpha.cvars["ui_allow_thompson"] != "0");
    // Forbidding a class restarted the round in place (docs/spec/mp-vote.md): the players and the bots stay and, led through
    // the team and weapon menus again, are back in the game with a weapon the new list allows.
    // The restart keeps the clients connected (no new gamestate), so "in game" alone can still be the state from before it,
    // and a player who has not chosen a team yet is a spectator, who cannot call a vote (GAME_NOSPECTATORCALLVOTE). The
    // restart runs 3 s after the vote passes: wait until every player was led through the weapon menu again, then for the spawn.
    CHECK(run(30000, [&] {
        return alpha.weaponMenus > menusBefore[0] && beta.weaponMenus > menusBefore[1] && gamma.weaponMenus > menusBefore[2];
    }));
    CHECK(run(30000, allOn({&alpha, &beta, &gamma}, "mp_toujane")));
    CHECK(run(10000, [&] { return alpha.clientsSeen() == 7; }));
    CHECK(alpha.client.state() == net::ClientState::Active && gamma.client.dropReason.empty());

    // ---- a kick vote: beta is dropped with the kick reason, the others stay ----
    clearPrints();
    command(gamma, "callvote kick BETA");
    CHECK(run(5000, [&] { return alpha.cs(16).rfind("GAME_VOTE_KICK\x15(", 0) == 0 && alpha.cs(16).find(")beta") != std::string::npos; }));
    command(beta, "vote no");
    command(alpha, "vote yes");
    CHECK(run(5000, [&] { return alpha.printed("GAME_VOTEPASSED"); }));
    CHECK(beta.client.state() == net::ClientState::Active);
    CHECK(run(10000, [&] { return beta.client.state() == net::ClientState::Disconnected; }));
    CHECK(beta.client.dropFromServer && beta.client.dropReason == "EXE_PLAYERKICKED");
    CHECK(alpha.client.state() == net::ClientState::Active && gamma.client.state() == net::ClientState::Active);
    players.erase(players.begin() + 1); // beta is gone
    CHECK(run(5000, [&] { return players[0]->clientsSeen() == 6; }));

    // ---- a map vote: two voting clients, both must say yes; the new map comes with the voted bots ----
    Player &a = *players[0], &g = *players[1];
    clearPrints();
    const int gamestatesBefore = a.client.gamestates;
    command(a, "callvote map mp_carentan");
    CHECK(run(5000, [&] { return g.cs(16) == "GAME_VOTE_MAP\x15mp_carentan" && !g.cs(15).empty(); }));
    run(1000, {});
    CHECK(!a.cs(15).empty() && !a.printed("GAME_VOTEPASSED")); // the caller alone does not pass it
    command(g, "vote yes");
    CHECK(run(5000, [&] { return a.printed("GAME_VOTEPASSED") && g.printed("GAME_VOTEPASSED"); }));
    CHECK(a.map() == "mp_toujane");
    CHECK(run(90000, allOn({&a, &g}, "mp_carentan")));
    for (const Player* p : {&a, &g}) {
        CHECK(p->client.state() == net::ClientState::Active && p->client.dropReason.empty());
        CHECK(p->client.gamestates > gamestatesBefore);
        CHECK(p->cs(15).empty()); // no vote on the new map
    }
    CHECK(run(10000, [&] { return a.clientsSeen() == 6; })); // two players and the four voted bots
    // A new vote on the new map works as before.
    clearPrints();
    command(g, "callvote map_restart");
    CHECK(run(5000, [&] { return a.cs(16) == "GAME_VOTE_MAPRESTART" && !a.cs(15).empty() && g.voted() && !a.voted(); }));
    command(a, "vote no");
    CHECK(run(5000, [&] { return a.printed("GAME_VOTEFAILED") && g.printed("GAME_VOTEFAILED") && a.cs(15).empty(); }));

    console.push("quit");
    run(2000, [&] {
        for (const auto& p : players)
            if (p->client.state() != net::ClientState::Disconnected) return false;
        return true;
    });
    server.join();
    CHECK(rc == 0);
    std::cout << (failures ? "FAILED" : "OK") << " (" << failures << " failures)\n";
    return failures ? 1 : 0;
}
