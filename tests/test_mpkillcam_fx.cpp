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
        for (const std::string& cmd : client->takeServerCommands()) { // a configstring the server added later ("d <index> <value>")
            
            if (cmd.rfind("d ", 0) != 0) continue;
            const size_t sp = cmd.find(' ', 2);
            if (sp != std::string::npos) client->configstrings[std::atoi(cmd.c_str() + 2)] = cmd.substr(sp + 1);
        }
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

// What the scenario watches: the effect log's entries that count as a "pop", and the substring of their effects' paths.
bool gBolted = false; // the effects of the scenario are bolted to an entity tag
std::function<bool(const game::ArchivedEvent&)> gPop = [](const game::ArchivedEvent& ev) { return ev.kind == game::ArchivedEvent::Explosion && ev.name == kSmoke; };
std::string gPath = "smoke_grenade";

// The times of the pops in the archive's effect log, oldest first.
std::vector<int64_t> smokePops(World& w, int64_t since) {
    std::vector<int64_t> t;
    if (const game::MpArchive* ar = w.mpArchive())
        for (const auto& e : ar->effects)
            if (gPop(e.event) && e.timeMs >= since) t.push_back(e.timeMs);
    return t;
}

struct FxEv {
    std::string path;
    int age = 0;
    bool noMarks = false;
    int entity = -1;
    std::string tag;
};
// The ages the smokes of the effect log that began before `refMs` have at `refMs`, youngest first.
std::vector<int> pastAges(World& w, int64_t refMs) {
    std::vector<int> ages;
    for (int64_t t : smokePops(w, 0))
        if (t < refMs && refMs - t <= game::MpArchive::kEffectLogMs) ages.push_back(int(refMs - t));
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
std::vector<int> agedOf(const std::vector<FxEv>& smoke) {
    std::vector<int> a;
    for (const auto& s : smoke)
        if (s.age > 0) a.push_back(s.age);
    std::sort(a.begin(), a.end());
    return a;
}

// What a front end sees of the effects: the reset requests and the smoke cloud effects (path, age) it was told to play.
struct FxSeen {
    int resets = 0;
    std::vector<FxEv> smoke;
    void take(World& w) {
        if (w.takeFxReset()) ++resets;
        for (const auto& fx : w.takeFxEvents())
            if (lower(fx.path).find(gPath) != std::string::npos) smoke.push_back({fx.path, fx.ageMs, fx.noMarks, fx.entity, fx.tag});
    }
    void clear() { resets = 0, smoke.clear(); }
    int aged() const {
        int n = 0;
        for (const auto& s : smoke) n += s.age > 0;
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
            for (const FxEv& e : seen.smoke) {
                CHECK(e.noMarks); // their marks were made live
                if (gBolted) CHECK(e.entity >= 0 && !e.tag.empty());
            }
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
    // Only C (made while the killcam ran: never played live) is seeded with its marks.
    int withMarks = 0;
    for (const FxEv& e : seen.smoke) withMarks += !e.noMarks;
    CHECK(withMarks == 1);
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

    // The scenario for the local killcam (alpha throws, the host watches) and for a network client's (the host throws, alpha watches).
    const auto both = [&](const char* name, const std::function<void(bool local)>& throwIt, bool netToo = true) {
        {
            Scene sc{g, {}, {}, {}, {}, {}};
            sc.throwSmoke = [&] { throwIt(true); };
            sc.begin = [&](float seconds) { startKillcam(*hostPlayer, *alpha, seconds); };
            sc.finish = [&] { endKillcam(*hostPlayer); };
            sc.observe = [&](FxSeen& s) { s.take(g.host); };
            sc.now = [&] { return g.host.timeMs(); };
            scenario((std::string("local killcam, ") + name).c_str(), sc);
            endKillcam(*hostPlayer);
            for (int i = 0; i < 20; ++i) g.step();
            (void)g.host.takeFxEvents();
        }
        if (netToo) {
            World view(vfs, kMap, true);
            view.mpStartRemote();
            netgame::RemoteView rv;
            int lastApplied = -1;
            int64_t lastTime = 0;
            Scene sc{g, {}, {}, {}, {}, {}};
            sc.throwSmoke = [&] { throwIt(false); };
            sc.begin = [&](float seconds) { startKillcam(*alpha, *hostPlayer, seconds); };
            sc.finish = [&] { endKillcam(*alpha); };
            sc.observe = [&](FxSeen& s) {
                const net::ClientSnapshot* snap = g.client->latest();
                if (snap && snap->valid && snap->serverTime != lastApplied) {
                    lastApplied = snap->serverTime;
                    lastTime = snap->serverTime;
                    view.frame(); // the client's own clock, 50 ms a snapshot
                    view.mpSetRemotePlayers(netgame::RemoteView::players(*snap, *snap, 0.0f, a, g.client->configstrings));
                    rv.apply(view, *snap, g.client->configstrings, a, view.timeMs());
                }
                s.take(view);
            };
            sc.now = [&] { return lastTime; };
            scenario((std::string("network killcam, ") + name).c_str(), sc);
            endKillcam(*alpha);
            for (int i = 0; i < 20; ++i) g.step();
        }
    };

    // Smoke grenades: explosions.
    const game::Vec3 aEye = origin(alpha), hEye = origin(hostPlayer);
    both("smoke grenades", [&](bool local) {
        if (local) g.host.clientThrowGrenade(*alpha, kSmoke, {aEye[0], aEye[1], aEye[2] + 660.0f}, {-89.0f, 0.0f, 0.0f}, {0, 0, 0});
        else g.host.playerThrowGrenade(kSmoke, {hEye[0], hEye[1], hEye[2] + 660.0f}, {-89.0f, 0.0f, 0.0f}, {0, 0, 0});
    });

    // Script effects (playfx): the same, also over the wire.
    const Value fxId = call(g.host, "loadfx", {Value("fx/props/test_script_fx.efx")});
    gPop = [](const game::ArchivedEvent& ev) { return ev.kind == game::ArchivedEvent::ScriptFx && ev.name.find("test_script_fx") != std::string::npos && ev.owner < 0; };
    gPath = "test_script_fx";
    both("script effects", [&](bool) { call(g.host, "playfx", {fxId, Value(game::Vec3{aEye[0], aEye[1], aEye[2] + 30.0f}), Value(game::Vec3{0, 0, 1})}); });

    // Script effects bolted to an entity's tag (playfxontag) and the trail of a rocket: archived with the entity and the tag, and
    // seeded and replayed with them (the host's killcam; the network client plays neither).
    const Value boltId = call(g.host, "loadfx", {Value("fx/props/test_bolt_fx.efx")});
    gBolted = true;
    gPop = [](const game::ArchivedEvent& ev) { return ev.kind == game::ArchivedEvent::ScriptFx && ev.name.find("test_bolt_fx") != std::string::npos && ev.owner >= 0; };
    gPath = "test_bolt_fx";
    both("bolted script effects", [&](bool) { call(g.host, "playfxontag", {boltId, Value(alpha->obj), Value("tag_origin")}); });
    gPop = [](const game::ArchivedEvent& ev) { return ev.kind == game::ArchivedEvent::ScriptFx && ev.name.find("emitter_panzerfaust") != std::string::npos && ev.owner >= 0; };
    gPath = "emitter_panzerfaust";
    both("rocket trails", [&](bool) { g.host.debugSpawnRocketFrom(*alpha, "panzerfaust_mp", {aEye[0], aEye[1], aEye[2] + 40.0f}, {0, 0, 1}); }, false);
    gBolted = false;

    // A rocket's trail over the wire: a network client sees it bolted to the missile's tag (live; in a killcam it is there while the
    // missile is in the shown frame).
    {
        World view(vfs, kMap, true);
        view.mpStartRemote();
        netgame::RemoteView rv;
        int lastApplied = -1, bolted = 0, resolved = 0;
        std::string tag;
        const game::Vec3 dirs[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        size_t tried = 0;
        bool flying = false;
        for (int i = 0; i < 16 && !(flying && bolted > 0); ++i) {
            if (!flying && tried < 6) { // a direction in which the rocket is still in the air after a frame
                g.host.debugSpawnRocketFrom(*hostPlayer, "panzerfaust_mp", {hEye[0], hEye[1], hEye[2] + 40.0f}, dirs[tried++]);
            }
            g.step();
            flying = false;
            for (const auto& e : g.host.entities()) flying = flying || (e->rocket && !e->obj->removed);
            const net::ClientSnapshot* snap = g.client->latest();
            if (snap && snap->valid && snap->serverTime != lastApplied) {
                lastApplied = snap->serverTime;
                view.frame();
                view.mpSetRemotePlayers(netgame::RemoteView::players(*snap, *snap, 0.0f, a, g.client->configstrings));
                rv.apply(view, *snap, g.client->configstrings, a, view.timeMs());
            }
            for (const auto& fx : view.takeFxEvents())
                if (lower(fx.path).find("emitter_panzerfaust") != std::string::npos) {
                    ++bolted;
                    tag = fx.tag;
                    resolved += fx.entity >= 0 && view.debugEntity(fx.entity) && !view.debugEntity(fx.entity)->obj->removed &&
                                !view.debugEntity(fx.entity)->obj->get("model").toString().empty();
                }
        }
        std::cout << "rocket trail over the wire: " << bolted << " bolted effect(s) of " << tried << " rocket(s), tag " << tag << ", " << resolved << " on a model\n";
        CHECK(bolted >= 1);
        CHECK(resolved == bolted);
        CHECK(size_t(bolted) <= tried); // once for each rocket, not again from a later snapshot
        CHECK(tag == "tag_origin");
    }

    // The marks of bullet impacts: part of the replay, as the explosions' are (fire a bullet into the floor).
    {
        const game::Vec3 s0 = {aEye[0], aEye[1], aEye[2] + 20.0f};
        game::Vec3 e0 = {aEye[0], aEye[1], aEye[2] - 400.0f};
        const auto shoot = [&] { (void)g.host.debugFireBulletFrom(*alpha, s0, e0); };
        const auto taken = [&](World& w, int& all, int& marks) {
            all = marks = 0;
            for (const auto& fx : w.takeFxEvents())
                if (lower(fx.path).find("impacts") != std::string::npos) {
                    ++all;
                    marks += fx.marksOnly;
                }
        };
        int all = 0, marks = 0;
        // A direction whose surface has the mark the effect data omits (a mark-only event of its own), if the map has one around.
        for (const game::Vec3& d : {game::Vec3{0, 0, -400}, game::Vec3{500, 0, 0}, game::Vec3{-500, 0, 0}, game::Vec3{0, 500, 0}, game::Vec3{0, -500, 0}}) {
            e0 = {s0[0] + d[0], s0[1] + d[1], s0[2] + d[2]};
            (void)g.host.takeFxEvents();
            shoot();
            taken(g.host, all, marks);
            if (marks > 0) break;
        }
        for (int i = 0; i < 20; ++i) g.step(); // out of the replayed moment
        (void)g.host.takeFxEvents();
        shoot();
        taken(g.host, all, marks);
        const int liveAll = all, liveMarks = marks;
        std::cout << "bullet impact (live): " << liveAll << " effect event(s), " << liveMarks << " mark-only\n";
        CHECK(liveAll >= 1);
        for (int i = 0; i < 6; ++i) g.step();
        (void)g.host.takeFxEvents();
        // The host's killcam shows a moment before the shot: the replay plays the same effects and marks again.
        startKillcam(*hostPlayer, *alpha, 0.5f);
        int replayAll = 0, replayMarks = 0;
        for (int i = 0; i < 10; ++i) {
            g.step();
            taken(g.host, all, marks);
            replayAll += all, replayMarks += marks;
        }
        std::cout << "bullet impact (replay): " << replayAll << " effect event(s), " << replayMarks << " mark-only\n";
        CHECK(replayAll == liveAll);
        CHECK(replayMarks == liveMarks);
        // A shot made while it runs is hidden, and its marks come at its end (not its effects again).
        shoot();
        g.step();
        taken(g.host, all, marks);
        CHECK(all == 0);
        endKillcam(*hostPlayer);
        int exitAll = 0, exitMarks = 0;
        for (int i = 0; i < 3; ++i) {
            g.step();
            taken(g.host, all, marks);
            exitAll += all, exitMarks += marks;
        }
        std::cout << "bullet impact (after the killcam): " << exitAll << " effect event(s), " << exitMarks << " mark-only\n";
        CHECK(exitAll == liveAll);
        CHECK(exitMarks == exitAll); // only marks: the effects were never shown, but nothing else is replayed twice
    }

    // A network spectator's killcam: another client's shots (a bot's) are sent as they were, the shots and script effects made while it ran
    // come at its end as seeds (marks only for the shots; each effect once, not again from the live events of its last moments).
    {
        const int bot = g.host.mpAddBot();
        Entity* botEnt = g.host.mpClientEntity(bot);
        CHECK(bot > 0 && botEnt);
        if (botEnt) {
            World view(vfs, kMap, true);
            view.mpStartRemote();
            netgame::RemoteView rv;
            int lastApplied = -1;
            int impacts = 0, impactMarks = 0, scriptFx = 0, scriptFxAged = 0, resets = 0;
            const auto pump = [&](int steps) {
                for (int i = 0; i < steps; ++i) {
                    g.step();
                    const net::ClientSnapshot* snap = g.client->latest();
                    if (snap && snap->valid && snap->serverTime != lastApplied) {
                        lastApplied = snap->serverTime;
                        view.frame();
                        view.mpSetRemotePlayers(netgame::RemoteView::players(*snap, *snap, 0.0f, a, g.client->configstrings));
                        rv.apply(view, *snap, g.client->configstrings, a, view.timeMs());
                    }
                    resets += view.takeFxReset();
                    for (const auto& fx : view.takeFxEvents()) {
                        const std::string p = lower(fx.path);
                        if (p.find("impacts") != std::string::npos) ++impacts, impactMarks += fx.marksOnly;
                        if (p.find("test_script_fx") != std::string::npos) ++scriptFx, scriptFxAged += fx.ageMs > 0;
                    }
                }
            };
            const game::Vec3 bo = origin(botEnt);
            const auto shootBot = [&] { (void)g.host.debugFireBulletFrom(*botEnt, {bo[0], bo[1], bo[2] + 20.0f}, {bo[0], bo[1], bo[2] - 400.0f}); };
            const auto reset = [&] { impacts = impactMarks = scriptFx = scriptFxAged = 0; };
            pump(4);
            reset();
            shootBot();
            pump(4);
            const int live = impacts;
            std::cout << "network spectator, a bot's shot: " << live << " effect event(s) live\n";
            CHECK(live >= 1);
            startKillcam(*alpha, *hostPlayer, 0.5f);
            reset();
            pump(10);
            std::cout << "network spectator, replayed in the killcam: " << impacts << " effect event(s)\n";
            CHECK(impacts == live);
            reset();
            shootBot(); // while it runs: not shown
            call(g.host, "playfx", {fxId, Value(game::Vec3{aEye[0], aEye[1], aEye[2] + 30.0f}), Value(game::Vec3{0, 0, 1})});
            pump(2);
            CHECK(impacts == 0);
            CHECK(scriptFx == 0);
            endKillcam(*alpha);
            pump(6);
            std::cout << "network spectator, after the killcam: " << impacts << " impact event(s), " << impactMarks << " mark-only; script effect " << scriptFx
                      << " time(s), " << scriptFxAged << " aged\n";
            CHECK(impacts == live && impactMarks == impacts); // the shot's marks only
            int logged = 0; // every script effect of the log once (the ones of the earlier scenes too), the new one among them
            for (const auto& e : g.host.mpArchive()->effects)
                logged += e.event.kind == game::ArchivedEvent::ScriptFx && e.event.owner < 0 && e.event.name.find("test_script_fx") != std::string::npos;
            std::cout << "  (" << logged << " in the effect log)\n";
            CHECK(scriptFx == logged && scriptFxAged == scriptFx); // once each, as seeds
            (void)resets;
        }
    }

    // Looped map effects: a network client plays them from their entities, and the killcam's start and end restart them.
    {
        const Value loopId = call(g.host, "loadfx", {Value("fx/props/test_loop_fx.efx")});
        call(g.host, "playloopedfx", {loopId, Value(5.0f), Value(game::Vec3{aEye[0], aEye[1], aEye[2] + 50.0f})});
        World view(vfs, kMap, true);
        view.mpStartRemote();
        netgame::RemoteView rv;
        int lastApplied = -1;
        int loops = 0, hostLoops = 0;
        const auto pump = [&](int steps) {
            for (int i = 0; i < steps; ++i) {
                g.step();
                for (const auto& fx : g.host.takeFxEvents()) hostLoops += fx.path.find("test_loop_fx") != std::string::npos;
                const net::ClientSnapshot* snap = g.client->latest();
                if (snap && snap->valid && snap->serverTime != lastApplied) {
                    lastApplied = snap->serverTime;
                    view.frame();
                    rv.apply(view, *snap, g.client->configstrings, a, view.timeMs());
                }
                (void)view.takeFxReset();
                for (const auto& fx : view.takeFxEvents()) loops += fx.path.find("test_loop_fx") != std::string::npos;
            }
        };
        pump(10);
        const int before = loops, hostBefore = hostLoops;
        CHECK(before == 1); // played at once, then every 5 s
        CHECK(hostBefore >= 1);
        startKillcam(*alpha, *hostPlayer, 1.0f);
        pump(6);
        CHECK(loops - before >= 1); // the killcam's start dropped the effects: the loop begins again at once
        const int mid = loops;
        endKillcam(*alpha);
        pump(6);
        CHECK(loops - mid >= 1); // and so does its end
        std::cout << "looped effects: " << before << " before the killcam, " << loops << " after (client); host " << hostLoops << "\n";
    }

    // An effect older than the 60 s of the frames is still there: the effect log keeps the explosions and script effects 400 s.
    {
        gBolted = false;
        gPath = "test_old_fx";
        const Value oldId = call(g.host, "loadfx", {Value("fx/props/test_old_fx.efx")});
        call(g.host, "playfx", {oldId, Value(game::Vec3{aEye[0], aEye[1], aEye[2] + 30.0f}), Value(game::Vec3{0, 0, 1})});
        for (int i = 0; i < 1500; ++i) g.step(); // 75 s: its frame is gone from the archive
        (void)g.host.takeFxEvents();
        startKillcam(*hostPlayer, *alpha, 1.0f);
        FxSeen seen;
        for (int i = 0; i < 4; ++i) {
            g.step();
            seen.take(g.host);
        }
        std::cout << "effect from 75 s before: " << seen.smoke.size() << " seed(s)\n";
        CHECK(seen.smoke.size() == 1);
        if (seen.smoke.size() == 1) CHECK(seen.smoke[0].age > 70000 && seen.smoke[0].age < 80000);
        endKillcam(*hostPlayer);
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
