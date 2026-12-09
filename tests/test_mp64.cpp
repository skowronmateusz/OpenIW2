// 64 clients (docs/spec/mp.md "sv_maxclients"). Needs IW2_MAIN (and IW2_NAV_CACHE for the bots' graph).
//
// `latch`: the dedicated server loop (src/netgame/dedicated.cpp) on mp_toujane with bots: a `set sv_maxclients` while a
// map runs waits, a fast_restart keeps the slots, the next map load applies it, a smaller count never takes the slot
// of a connected client, and the bots get what is left.
//
// `soak`: a dedicated World with sv_maxclients 64, 31 bots, 32 idle clients and one network client over loopback, in simulated time.
// The client gets the last client number (63), its snapshots carry the client states of all 64, the scores command
// lists 64 rows, a 65th client is refused, and the game goes on (kills, no script errors); a bot kills client 63.
// Prints the measurements: server CPU per frame, snapshot sizes at 60 snapshots a second, the rate they need, peak
// memory.
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "fs/vfs.h"
#include "game/mpbots.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/oob.h"
#include "net/server.h"
#include "net/udp.h"
#include "netgame/dedicated.h"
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

double cpuSeconds() {
    rusage u{};
    getrusage(RUSAGE_SELF, &u);
    return double(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + double(u.ru_utime.tv_usec + u.ru_stime.tv_usec) * 1e-6;
}

// ---------------------------------------------------------------------------------------------------------------
// latch

std::string query(int port, const std::string& what) {
    net::UdpSocket sock;
    if (!sock.open(0, 0)) return {};
    net::NetAddress to;
    net::NetAddress::parse("127.0.0.1:" + std::to_string(port), to, 28960);
    auto pkt = net::makeOutOfBand(what + " xxx");
    sock.sendTo(to, pkt.data(), static_cast<int>(pkt.size()));
    static uint8_t buf[0x20000];
    net::NetAddress from;
    const int n = sock.receive(buf, sizeof buf, from, 2000);
    if (n <= 0) return {};
    auto t = net::outOfBandText(buf, n);
    return t ? *t : std::string();
}

std::string infoKey(int port, const std::string& key) {
    const std::string info = query(port, "getinfo");
    const size_t nl = info.find('\n');
    return nl == std::string::npos ? std::string() : net::infoValueForKey(info.substr(nl + 1), key);
}

void latch(const char* mainDir) {
    fs::Vfs vfs;
    vfs.mountDirectory(mainDir);
    netgame::DedicatedSettings s;
    s.map = "mp_toujane";
    s.gametype = "dm";
    s.port = 0;
    s.maxClients = 4;
    s.bots = 3;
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
        CHECK(infoKey(port, "sv_maxclients") == "4" && infoKey(port, "clients") == "3");
        // The client takes the last free slot; the next one finds the server full.
        net::GameClient client;
        client.name = "joiner";
        net::NetAddress to;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(port.load()), to, 28960);
        int64_t now = 1000;
        auto pollFor = [&](int ms) {
            for (int i = 0; i < ms / 20; ++i) {
                client.poll(now += 20, 20);
                if (client.state() >= net::ClientState::Primed) {
                    net::UserCmd c;
                    c.serverTime = client.commandTime(now);
                    client.sendCommand(c, now);
                }
            }
        };
        CHECK(client.connect(to, now));
        for (int i = 0; i < 400 && client.state() < net::ClientState::Active && client.state() != net::ClientState::Disconnected; ++i) pollFor(20);
        CHECK(client.state() == net::ClientState::Active);
        CHECK(infoKey(port, "clients") == "4");
        {
            net::GameClient full;
            full.connect(to, now);
            for (int i = 0; i < 200 && full.state() != net::ClientState::Disconnected && full.state() < net::ClientState::Primed; ++i)
                full.poll(now += 20, 20), pollFor(0);
            CHECK(full.state() == net::ClientState::Disconnected && full.dropReason.find("EXE_SERVERISFULL") != std::string::npos);
        }
        auto type = [&](const std::string& line) {
            std::lock_guard<std::mutex> lock(m);
            typed.push_back(line);
        };
        auto waitFor = [&](const std::string& key, const std::string& value) {
            for (int i = 0; i < 300; ++i) {
                if (infoKey(port, key) == value) return true;
                pollFor(100);
            }
            return false;
        };
        // A change while the map runs waits; a fast_restart of the same gametype keeps the slots.
        // It restarts the running level in place (docs/spec/mp.md "Fast restart"): no new gamestate, the snapshot restart flag flips.
        const int gamestates = client.gamestates;
        const int restartFlag = client.latest() ? client.latest()->snapFlags & 4 : -1;
        type("set sv_maxclients 6");
        type("fast_restart");
        for (int i = 0; i < 300 && client.latest() && (client.latest()->snapFlags & 4) == restartFlag; ++i) pollFor(100);
        CHECK(client.latest() && (client.latest()->snapFlags & 4) != restartFlag);
        CHECK(client.gamestates == gamestates);
        pollFor(1000);
        CHECK(infoKey(port, "sv_maxclients") == "4" && infoKey(port, "clients") == "4");
        // The next map load applies it: the client keeps its connection, the three bots come back, two slots stay free.
        type("map mp_toujane");
        CHECK(waitFor("sv_maxclients", "6"));
        pollFor(1500);
        CHECK(infoKey(port, "clients") == "4");
        CHECK(client.state() == net::ClientState::Active);
        // A smaller count: the network client (network slot 0) keeps its slot, one bot fits beside it.
        type("set sv_maxclients 2");
        type("map_restart");
        CHECK(waitFor("sv_maxclients", "2"));
        pollFor(1500);
        CHECK(infoKey(port, "clients") == "2");
        CHECK(client.state() == net::ClientState::Active);
        // Out of range: refused, nothing waits.
        type("set sv_maxclients 65");
        type("map mp_toujane");
        pollFor(3000);
        CHECK(waitFor("sv_maxclients", "2"));
        type("quit");
        for (int i = 0; i < 200 && client.state() != net::ClientState::Disconnected; ++i) pollFor(20);
    }
    t.join();
    CHECK(rc == 0);
}

// ---------------------------------------------------------------------------------------------------------------
// soak

// Where a bot is put to face a player standing at `t` (bringBot in the soak): of 16 directions the one with the longest
// clear run of a 32-unit box at chest height, up to 200 units out, 8 short of whatever ends the run and with floor
// under it. A spawn in a room or a lane has no clear 200 units in any direction (the smallest room of mp_toujane with
// a spawn leaves 52), so the distance follows the place; under 40 units (the two 30-unit player boxes and a gap) there
// is no spot.
std::optional<script::Vec3> bringSpot(game::World& w, const script::Vec3& t, int ignore, uint32_t mask = game::Contents::PlayerClipMask) {
    std::optional<script::Vec3> best;
    float bestRun = 0.0f;
    const script::Vec3 mins{-16, -16, -16}, maxs{16, 16, 16};
    for (int k = 0; k < 16; ++k) {
        const float a = float(k) * 3.14159265f / 8.0f;
        const auto tr = w.collision().trace({t[0], t[1], t[2] + 40}, {t[0] + std::cos(a) * 200.0f, t[1] + std::sin(a) * 200.0f, t[2] + 40}, mins, maxs,
                                            mask, ignore);
        if (tr.startSolid) continue;
        const float run = tr.fraction < 1 ? tr.fraction * 200.0f - 8.0f : 200.0f;
        if (run < 40.0f || run <= bestRun) continue;
        const script::Vec3 c{t[0] + std::cos(a) * run, t[1] + std::sin(a) * run, t[2]};
        const auto down = w.collision().trace({c[0], c[1], c[2] + 40}, {c[0], c[1], c[2] - 24}, mins, maxs, mask, ignore);
        if (down.startSolid || down.fraction >= 1) continue; // nothing to stand on there
        best = c, bestRun = run;
    }
    return best;
}

// How long the soak runs on past its length while no bot has killed client 63 yet (see the loop). With client 63 put at
// each of the 32 spawns in four differently timed games the kill came within 30 s in 126 of 128 and after 43 s at the latest.
constexpr int kBringExtraSeconds = 120;

void soak(const char* mainDir, int seconds) {
    fs::Vfs vfs;
    vfs.mountDirectory(mainDir);
    game::World w(vfs, "mp_toujane", true);
    w.vm().setLoopGuardIterations(200000u);
    w.cvars["mapname"] = "mp_toujane";
    w.cvars["sv_maxclients"] = "64";
    w.cvars["scr_dm_timelimit"] = "0";
    w.cvars["scr_dm_scorelimit"] = "0";
    w.cvars["scr_forcerespawn"] = "1"; // the network client stands still; it plays again after each death
    w.mpSetDedicated();
    w.mpStart("dm");
    CHECK(w.mpState().clients.size() == 64);
    (void)w.mpNav();
    w.mpSetBotSkill(1);
    netgame::WorldGame game(nullptr, "", "", 7, 64);
    game.setWorld(&w, "mp_toujane", "dm", 7);
    net::Server server(game, 5);
    server.maxClients = 64;
    server.serverId = 7;
    game.sendCommand = [&server](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
    game.clientPing = [&server](int slot) { return server.client(slot).ping; };
    server.info().mapname = "mp_toujane";
    server.info().gametype = "dm";
    CHECK(server.open(0));
    int bots = 0;
    // Bots are capped at game::kMaxBots (31); plain connected clients (no controller, they stay in the connecting state)
    // take the other slots up to client 62, so the network client gets the last number, 63.
    for (int i = 0; i < 40; ++i) {
        if (w.mpAddBot() >= 0) ++bots;
        w.frame();
    }
    CHECK(bots == game::kMaxBots && w.mpBotCount() == game::kMaxBots);
    CHECK(w.mpAddBot() < 0); // the cap, not the slots, refuses it
    for (int i = bots; i < 63; ++i) {
        CHECK(w.mpConnect("idle" + std::to_string(i)) >= 0);
        w.frame();
    }
    size_t inUse = 0;
    for (const auto& e : w.entities()) inUse += e && !e->obj->removed;
    std::printf("mp64 soak: %d bots, %zu entities in use\n", bots, inUse);

    // Client 63 spawns where the game puts it, which depends on the whole game before: a bot can be brought to it at
    // every deathmatch spawn of the map. The map's own walls decide that, so the bodies of the bots standing about at this
    // moment are not counted: where they stand right after joining follows their first steps, which change with any change
    // of how a bot's life starts (four spawns were blocked by bots once the bots stopped starting with the single-player
    // spawn slide). The bring itself (below) traces against the bodies there are then.
    {
        int spawns = 0, withSpot = 0;
        for (const auto& e : w.entities())
            if (e && !e->obj->removed && e->classname == "mp_dm_spawn") {
                ++spawns;
                if (bringSpot(w, e->obj->get("origin").asVector(), -1, game::Contents::PlayerClipMask & ~game::Contents::PlayerBody)) ++withSpot;
                else std::printf("mp64 soak: no spot at the spawn %s\n", e->obj->get("origin").toString().c_str());
            }
        std::printf("mp64 soak: a spot to bring a bot to at %d of %d deathmatch spawns\n", withSpot, spawns);
        CHECK(spawns > 0 && withSpot == spawns);
    }
    net::NetAddress to;
    net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), to, 28960);
    int64_t now = 100000;
    net::GameClient client;
    client.name = "human";
    CHECK(client.connect(to, now));
    net::UserCmd cmd;
    int64_t nextCmd = now;
    auto step = [&](int ms) {
        // Server and client share the simulated clock; the client sends a command every 16 ms (a 60 Hz frame).
        for (int i = 0; i < ms; i += 4) {
            now += 4;
            server.poll(now, 0);
            client.poll(now, 0);
            if (client.state() >= net::ClientState::Primed && now >= nextCmd) {
                net::UserCmd c = cmd;
                c.serverTime = client.commandTime(now);
                client.sendCommand(c, now);
                nextCmd = now + 16;
            }
        }
    };
    for (int i = 0; i < 1000 && client.state() != net::ClientState::Active && client.state() != net::ClientState::Disconnected; ++i) step(20);
    CHECK(client.state() == net::ClientState::Active);
    CHECK(client.clientNum == 63);
    // It joins the game (the menu choice of a team and a weapon) like a player: its snapshots are those of a player.
    w.mpAutoJoin(63);
    int used = 0;
    for (const auto& c : w.mpState().clients) used += c.state != game::MpClientState::Free;
    CHECK(used == 64);
    // A 65th client: the network slots are free but the game has no client left.
    {
        net::GameClient extra;
        extra.connect(to, now);
        for (int i = 0; i < 200 && extra.state() != net::ClientState::Disconnected && extra.state() < net::ClientState::Primed; ++i) {
            step(20);
            extra.poll(now, 0);
        }
        CHECK(extra.state() == net::ClientState::Disconnected);
    }
    int slot = -1;
    for (const auto& [s, n] : game.slots())
        if (n == 63) slot = s;
    CHECK(slot >= 0);
    if (slot < 0) return;
    step(2000); // spawns settle
    game::Entity* human = w.mpClientEntity(63);
    CHECK(human && human->obj->get("sessionstate").toString() == "playing");
    // A bot killed client 63 (the obituary names a bot as the attacker).
    auto botKilled63 = [&w] {
        for (const auto& ob : w.mpState().obituaryLog)
            if (ob.victim == 63 && ob.attacker >= 0 && ob.attacker < 63) return true;
        return false;
    };
    // The playing bot nearest to `h` with rounds in its clip (a bot that has fired all its ammunition fires no more) goes
    // to a spot up to 200 units from it with a clear line (bringSpot; the movement restarts there), facing it. A bot needs about half a second
    // to notice a player who stands still but turns to its next waypoint at once (a bot leaves with a notice of 0.7 of 1), so
    // client 63 draws its attention with a shot past its head (see the loop); a bot brought is not taken away again while it is
    // within 350 units and, when it has left or died, the next one is another bot than the last three: the nearest one is often busy with a fight of its
    // own, which it keeps (a bot keeps its enemy unless another is much closer). The bot brought is made a veteran (skill 3):
    // in this test's runs a regular (skill 1) strafing 100 units away fired from the hip with its view well behind the
    // bearing and needed 34 to 44 s for the kill, a veteran 8 to 10 s.
    int botsBrought = 0, broughtBot = -1, nudgeBot = -1;
    std::vector<int> recentlyBrought;
    auto bringBot = [&w, &recentlyBrought, &broughtBot, &nudgeBot](game::Entity& h) {
        const auto t = h.obj->get("origin").asVector();
        game::Entity* best = nullptr;
        float bestD = 1e9f;
        int bestC = -1;
        if (game::Entity* b = broughtBot >= 0 ? w.mpClientEntity(broughtBot) : nullptr; b && b->obj->get("sessionstate").toString() == "playing") {
            const auto o = b->obj->get("origin").asVector();
            if (std::hypot(o[0] - t[0], o[1] - t[1]) < 350.0f) return false;
        }
        for (int c = 0; c < 63; ++c)
            if (game::Entity* b = w.mpClientEntity(c); b && b->obj->get("sessionstate").toString() == "playing" && w.mpBot(c) &&
                                                       w.mpBot(c)->clip >= 3 &&
                                                       std::find(recentlyBrought.begin(), recentlyBrought.end(), c) == recentlyBrought.end()) {
                const auto o = b->obj->get("origin").asVector();
                if (const float d = std::hypot(o[0] - t[0], o[1] - t[1]); d < bestD) best = b, bestD = d, bestC = c;
            }
        if (!best) return false;
        const auto spot = bringSpot(w, t, h.number);
        if (!spot) return false;
        const script::Vec3 c = *spot;
        recentlyBrought.push_back(bestC);
        if (recentlyBrought.size() > 3) recentlyBrought.erase(recentlyBrought.begin());
        broughtBot = nudgeBot = bestC;
        w.mpBot(bestC)->skill = 3; // a veteran from here on: it notices sooner and its aim keeps up with its own strafing
        best->obj->set("origin", script::Value(c));
        best->obj->set("angles", script::Value(script::Vec3{0.0f, std::atan2(t[1] - c[1], t[0] - c[0]) * 180.0f / 3.14159265f, 0.0f}));
        return true;
    };
    const int64_t snaps0 = server.client(slot).snapshotsSent, bytes0 = server.client(slot).snapshotBytes;
    const int64_t simStart = now;
    const double cpu0 = cpuSeconds();
    const auto wall0 = std::chrono::steady_clock::now();
    size_t maxClientStates = 0, maxEntities = 0, maxPlayers = 0;
    std::vector<int> sizes;
    int64_t lastBytes = bytes0, lastSnaps = snaps0;
    // The soak runs for `seconds`, and on while no bot has killed client 63 yet (kBringExtraSeconds at most): how long a
    // brought bot needs depends on the place and on its weapon, and the kill is what the checks below are about.
    int killedAfter = -1;
    for (int sec = 0; sec < seconds || (!botKilled63() && sec < seconds + kBringExtraSeconds); ++sec) {
        if (killedAfter < 0 && botKilled63()) killedAfter = sec;
        for (int k = 0; k < 50; ++k) {
            step(20);
            if (k == 5 && broughtBot >= 0 && nudgeBot == broughtBot) {
                // Client 63 fires a shot past the bot's head (a miss: no hit, no damage): the crack points the bot at the
                // shooter, which it then sees and notices at once (docs/spec/mp-bots.md "Hearing"). A bot that has to find a
                // player standing still by its own look turns away to its next waypoint before it has noticed one, so
                // whether a brought bot finds client 63 would be a matter of luck.
                nudgeBot = -1;
                game::Entity* shooter = w.mpClientEntity(63);
                game::Entity* b = w.mpClientEntity(broughtBot);
                if (shooter && b && shooter->obj->get("sessionstate").toString() == "playing" && b->obj->get("sessionstate").toString() == "playing") {
                    if (game::MpBot* mb = w.mpBot(broughtBot)) mb->alert.valid = false; // the sounds of the fights it was in
                    const auto so = shooter->obj->get("origin").asVector(), bo = b->obj->get("origin").asVector();
                    const script::Vec3 from{so[0], so[1], so[2] + 60.0f}, eye{bo[0], bo[1], bo[2] + 60.0f};
                    const float dx = eye[0] - from[0], dy = eye[1] - from[1], dz = eye[2] - from[2], l = std::sqrt(dx * dx + dy * dy + dz * dz);
                    w.mpBotBulletPassed(*shooter, from, script::Vec3{eye[0] + dx / l * 300.0f, eye[1] + dy / l * 300.0f, eye[2] + dz / l * 300.0f},
                                        nullptr);
                }
            }
            const auto& sc = server.client(slot);
            if (sc.snapshotsSent > lastSnaps) {
                // the average of the snapshots of these 20 ms (one or two)
                sizes.push_back(int((sc.snapshotBytes - lastBytes) / (sc.snapshotsSent - lastSnaps)));
                lastBytes = sc.snapshotBytes, lastSnaps = sc.snapshotsSent;
            }
            if (const net::ClientSnapshot* sn = client.latest()) {
                maxClientStates = std::max(maxClientStates, sn->clients.size());
                maxEntities = std::max(maxEntities, sn->entities.size());
                size_t players = 0;
                for (const auto& [n, e] : sn->entities) players += n < 64;
                maxPlayers = std::max(maxPlayers, players);
            }
        }
        if (sec == seconds / 2) client.addReliableCommand("score");
        // Client 63 stands at its spawn and fires nothing at anybody: whether a bot's path passes it depends on every hit of the
        // soak (the bots' poses, their aim and so their fights), so in some runs none comes by. From a sixth of the soak
        // on, while no bot has killed it, a bot with rounds in its clip is brought every two seconds (see bringBot) to a clear
        // spot 200 units away, facing it, and client 63 fires a shot past its head (the nudge in the loop above); the bot's
        // own sight, aim and bullets (through client 63's posed hit boxes) do the rest.
        if (sec >= seconds / 6 && sec % 2 == 0 && !botKilled63())
            if (game::Entity* h = w.mpClientEntity(63); h && h->obj->get("sessionstate").toString() == "playing")
                if (bringBot(*h)) ++botsBrought;
    }
    const double cpu = cpuSeconds() - cpu0;
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - wall0).count();
    const double simSeconds = double(now - simStart) / 1000.0;
    const auto& sc = server.client(slot);
    const int64_t snaps = sc.snapshotsSent - snaps0;
    const double meanBytes = snaps ? double(sc.snapshotBytes - bytes0) / double(snaps) : 0.0;
    std::sort(sizes.begin(), sizes.end());
    const int p95 = sizes.empty() ? 0 : sizes[sizes.size() * 95 / 100];
    size_t over1400 = 0;
    for (int b : sizes) over1400 += b > 1400;
    int kills = 0, deaths = 0;
    for (const auto& c : w.mpState().clients)
        if (c.ent) {
            const auto sv = c.ent->obj->get("score"), dv = c.ent->obj->get("deaths");
            kills += sv.isInt() ? sv.asInt() : 0;
            deaths += dv.isInt() ? dv.asInt() : 0;
        }
    rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
    // At the server's rate cap a remote client gets the next snapshot after (min(bytes,1500) * 1000 + 48000) / rate
    // ms (docs/spec/net.md section 4a); 60 a second needs a rate of at least this.
    const double rateFor60 = (std::min(meanBytes, 1500.0) * 1000.0 + 48000.0) / (1000.0 / 60.0);
    std::printf("mp64 soak: %.0f s simulated in %.1f s wall, %.1f s CPU: %.2f ms CPU per 50 ms server frame (server, 31 bots, "
                "one client's decode)\n", simSeconds, wall, cpu, cpu * 1000.0 / (simSeconds * 20.0));
    std::printf("mp64 soak: snapshots %lld (%.1f/s), mean %.0f bytes, p95 %d, max %d, %zu of %zu samples over 1400 bytes;"
                " a remote client needs rate %.0f for 60/s (cap 90000: %.1f/s at the mean)\n",
                (long long)snaps, double(snaps) / simSeconds, meanBytes, p95, sc.maxSnapshotBytes, over1400, sizes.size(),
                rateFor60, 90000.0 / ((std::min(meanBytes, 1500.0) * 1000.0 + 48000.0) / 1000.0));
    std::printf("mp64 soak: up to %zu client states, %zu entities, %zu players in a snapshot; kills %d deaths %d; peak RSS %.0f MB\n",
                maxClientStates, maxEntities, maxPlayers, kills, deaths, double(ru.ru_maxrss) / (1024.0 * 1024.0));
    CHECK(maxClientStates == 64);
    CHECK(maxPlayers > 0);
    // 60 a second while it plays; a killcam gets the frame snapshots only (20 a second, docs/spec/net.md section 10).
    CHECK(double(snaps) / simSeconds > 30.0);
    CHECK(deaths > 0);
    // Client 63 was killed by a bot (its body, the killcam of the highest client number) and plays again.
    human = w.mpClientEntity(63);
    const auto hd = human ? human->obj->get("deaths") : script::Value();
    std::printf("mp64 soak: client 63 deaths %d, session state %s, killed by a bot %d (a bot brought to it %d times)\n",
                hd.isInt() ? hd.asInt() : -1, human ? human->obj->get("sessionstate").toString().c_str() : "-", int(botKilled63()),
                botsBrought);
    if (botKilled63()) std::printf("mp64 soak: a bot killed client 63 within %d s\n", killedAfter < 0 ? int(simSeconds + 0.5) : killedAfter);
    CHECK(hd.isInt() && hd.asInt() > 0);
    CHECK(botKilled63());
    // The scores command with all 64 rows.
    bool scores = false;
    for (const std::string& c : client.takeServerCommands())
        if (c.rfind("b 64 ", 0) == 0) scores = true;
    CHECK(scores);
    CHECK(w.vm().errors().empty());
    for (const auto& e : w.vm().errors()) std::cerr << "script error: " << e << "\n";
}

} // namespace

int main(int argc, char** argv) {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    const std::string mode = argc > 1 ? argv[1] : "latch";
    if (mode == "latch") latch(main);
    else if (mode == "soak") soak(main, argc > 2 ? std::max(1, std::atoi(argv[2])) : 30);
    else {
        std::cerr << "usage: test_mp64 latch | soak [seconds]\n";
        return 2;
    }
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "mp64 " << mode << ": ok\n";
    return failures ? 1 : 0;
}
