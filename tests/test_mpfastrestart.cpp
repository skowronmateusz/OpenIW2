// fast_restart through the dedicated server loop (docs/spec/mp.md "Fast restart"), with a network client over loopback:
// the console command restarts the running level in place. The client stays connected on the same gamestate (no new
// gamestate, the same server id and client number), gets the restart command B and a snapshot with the restart flag
// flipped, and goes on receiving snapshots; the bots stay. map_restart, and a fast_restart after g_gametype changed,
// load the map again (a new gamestate). The client also plays iw2view's client side: a client World and RemoteView fed from the
// snapshots, the client caches (src/game/clientlevel.h) filled every frame and the player's shadow body posed from them; it resets the
// caches when the server command B arrives, as the frame loop does, and must go on posing through the restarts (docs/spec/mp.md
// "Fast restart"). Needs IW2_MAIN (and IW2_NAV_CACHE for the bots' graph).
#include <unistd.h>

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "fs/vfs.h"
#include "game/clientlevel.h"
#include "game/playeranimscript.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/oob.h"
#include "net/udp.h"
#include "netgame/dedicated.h"
#include "netgame/netmove.h"
#include "netgame/remoteview.h"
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

std::string infoKey(int port, const std::string& key) {
    net::UdpSocket sock;
    if (!sock.open(0, 0)) return {};
    net::NetAddress to;
    net::NetAddress::parse("127.0.0.1:" + std::to_string(port), to, 28960);
    auto pkt = net::makeOutOfBand("getinfo xxx");
    sock.sendTo(to, pkt.data(), static_cast<int>(pkt.size()));
    static uint8_t buf[0x20000];
    net::NetAddress from;
    const int n = sock.receive(buf, sizeof buf, from, 2000);
    if (n <= 0) return {};
    auto t = net::outOfBandText(buf, n);
    if (!t) return {};
    const size_t nl = t->find('\n');
    return nl == std::string::npos ? std::string() : net::infoValueForKey(t->substr(nl + 1), key);
}

// iw2view's client side of a network game for this test: the client World of the level (a new one per gamestate), the remote view
// fed from the snapshots, and the caches and shadow body the frame loop keeps.
struct ClientSide {
    const fs::Vfs& vfs;
    net::GameClient& gc;
    game::PlayerAnimScript script;
    std::unique_ptr<game::World> view;
    netgame::RemoteView rv;
    game::ClientLevelCaches caches;
    int gamestate = -1, lastMessage = -1, posed = 0, resets = 0;
    int64_t renderMs = 1000;
    ClientSide(const fs::Vfs& v, net::GameClient& g) : vfs(v), gc(g) {
        const auto bytes = vfs.read("mp/playeranim.script");
        if (bytes) script.parse(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
    }
    void load() {
        const std::string map = net::infoValueForKey(gc.configstrings[0], "mapname");
        caches.reset();
        view = std::make_unique<game::World>(vfs, map, true);
        netgame::setMantleAnims(view->mpMantleAnimsShared());
        view->cvars["mapname"] = map;
        view->mpStartRemote();
        std::vector<std::string> menus;
        for (int i = netgame::kMenuConfigstrings; gc.configstrings.count(i); ++i) menus.push_back(gc.configstrings[i]);
        view->mpSetMenuNames(std::move(menus));
        rv = netgame::RemoteView{};
        gamestate = gc.gamestates;
        lastMessage = -1;
    }
    // The server command B / n: the restart block of the frame loop.
    void restartCommand() {
        caches.reset();
        ++resets;
    }
    void frame() {
        if (gc.state() < net::ClientState::Active || !gc.latest()) return;
        if (!view || gamestate != gc.gamestates) load();
        const net::ClientSnapshot& last = *gc.latest();
        if (last.messageNum != lastMessage) {
            lastMessage = last.messageNum;
            rv.apply(*view, last, gc.configstrings, gc.clientNum, view->timeMs(), nullptr);
            rv.playerEvents(*view, last, gc.configstrings, gc.clientNum);
        }
        view->frame();
        (void)view->takeFxEvents();
        for (const auto& e : view->entities())
            if (e->anim) {
                caches.prevAnim.erase(e->number);
                caches.prevAnim.emplace(e->number, *e->anim);
            }
        game::PlayerShadowInput in;
        in.renderMs = renderMs += 20;
        in.weapon = "thompson", in.weaponClass = "smg", in.mpAnimType = "thompson";
        in.clip = 20;
        in.vx = 150.0f;
        if (caches.shadowBody.get(*view, script).update(in)) ++posed;
        for (auto& [n, a] : caches.prevAnim) {
            game::AnimState copy = a;
            copy.update(0.02f, nullptr, false);
            (void)n;
        }
    }
};

void run(const char* mainDir) {
    fs::Vfs vfs;
    vfs.mountDirectory(mainDir);
    netgame::DedicatedSettings s;
    s.map = "mp_toujane";
    s.gametype = "dm";
    s.port = 0;
    s.maxClients = 4;
    s.bots = 2;
    s.botSkill = 0;
    s.readStdin = false;
    s.seconds = 240; // a backstop
    s.cvars = {{"scr_dm_timelimit", "0"}, {"scr_dm_scorelimit", "0"}};
    std::atomic<int> port{0};
    std::mutex m;
    std::vector<std::string> typed;
    s.onStarted = [&](int p) { port = p; };
    s.frontEnd = [&] {
        std::lock_guard<std::mutex> lock(m);
        return std::exchange(typed, {});
    };
    int rc = -1;
    std::thread t([&] { rc = netgame::runDedicated(vfs, s); });
    for (int i = 0; i < 2400 && port == 0; ++i) usleep(50000);
    CHECK(port != 0);
    if (port != 0) {
        net::GameClient client;
        client.name = "joiner";
        net::NetAddress to;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(port.load()), to, 28960);
        int64_t now = 1000;
        std::vector<std::string> commands; // the server commands of the client, in order
        ClientSide side(vfs, client);
        auto pollFor = [&](int ms) {
            for (int i = 0; i < ms / 20; ++i) {
                client.poll(now += 20, 20);
                if (client.state() >= net::ClientState::Primed) {
                    net::UserCmd c;
                    c.serverTime = client.commandTime(now);
                    client.sendCommand(c, now);
                }
                for (auto& sc : client.takeServerCommands()) {
                    if (sc == "B" || sc == "n") side.restartCommand();
                    commands.push_back(std::move(sc));
                }
                side.frame();
            }
        };
        CHECK(client.connect(to, now));
        for (int i = 0; i < 400 && client.state() < net::ClientState::Active && client.state() != net::ClientState::Disconnected; ++i) pollFor(20);
        CHECK(client.state() == net::ClientState::Active);
        pollFor(1000);
        auto type = [&](const std::string& line) {
            std::lock_guard<std::mutex> lock(m);
            typed.push_back(line);
        };
        auto count = [&](const std::string& cmd) {
            int n = 0;
            for (const auto& c : commands) n += c == cmd;
            return n;
        };
        CHECK(infoKey(port, "clients") == "3" && infoKey(port, "mapname") == "mp_toujane");
        CHECK(client.latest() != nullptr);
        const int gamestates = client.gamestates, serverId = client.serverId, num = client.clientNum;
        const int flags = client.latest() ? client.latest()->snapFlags & 4 : -1;
        commands.clear();

        // fast_restart of the same gametype: in place.
        type("fast_restart");
        for (int i = 0; i < 300 && count("B") == 0; ++i) pollFor(100);
        CHECK(count("B") == 1);
        CHECK(side.resets == 1);
        pollFor(1500);
        CHECK(side.posed > 0 && side.caches.shadowBody.has()); // the shadow body goes on after the restart
        CHECK(side.caches.shadowBody.instance() == side.view->instanceId());
        CHECK(client.state() == net::ClientState::Active);
        CHECK(client.gamestates == gamestates && client.serverId == serverId && client.clientNum == num);
        CHECK(client.latest() && (client.latest()->snapFlags & 4) != flags); // the restart flag flipped
        const int snaps = client.snapshots;
        pollFor(500);
        CHECK(client.snapshots > snaps);
        CHECK(infoKey(port, "clients") == "3");

        // A second one flips it back.
        type("fast_restart");
        for (int i = 0; i < 300 && count("B") < 2; ++i) pollFor(100);
        CHECK(count("B") == 2);
        CHECK(side.resets == 2);
        const int posedBefore = side.posed;
        pollFor(1500);
        CHECK(side.posed > posedBefore && side.caches.shadowBody.instance() == side.view->instanceId());
        CHECK(client.gamestates == gamestates && client.latest() && (client.latest()->snapFlags & 4) == flags);

        // map_restart loads the map again: the client gets the gamestate again and the bots come back.
        type("map_restart");
        for (int i = 0; i < 300 && client.gamestates == gamestates; ++i) pollFor(100);
        CHECK(client.gamestates > gamestates);
        pollFor(2000);
        CHECK(client.state() == net::ClientState::Active && infoKey(port, "clients") == "3");

        // A changed g_gametype spawns the server anew even for fast_restart.
        const int gs2 = client.gamestates;
        type("set g_gametype tdm");
        type("fast_restart");
        for (int i = 0; i < 300 && client.gamestates == gs2; ++i) pollFor(100);
        CHECK(client.gamestates > gs2);
        pollFor(1500);
        CHECK(infoKey(port, "gametype") == "tdm" && client.state() == net::ClientState::Active);
        type("quit");
        for (int i = 0; i < 200 && client.state() != net::ClientState::Disconnected; ++i) pollFor(20);
    }
    t.join();
    CHECK(rc == 0);
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    run(main);
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "mpfastrestart: ok\n";
    return failures ? 1 : 0;
}
