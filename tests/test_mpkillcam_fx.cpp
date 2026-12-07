// End to end, headless (docs/spec/mp-hud.md "Effects in the killcam"): smoke screens in the killcam are those of the replayed
// moment, not of the live world. Smoke A pops before the first shown frame, smoke B inside the replayed span, smoke C live while
// the killcam runs. At the start of the killcam only A runs, at its age then (the effects running are dropped first); B begins
// when its frame is shown, at age 0; C is not shown by the killcam. After the killcam all three run at their live ages.
// For the local client and for a network client. Needs IW2_MAIN.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/mpkillcam.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/server.h"
#include "netgame/netmove.h"
#include "netgame/remoteview.h"
#include "netgame/worldgame.h"
#include "script/vm.h"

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
using game::Entity;
using game::World;
using script::Value;

constexpr const char* kMap = "mp_carentan";
constexpr const char* kSmoke = "smoke_grenade_american_mp";

game::Vec3 origin(Entity* e) { return e ? e->obj->get("origin").asVector() : game::Vec3{0, 0, 0}; }
std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
Value call(World& w, const std::string& fn, std::vector<Value> args, Value self = Value()) {
    script::Thread t;
    script::CallContext c{w.vm(), t, self, std::span<Value>(args)};
    return w.vm().builtin(fn)(c);
}

struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::unique_ptr<net::GameClient> client;
    int64_t now = 1000;

    Game(fs::Vfs& vfs) : host(vfs, kMap, true), game(nullptr, "", "", 7, 8), server(game, 5) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = kMap;
        host.mpStart("dm");
        const int local = host.mpConnect("host");
        host.mpBegin(local);
        host.frame();
        game.setWorld(&host, kMap, "dm", 7);
        game.worldOwnedByHost = true;
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = kMap;
        server.info().gametype = "dm";
    }
    void clientStep() {
        client->poll(now, 1);
        if (client->state() >= net::ClientState::Primed) {
            net::UserCmd c;
            c.serverTime = client->commandTime(now);
            client->sendCommand(c, now);
        }
        (void)client->takeServerCommands();
    }
    void serverFrame() {
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
    }
    void step() {
        clientStep();
        serverFrame();
        now += 50;
    }
    int connect(const std::string& name) {
        client = std::make_unique<net::GameClient>();
        client->name = name;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        client->connect(a, now);
        for (int i = 0; i < 200 && client->state() != net::ClientState::Active; ++i) step();
        return client->state() == net::ClientState::Active ? client->clientNum : -1;
    }
};

// Puts `victim` into a killcam of `killer` with a fixed delay (the scripts' countdown is not run here).
void startKillcam(Entity& victim, Entity& killer, float seconds) {
    victim.obj->set("sessionstate", Value("spectator"));
    victim.obj->set("spectatorclient", Value(int32_t(killer.number)));
    victim.obj->set("archivetime", Value(seconds));
}
void endKillcam(Entity& victim) {
    victim.obj->set("spectatorclient", Value(int32_t(-1)));
    victim.obj->set("archivetime", Value(0.0f));
}

// The frame times of the smoke explosions in the archive, oldest first.
std::vector<int64_t> smokePops(World& w, int64_t since) {
    std::vector<int64_t> t;
    if (const game::MpArchive* ar = w.mpArchive())
        for (const auto& f : ar->frames)
            for (const game::ArchivedEvent& ev : f.events)
                if (ev.kind == game::ArchivedEvent::Explosion && ev.name == kSmoke && f.timeMs >= since) t.push_back(f.timeMs);
    return t;
}

// The ages the smokes of the archive that began before `refMs` have at `refMs` (the archive is 60 s long), youngest first.
std::vector<int> pastAges(World& w, int64_t refMs) {
    std::vector<int> ages;
    for (int64_t t : smokePops(w, 0))
        if (t < refMs && refMs - t <= 60000) ages.push_back(int(refMs - t));
    std::sort(ages.begin(), ages.end());
    return ages;
}
// `got` agrees with `want` (both sorted) within `tol` ms.
bool sameAges(const std::vector<int>& got, const std::vector<int>& want, int tol) {
    if (got.size() != want.size()) return false;
    for (size_t i = 0; i < got.size(); ++i)
        if (std::abs(got[i] - want[i]) > tol) return false;
    return true;
}
std::vector<int> agedOf(const std::vector<std::pair<std::string, int>>& smoke) {
    std::vector<int> a;
    for (const auto& s : smoke)
        if (s.second > 0) a.push_back(s.second);
    std::sort(a.begin(), a.end());
    return a;
}

// What a front end sees of the effects: the reset requests and the smoke cloud effects (path, age) it was told to play.
struct FxSeen {
    int resets = 0;
    std::vector<std::pair<std::string, int>> smoke;
    void take(World& w) {
        if (w.takeFxReset()) ++resets;
        for (const auto& fx : w.takeFxEvents())
            if (lower(fx.path).find("smoke_grenade") != std::string::npos) smoke.push_back({fx.path, fx.ageMs});
    }
    void clear() { resets = 0, smoke.clear(); }
    int aged() const {
        int n = 0;
        for (const auto& s : smoke) n += s.second > 0;
        return n;
    }
    int fresh() const { return int(smoke.size()) - aged(); }
};

struct Scene {
    Game& g;
    std::function<void()> throwSmoke;                // the killer throws one
    std::function<void(float)> begin;                // the viewer enters the killcam of the killer, `seconds` back
    std::function<void()> finish;                    // and leaves it
    std::function<void(FxSeen&)> observe;            // drains what the viewer's front end got since the last call
    std::function<int64_t()> now;                    // the server time of the last thing observed
};

void scenario(const char* label, Scene& sc) {
    Game& g = sc.g;
    FxSeen seen;
    const int64_t since = g.host.timeMs();
    auto popsUntil = [&](size_t n) {
        for (int i = 0; i < 400 && smokePops(g.host, since).size() < n; ++i) g.step();
        CHECK(smokePops(g.host, since).size() >= n);
    };
    sc.throwSmoke();
    popsUntil(1);
    for (int i = 0; i < 40; ++i) g.step();
    sc.throwSmoke();
    popsUntil(2);
    for (int i = 0; i < 30; ++i) g.step();
    const std::vector<int64_t> before = smokePops(g.host, since);
    if (before.size() < 2) return;
    const int64_t tA = before[0], tB = before[1];
    sc.observe(seen);
    seen.clear();

    // The killcam shows the frames from 1 s after A on: A runs, B is still to come, C is thrown now.
    const int64_t shownStart = tA + 1000;
    const int64_t delayMs = g.host.timeMs() - shownStart;
    sc.throwSmoke();
    sc.begin(float(delayMs) * 0.001f);
    int64_t tC = -1;
    int firstStep = -1, seeded = 0;
    for (int i = 0; i < 600; ++i) {
        g.step();
        sc.observe(seen);
        const std::vector<int64_t> pops = smokePops(g.host, since);
        if (firstStep < 0 && seen.resets > 0) {
            firstStep = i;
            // The first frame of the killcam: the effects running were dropped; the smokes that began before the shown frame run
            // again, at their age then (A, and those of earlier scenes in the archive), and none begins anew.
            CHECK(seen.resets == 1);
            CHECK(sameAges(agedOf(seen.smoke), pastAges(g.host, sc.now() - delayMs), 150));
            CHECK(agedOf(seen.smoke).size() >= 1);
            CHECK(seen.fresh() == 0);
            seeded = int(seen.aged());
        }
        if (pops.size() >= 3) tC = pops[2];
        const int64_t shown = g.host.timeMs() - delayMs;
        if (tC >= 0 && shown > tB + 100) break;
    }
    CHECK(tC > 0);
    const int64_t shownEnd = sc.now() - delayMs;
    // B began when its frame was shown (age 0), once; C, live in the meantime, is not shown (its frame is not reached yet).
    std::cout << label << ": killcam " << seen.resets << " reset(s), smoke effects " << seen.smoke.size() << " (" << seen.aged() << " aged, "
              << seen.fresh() << " new), shown to " << (shownEnd - tA) << " ms after A, C popped " << (tC - tA) << " ms after A\n";
    CHECK(seen.resets == 1);
    CHECK(seen.fresh() == 1);
    CHECK(seen.aged() == seeded);
    CHECK(tC > shownEnd);

    // The killcam over: all three smokes run at their live age.
    seen.clear();
    sc.finish();
    int64_t nowMs = 0;
    for (int i = 0; i < 10 && seen.resets == 0; ++i) { // the first frame after the killcam (a network client's snapshot arrives a frame later)
        g.step();
        sc.observe(seen);
        nowMs = sc.now();
    }
    std::cout << label << ": after the killcam " << seen.resets << " reset(s), " << seen.aged() << " aged smoke effects\n";
    CHECK(seen.resets == 1);
    CHECK(seen.fresh() == 0);
    CHECK(agedOf(seen.smoke).size() >= 3);
    CHECK(sameAges(agedOf(seen.smoke), pastAges(g.host, nowMs), 100));
}

void run(fs::Vfs& vfs) {
    Game g(vfs);
    g.host.mpAutoJoin(0);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int a = g.connect("alpha");
    CHECK(a > 0);
    if (a <= 0) return;
    g.host.mpAutoJoin(a);
    for (int i = 0; i < 60; ++i) g.step();
    call(g.host, "setarchive", {Value(true)});
    Entity* alpha = g.host.mpClientEntity(a);
    Entity* hostPlayer = g.host.player();
    CHECK(alpha && hostPlayer);
    if (!alpha || !hostPlayer) return;
    (void)g.host.takeFxEvents();

    // --- The local killcam: alpha throws, the host watches alpha's killcam. ---
    {
        Scene sc{g, {}, {}, {}, {}, {}};
        const game::Vec3 eye = origin(alpha);
        sc.throwSmoke = [&] { g.host.clientThrowGrenade(*alpha, kSmoke, {eye[0], eye[1], eye[2] + 660.0f}, {-89.0f, 0.0f, 0.0f}, {0, 0, 0}); };
        sc.begin = [&](float seconds) { startKillcam(*hostPlayer, *alpha, seconds); };
        sc.finish = [&] { endKillcam(*hostPlayer); };
        sc.observe = [&](FxSeen& s) { s.take(g.host); };
        sc.now = [&] { return g.host.timeMs(); };
        scenario("local killcam", sc);
        endKillcam(*hostPlayer);
        for (int i = 0; i < 20; ++i) g.step();
        (void)g.host.takeFxEvents();
    }

    // --- A network client's killcam: the host throws, alpha watches the host's killcam. ---
    {
        World view(vfs, kMap, true);
        view.mpStartRemote();
        netgame::RemoteView rv;
        int lastApplied = -1;
        int64_t lastTime = 0;
        Scene sc{g, {}, {}, {}, {}, {}};
        const game::Vec3 eye = origin(hostPlayer);
        sc.throwSmoke = [&] { g.host.playerThrowGrenade(kSmoke, {eye[0], eye[1], eye[2] + 660.0f}, {-89.0f, 0.0f, 0.0f}, {0, 0, 0}); };
        sc.begin = [&](float seconds) { startKillcam(*alpha, *hostPlayer, seconds); };
        sc.finish = [&] { endKillcam(*alpha); };
        sc.observe = [&](FxSeen& s) {
            const net::ClientSnapshot* snap = g.client->latest();
            if (snap && snap->valid && snap->serverTime != lastApplied) {
                lastApplied = snap->serverTime;
                lastTime = snap->serverTime;
                rv.apply(view, *snap, g.client->configstrings, a, view.timeMs());
            }
            s.take(view);
        };
        sc.now = [&] { return lastTime; };
        scenario("network killcam", sc);
    }
    g.client->disconnect();
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    run(vfs);
    std::cout << (failures ? "mpkillcam_fx_e2e: FAILED\n" : "mpkillcam_fx_e2e: ok\n");
    return failures ? 1 : 0;
}
