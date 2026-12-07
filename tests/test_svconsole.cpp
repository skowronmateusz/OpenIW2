// Dedicated-server console (docs/spec/dedicated.md): map rotation, console commands, status, rcon, and the server
// hooks for rcon, live getstatus, private slots and the game password over UDP loopback. Headless, no game data.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <thread>
#include <unistd.h>

#include "net/netfields.h"
#include "net/oob.h"
#include "net/server.h"
#include "net/svconsole.h"
#include "util/log.h"
#include "net/udp.h"

using namespace iw2::net;

namespace {

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

struct FakeHost : ConsoleHost {
    bool run = true;
    std::string map = "mp_toujane";
    std::vector<std::string> loads, commands, kicks;
    int restarts = 0, fastRestarts = 0, bots = 0;
    bool quitCalled = false;
    std::vector<ConsoleClient> list;
    std::map<std::string, std::string> files;
    ServerConsole* console = nullptr;

    bool running() const override { return run; }
    std::string mapName() const override { return map; }
    bool loadMap(const std::string& m) override {
        if (m == "missing") return false;
        loads.push_back(m + "/" + console->cvar("g_gametype"));
        map = m;
        return true;
    }
    void restartMap(bool fast) override { (fast ? fastRestarts : restarts)++; }
    std::vector<ConsoleClient> clients() override { return list; }
    void kick(int num, const std::string& reason) override { kicks.push_back(std::to_string(num) + " " + reason); }
    void serverCommand(int num, const std::string& text) override {
        commands.push_back(std::to_string(num) + ":" + text);
    }
    bool readFile(const std::string& name, std::string& out) override {
        auto it = files.find(name);
        if (it == files.end()) return false;
        out = it->second;
        return true;
    }
    void quit() override { quitCalled = true; }
    bool addTestClient() override { return ++bots <= 2; }
    int botCount() override { return std::min(bots, 2); }
    int botCap() override { return 2; }
    std::vector<std::string> voteCalls; // iw2_bots / iw2_botskill / iw2_weapons as they reach the host
    void setBotCount(int n) override { voteCalls.push_back("bots " + std::to_string(n)); }
    void setBotSkill(int n) override { voteCalls.push_back("skill " + std::to_string(n)); }
    std::string setWeaponList(const std::string& list) override {
        voteCalls.push_back("weapons " + list);
        return list == "bolt" ? std::string("no weapon for the americans") : std::string();
    }
    std::vector<std::string> damages;
    bool debugDamage(int victim, int attacker, int amount) override {
        damages.push_back(std::to_string(victim) + " " + std::to_string(attacker) + " " + std::to_string(amount));
        return victim >= 0;
    }
};

void testRotation() {
    const std::string rot = "gametype tdm map mp_carentan map mp_toujane gametype dm  map mp_dawnville";
    std::string cur;
    auto r = rotateMap(cur, rot);
    CHECK(r.map && *r.map == "mp_carentan");
    CHECK(r.gametype && *r.gametype == "tdm");
    CHECK(has(r.log, "map_rotate...") && has(r.log, "Setting g_gametype: tdm.") && has(r.log, "Setting map: mp_carentan."));
    CHECK(cur == "map mp_toujane gametype dm  map mp_dawnville");
    r = rotateMap(cur, rot);
    CHECK(r.map && *r.map == "mp_toujane" && !r.gametype);
    r = rotateMap(cur, rot);
    CHECK(r.map && *r.map == "mp_dawnville" && r.gametype && *r.gametype == "dm");
    CHECK(cur.empty());
    r = rotateMap(cur, rot);  // wraps around
    CHECK(r.map && *r.map == "mp_carentan");

    std::string c2;
    r = rotateMap(c2, "");
    CHECK(!r.map && has(r.log, "No map specified in sv_mapRotation - forcing map_restart."));
    c2.clear();
    r = rotateMap(c2, "gametype");
    CHECK(!r.map && has(r.log, "No gametype specified after 'gametype' keyword"));
    c2.clear();
    r = rotateMap(c2, "map");
    CHECK(!r.map && has(r.log, "No map specified after 'map' keyword"));
    c2.clear();
    r = rotateMap(c2, "bogus map mp_a");
    CHECK(r.map && *r.map == "mp_a" && has(r.log, "Unknown keyword 'bogus' in sv_mapRotation."));
    c2.clear();
    r = rotateMap(c2, "MAP mp_b");  // keywords are case-insensitive
    CHECK(r.map && *r.map == "mp_b");
}

void testConsole() {
    FakeHost host;
    ServerConsole con(host);
    host.console = &con;
    con.cvars["g_gametype"] = "dm";

    con.execute("set sv_hostname My Server; seta scr_dm_scorelimit 50");
    CHECK(con.cvar("sv_hostname") == "My Server");
    CHECK(con.cvar("SCR_DM_SCORELIMIT") == "50");  // names are case-insensitive
    CHECK(has(con.capture("sv_hostname"), "\"sv_hostname\" is:\"My Server^7\""));
    con.execute("sv_hostname other");
    CHECK(con.cvar("sv_hostname") == "other");
    CHECK(con.capture("nosuchcommand").empty()); // unknown commands are silent on the server console

    host.files["server.cfg"] = "// comment\nset g_password pw\nset sv_mapRotation \"map mp_a map mp_b\"\nexec more\n";
    host.files["more.cfg"] = "set rcon_password secret";
    const std::string ex = con.capture("exec server.cfg");
    CHECK(has(ex, "execing server.cfg"));
    CHECK(con.cvar("g_password") == "pw");
    CHECK(con.cvar("sv_mapRotation") == "map mp_a map mp_b");
    CHECK(con.cvar("rcon_password") == "secret");
    CHECK(has(con.capture("exec nothere.cfg"), "couldn't exec nothere.cfg"));
    {
        // A file that execs itself twice stops at the byte bound of one outermost exec (docs/spec/dedicated.md "Nested exec");
        // found by fuzzing (tests/fuzz/fuzz_console.cpp), it ran 2^16 times. A later exec starts a new budget.
        host.files["twice.cfg"] = "set twice_count 1\nexec twice\nexec twice\n" + std::string(4000, ' ');
        const std::string out = con.capture("exec twice");
        size_t runs = 0;
        for (size_t p = out.find("execing twice.cfg"); p != std::string::npos; p = out.find("execing twice.cfg", p + 1)) ++runs;
        CHECK(runs > 16 && runs < 400);
        CHECK(has(out, "couldn't exec twice.cfg"));
        CHECK(has(con.capture("exec more"), "execing more.cfg"));
    }

    con.execute("map mp_dawnville");
    CHECK(host.loads.size() == 1 && host.loads[0] == "mp_dawnville/dm");
    CHECK(has(con.capture("map missing"), "missing"));
    con.execute("map_restart");
    con.execute("fast_restart");
    CHECK(host.restarts == 1 && host.fastRestarts == 1);

    con.execute("map_rotate");
    CHECK(host.loads.back() == "mp_a/dm");
    CHECK(con.cvar("sv_mapRotationCurrent") == "map mp_b");
    con.execute("map_rotate");
    con.execute("map_rotate");
    CHECK(host.loads.back() == "mp_a/dm");
    con.cvars["sv_mapRotation"] = "gametype tdm map missing";
    con.cvars["sv_mapRotationCurrent"] = "";
    con.execute("map_rotate");  // a map that cannot be loaded restarts the current one
    CHECK(host.restarts == 2 && con.cvar("g_gametype") == "tdm");
    // No rotation (the default): the forced restart is the fast_restart handler (docs/spec/dedicated.md section 2).
    con.cvars["sv_mapRotation"] = "";
    con.cvars["sv_mapRotationCurrent"] = "";
    CHECK(has(con.capture("map_rotate"), "forcing map_restart."));
    CHECK(host.restarts == 2 && host.fastRestarts == 2);

    ConsoleClient a;
    a.num = 0;
    a.name = "^1Red^7Guy";
    a.score = 12;
    a.ping = 48;
    a.lastMsgMs = 50;
    a.address = "127.0.0.1:28961";
    a.qport = 1234;
    a.rate = 25000;
    ConsoleClient b;
    b.num = 3;
    b.name = "bot0";
    b.address = "bot";
    b.bot = true;
    ConsoleClient c;
    c.num = 4;
    c.name = "joining";
    c.state = ConsoleClient::State::Connecting;
    host.list = {a, b, c};
    const std::string st = con.capture("status");
    CHECK(has(st, "map: mp_a\n"));
    CHECK(has(st, "num score ping guid   name            lastmsg address               qport rate\n"));
    CHECK(has(st, "  0    12   48      0 ^1Red^7Guy^7               50 127.0.0.1:28961        1234 25000\n"));
    CHECK(has(st, "  4     0 CNCT      0 joining^7"));

    con.execute("say \"hello all\"");
    CHECK(!host.commands.empty() && host.commands.back() == "-1:h \"console: hello all\"");
    con.execute("say hi there");
    CHECK(host.commands.back() == "-1:h \"console: hi there\"");
    con.execute("tell 0 psst");
    CHECK(host.commands.back() == "0:h \"console: psst\"");
    const size_t n = host.commands.size();
    con.execute("tell 4 not active");  // only active clients
    con.execute("tell 9 nobody");
    con.execute("say");
    CHECK(host.commands.size() == n);

    con.execute("kick redguy");  // colour codes and case are ignored
    CHECK(host.kicks.size() == 1 && host.kicks[0] == "0 EXE_PLAYERKICKED");
    con.execute("clientkick 3");
    CHECK(host.kicks.back() == "3 EXE_PLAYERKICKED");
    CHECK(has(con.capture("clientkick 7"), "not active"));
    con.execute("kick all");
    CHECK(host.kicks.size() == 5);
    CHECK(has(con.capture("clientkick 7"), "Client 7 is not active"));
    CHECK(has(con.capture("clientkick abc"), "Bad slot number: abc"));
    CHECK(has(con.capture("banUser nobody"), "Player nobody is not on the server"));
    CHECK(has(con.capture("banClient 7"), "is not active"));
    CHECK(has(con.capture("kick"), "Usage: kick <player name>"));
    CHECK(has(con.capture("onlykick"), "Usage: onlykick <player name>"));
    CHECK(con.capture("bind x y").empty());
    CHECK(con.capture("unbindall").empty());
    CHECK(has(con.capture("map missing"), "Can't find map maps/mp/missing.d3dbsp"));
    CHECK(has(con.capture("dumpuser"), "Usage: info <userid>"));

    {
        // The bot cap (31 on a real server; 2 in this host) stops the command with a message.
        const std::string o = con.capture("addtestclient 5");
        CHECK(host.bots == 2);
        CHECK(has(o, "the most it takes (2)"));
        CHECK(has(con.capture("addtestclient"), "the most it takes (2)"));
        CHECK(host.bots == 2);
    }

    host.run = false;
    CHECK(con.capture("status") == "Server is not running.\n");
    CHECK(con.capture("map_restart") == "Server is not running.\n");
    con.cvars["sv_mapRotation"] = "gametype sd map mp_harbor";
    con.cvars["sv_mapRotationCurrent"] = "";
    con.execute("map_rotate");  // no running check: +exec server.cfg +map_rotate starts the first map
    CHECK(host.loads.back() == "mp_harbor/sd");
    host.loads.clear();
    con.cvars["sv_mapRotation"] = "gametype sd";
    con.cvars["sv_mapRotationCurrent"] = "";
    CHECK(has(con.capture("map_rotate"), "Server is not running."));  // the forced map_restart needs a running server
    CHECK(host.loads.empty() && host.restarts == 2);
    con.execute("quit");
    CHECK(host.quitCalled);
}

void testRcon() {
    FakeHost host;
    ServerConsole con(host);
    host.console = &con;
    auto r = con.rcon("rcon x status", "1.2.3.4:5", 1000);
    CHECK(r && r->size() == 1 && (*r)[0] == "print\nThe server must set 'rcon_password' for clients to use 'rcon'.\n");
    CHECK(!con.rcon("rcon x status", "1.2.3.4:5", 1499));  // within 500 ms: dropped
    con.cvars["rcon_password"] = "Secret";
    r = con.rcon("rcon secret status", "1.2.3.4:5", 1501);  // case-sensitive
    CHECK(r && (*r)[0] == "print\nInvalid password.\n");
    r = con.rcon("rcon", "1.2.3.4:5", 2100);
    CHECK(r && has((*r)[0], "rcon login <password>"));
    r = con.rcon("rcon Secret set sv_hostname \"two words\"", "1.2.3.4:5", 2700);
    CHECK(r && (*r)[0] == "print\n");
    CHECK(con.cvar("sv_hostname") == "two words");
    host.list = {ConsoleClient{}};
    r = con.rcon("rcon Secret status", "1.2.3.4:5", 3300);
    CHECK(r && has((*r)[0], "print\nmap: mp_toujane\n"));
}

// ---- Server hooks over UDP ----

struct NullGame : ServerGame {
    int connects = 0;
    std::map<int, std::string> configstrings() override { return {{0, "\\mapname\\x"}}; }
    bool clientConnect(int, const std::string&) override {
        ++connects;
        return true;
    }
    void clientBegin(int) override {}
    void clientCommand(int, const std::string&) override {}
    void clientThink(int, const UserCmd&) override {}
    void clientDisconnect(int) override {}
    void runFrame(int) override {}
    int serverTime() const override { return 0; }
    SnapshotView snapshot(int) override {
        SnapshotView v;
        v.ps.assign(kPlayerStateSize, 0);
        return v;
    }
};

std::string request(UdpSocket& sock, Server& server, const NetAddress& to, const std::string& text) {
    auto pkt = makeOutOfBand(text);
    sock.sendTo(to, pkt.data(), static_cast<int>(pkt.size()));
    const auto now = [] {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    };
    for (int i = 0; i < 40; ++i) {
        server.poll(now(), 5);
        uint8_t buf[4096];
        NetAddress from;
        const int n = sock.receive(buf, sizeof buf, from, 5);
        if (n > 0) {
            auto t = outOfBandText(buf, n);
            if (!t) continue;  // a sequenced message to an already connected slot
            return *t;
        }
    }
    return {};
}

std::string connect(UdpSocket& sock, Server& server, const NetAddress& to, const std::string& extra, int qport) {
    const std::string ch = request(sock, server, to, "getchallenge 0");
    const auto tok = tokenize(ch);
    if (tok.size() < 2) return "no challenge";
    return request(sock, server, to,
                   "connect \"\\protocol\\118\\challenge\\" + tok[1] + "\\qport\\" + std::to_string(qport) +
                       "\\name\\p\\" + kVersionKey + "\\" + server.version + extra + "\""); // same release: past the version gate
}

void testServerHooks() {
    NullGame game;
    Server server(game, 3);
    server.maxClients = 2;
    server.privateClients = 1;
    server.privatePassword = "vip";
    FakeHost host;
    ServerConsole con(host);
    host.console = &con;
    con.cvars["rcon_password"] = "pw";
    std::string gPassword;
    server.oobHook = [&](const NetAddress& from, const std::string& line, int64_t now) {
        if (tokenize(line).at(0) != "rcon") return false;
        if (auto r = con.rcon(line, from.toString(), now))
            for (const auto& t : *r) server.sendOutOfBand(from, t);
        return true;
    };
    server.statusHook = [&](ServerInfo& info) {
        info.clients = 3;
        info.players = {{7, 40, "alice"}, {2, 0, "bot0"}};
    };
    server.connectFilter = [&](const std::string& userinfo) {
        return !gPassword.empty() && infoValueForKey(userinfo, "password") != gPassword ? "GAME_INVALIDPASSWORD"
                                                                                         : "";
    };
    CHECK(server.open(0));
    NetAddress to;
    NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), to, 28960);
    UdpSocket sock;
    CHECK(sock.open(0, 0));

    CHECK(request(sock, server, to, "rcon bad status") == "print\nInvalid password.\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(520));
    CHECK(has(request(sock, server, to, "rcon pw say hi"), "print\n"));
    CHECK(!host.commands.empty() && host.commands.back() == "-1:h \"console: hi\"");

    const std::string st = request(sock, server, to, "getstatus");
    CHECK(has(st, "statusResponse\n") && has(st, "7 40 \"alice\"\n") && has(st, "2 0 \"bot0\"\n"));
    CHECK(has(request(sock, server, to, "getinfo abc"), "\\clients\\3"));

    gPassword = "letmein";
    CHECK(connect(sock, server, to, "", 11) == "error\nGAME_INVALIDPASSWORD");
    CHECK(game.connects == 0);
    gPassword.clear();
    // Slot 0 is private: without the private password only slot 1 is free.
    CHECK(connect(sock, server, to, "", 12) == "connectResponse");
    CHECK(connect(sock, server, to, "", 13) == "error\nEXE_SERVERISFULL");
    CHECK(connect(sock, server, to, "\\password\\vip", 14) == "connectResponse");
    CHECK(game.connects == 2);
    CHECK(server.client(0).state == ServerClientState::Connected && server.client(1).state == ServerClientState::Connected);

    // sv_maxclients at a map load with slots 0 and 1 in use (docs/spec/mp.md "sv_maxclients"): 1 is raised to 2, both
    // clients keep their slots; a larger count keeps them too.
    CHECK(server.changeMaxClients(1) == 2 && server.maxClients == 2);
    CHECK(server.client(0).state == ServerClientState::Connected && server.client(1).state == ServerClientState::Connected);
    CHECK(server.changeMaxClients(64) == 64 && server.client(1).state == ServerClientState::Connected &&
          server.client(63).state == ServerClientState::Free);
    CHECK(server.changeMaxClients(2) == 2);

    server.newMap(5);
    CHECK(server.serverId == 5 && server.client(0).gamestateMessageNum == -1);
}

// sv_maxclients (docs/spec/dedicated.md section 1 "Dvar ranges and latched dvars", docs/spec/mp.md "sv_maxclients"):
// 1..64; before the first map a set takes effect at once, while a map runs it waits for the next map load.
// The commands of passed votes as the console runs them (docs/spec/mp-vote.md "What the commands do", "More vote types").
void testVoteCommands() {
    FakeHost host;
    ServerConsole con(host);
    host.console = &con;
    con.cvars["g_gametype"] = "dm";
    con.cvars["sv_maxclients"] = "8";
    ConsoleClient c;
    c.num = 2;
    c.name = "bob";
    host.list.push_back(c);
    con.execute("fast_restart");
    CHECK(host.fastRestarts == 1 && host.restarts == 0);
    con.execute("g_gametype tdm; map_restart"); // the gametype vote: the dvar, then a map restart that starts it
    CHECK(con.cvar("g_gametype") == "tdm" && host.restarts == 1);
    con.execute("g_gametype sd; map mp_carentan"); // the gametype and map vote
    CHECK(host.loads.size() == 1 && host.loads[0] == "mp_carentan/sd");
    con.execute("map mp_dawnville");
    CHECK(host.loads.size() == 2 && host.loads[1] == "mp_dawnville/sd");
    con.execute("clientkick \"2\""); // the kick vote quotes the number
    con.execute("tempBanClient \"2\"");
    CHECK(host.kicks.size() == 2 && host.kicks[0] == "2 EXE_PLAYERKICKED" && host.kicks[1] == "2 EXE_PLAYERKICKED");
    // openiw2 commands
    con.execute("iw2_bots 2");
    con.execute("iw2_botskill 1");
    con.execute("iw2_weapons rifle,smg,grenades");
    CHECK((host.voteCalls == std::vector<std::string>{"bots 2", "skill 1", "weapons rifle,smg,grenades"}));
    CHECK(has(con.capture("iw2_weapons bolt"), "iw2_weapons: no weapon for the americans"));
    host.voteCalls.clear();
    CHECK(has(con.capture("iw2_bots 3"), "Usage: iw2_bots <0..2>")); // above the host's bot limit
    CHECK(has(con.capture("iw2_bots x"), "Usage:") && has(con.capture("iw2_botskill 4"), "Usage: iw2_botskill <0..3>") && has(con.capture("iw2_weapons"), "Usage:"));
    CHECK(host.voteCalls.empty());
    host.run = false;
    CHECK(has(con.capture("iw2_bots 1"), "Server is not running."));
}

void testMaxClients() {
    FakeHost host;
    host.run = false;
    ServerConsole con(host);
    host.console = &con;
    con.cvars["sv_maxclients"] = "8";
    CHECK(con.capture("set sv_maxclients 32").empty() && con.cvar("sv_maxclients") == "32");
    CHECK(con.capture("set sv_maxclients 65") ==
          "'65' is not a valid value for dvar 'sv_maxclients'\n  Domain is any integer from 1 to 64\n");
    CHECK(has(con.capture("sv_maxclients 0"), "is not a valid value") && con.cvar("sv_maxclients") == "32");
    CHECK(has(con.capture("set sv_maxclients many"), "is not a valid value") && con.cvar("sv_maxclients") == "32");
    host.run = true;
    CHECK(con.capture("set sv_maxclients 64") == "sv_maxclients will be changed upon restarting.\n");
    CHECK(con.cvar("sv_maxclients") == "32" && con.latchedValue("sv_maxclients") == "64");
    CHECK(has(con.capture("serverinfo"), "sv_maxclients       32"));
    CHECK(has(con.capture("SV_MAXCLIENTS 64"), "will be changed")); // the bare form, case ignored
    CHECK(con.capture("set sv_maxclients 32").empty() && con.latchedValue("sv_maxclients") == "32"); // the same value: no text
    con.execute("set sv_maxclients 48");
    CHECK(con.applyLatched("sv_maxclients") && con.cvar("sv_maxclients") == "48" && con.latchedValue("sv_maxclients").empty());
    CHECK(!con.applyLatched("sv_maxclients") && con.cvar("sv_maxclients") == "48");
    // rcon goes through the same set.
    con.cvars["rcon_password"] = "pw";
    const auto r = con.rcon("rcon pw set sv_maxclients 100", "127.0.0.1:5000", 100000);
    CHECK(r && !r->empty() && has(r->front(), "is not a valid value") && con.cvar("sv_maxclients") == "48");
    // Other cvars are not checked.
    CHECK(con.capture("set g_password 999").empty() && con.cvar("g_password") == "999");
}

} // namespace

// debugdamage (docs/debug-flags.md, IW2_DEBUG_DAMAGE): only with the env variable; victim and attacker by number or name.
void testDebugDamage() {
    FakeHost host;
    ServerConsole con(host);
    host.console = &con;
    ConsoleClient a, b;
    a.num = 0, a.name = "alpha^7", b.num = 3, b.name = "bravo";
    host.list = {a, b};
    unsetenv("IW2_DEBUG_DAMAGE");
    con.execute("debugdamage 0 3 50");
    CHECK(host.damages.empty());
    setenv("IW2_DEBUG_DAMAGE", "1", 1);
    CHECK(has(con.capture("debugdamage alpha bravo 300"), "debugdamage alpha bravo 300"));
    con.execute("debugdamage 3 -1 20");
    CHECK(has(con.capture("debugdamage -5 0 1"), "no such client"));
    CHECK(host.damages.size() == 3 && host.damages[0] == "0 3 300" && host.damages[1] == "3 -1 20");
    unsetenv("IW2_DEBUG_DAMAGE");
}

// dumptrace (docs/logging.md "Trace recorder"): the recorder's last minute to a file of the log folder, named in the reply.
void testDumpTrace() {
    FakeHost host;
    ServerConsole con(host);
    host.console = &con;
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("iw2_svconsole_trace_" + std::to_string(getpid()));
    std::filesystem::remove_all(dir);
    setenv("IW2_LOG_DIR", dir.c_str(), 1);
    CHECK(has(con.capture("dumptrace"), "dumptrace: the trace recorder is empty"));
    iw2::log::trace("net", "NETTRACE frame t=50 late=0 run_us=1");
    const std::string reply = con.capture("dumptrace");
    CHECK(has(reply, "trace written to ") && has(reply, "-trace-") && !has(reply, dir.string()));
    int files = 0;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) files += e.path().filename().string().find("-trace-") != std::string::npos;
    CHECK(files == 1);
    std::filesystem::remove_all(dir);
    unsetenv("IW2_LOG_DIR");
}

// What fd 1 receives while f runs (the event lines go to standard output without a log file).
template <class F> std::string stdoutOf(F f) {
    std::fflush(stdout);
    std::string path = (std::filesystem::temp_directory_path() / "iw2_svconsole_evXXXXXX").string();
    const int fd = mkstemp(path.data());
    const int saved = dup(1);
    dup2(fd, 1);
    f();
    std::fflush(stdout);
    dup2(saved, 1);
    close(saved);
    std::string out;
    char buf[4096];
    lseek(fd, 0, SEEK_SET);
    for (ssize_t n; (n = read(fd, buf, sizeof buf)) > 0;) out.append(buf, size_t(n));
    close(fd);
    unlink(path.c_str());
    return out;
}

// Typed console and rcon commands as event lines (docs/logging.md "Event lines", category cmd), passwords masked.
void testCommandLog() {
    CHECK(consoleLineForLog("  map mp_carentan  ") == "map mp_carentan");
    CHECK(consoleLineForLog("set rcon_password Secret") == "set rcon_password ***");
    CHECK(consoleLineForLog("seta g_password \"two words\"") == "seta g_password ***");
    CHECK(consoleLineForLog("sv_privatePassword abc") == "sv_privatePassword ***");
    CHECK(consoleLineForLog("set sv_hostname x; set RCON_PASSWORD y; map_restart") == "set sv_hostname x; set RCON_PASSWORD ***; map_restart");
    CHECK(consoleLineForLog("rcon_password") == "rcon_password"); // reading the value prints it anyway
    // A terminal's up arrow before the command: shown, so a line the console took for an unknown command can be seen.
    CHECK(consoleLineForLog("\x1b[Amap mp_carentan") == "\\x1b[Amap mp_carentan");
    CHECK(consoleLineForLog("   ").empty());

    FakeHost host;
    ServerConsole con(host);
    host.console = &con;
    con.print = [](const std::string&) {};
    const bool was = iw2::log::eventsEnabled();
    iw2::log::setEventsEnabled(true);
    const std::string typed = stdoutOf([&] {
        con.executeTyped("console", "map mp_carentan");
        con.executeTyped("window", "set rcon_password Secret");
        con.executeTyped("console", "");
    });
    CHECK(has(typed, "[ev] cmd console: map mp_carentan\n"));
    CHECK(has(typed, "[ev] cmd window: set rcon_password ***\n"));
    CHECK(!has(typed, "Secret"));
    CHECK(host.loads.size() == 1 && host.loads[0] == "mp_carentan/" + con.cvar("g_gametype"));
    CHECK(con.cvar("rcon_password") == "Secret");
    const std::string remote = stdoutOf([&] {
        (void)con.rcon("rcon Secret kick all", "192.168.1.5:28960", 10000);
        (void)con.rcon("rcon Wrong map mp_toujane", "192.168.1.5:28960", 11000);
    });
    CHECK(has(remote, "[ev] cmd rcon 192.168.1.5:28960: kick all\n"));
    CHECK(!has(remote, "[ev] cmd rcon 192.168.1.5:28960: map")); // a refused request runs nothing
    iw2::log::setEventsEnabled(was);
}

int main() {
    testCommandLog();
    testDumpTrace();
    testRotation();
    testDebugDamage();
    testConsole();
    testRcon();
    testServerHooks();
    testMaxClients();
    testVoteCommands();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "svconsole: ok\n";
    return 0;
}
