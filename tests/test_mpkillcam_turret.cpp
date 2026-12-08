// End to end, headless (docs/spec/mp-hud.md "Turrets in the killcam"): a map turret in the killcam. The killcam shows the turret
// as the shown frame had it: its shots (muzzle flash, fire loop and stop sound) when the followed gunner fired it then, and no
// fire at all when the turret stood idle then (a player walking past it), whatever the live turret does meanwhile. Both for the
// local client (the listen server's host) and for a network client. Needs IW2_MAIN.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <span>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/server.h"
#include "netgame/netcombat.h"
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

game::Vec3 origin(const Entity* e) { return e ? e->obj->get("origin").asVector() : game::Vec3{0, 0, 0}; }
int getI(const std::vector<uint8_t>& b, size_t off) {
    int32_t v = 0;
    if (off + 4 <= b.size()) std::memcpy(&v, b.data() + off, 4);
    return v;
}
Value call(World& w, const std::string& fn, std::vector<Value> args, Value self = Value()) {
    script::Thread t;
    script::CallContext c{w.vm(), t, self, std::span<Value>(args)};
    return w.vm().builtin(fn)(c);
}

struct Client {
    std::unique_ptr<net::GameClient> net;
    uint32_t buttons = 0;
    float yaw = 0;
};

struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::vector<Client> clients;
    int64_t now = 1000;

    Game(fs::Vfs& vfs) : host(vfs, kMap, true), game(nullptr, "", "", 7, 8), server(game, 5) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = kMap;
        host.mpStart("dm");
        const int local = host.mpConnect("host");
        host.mpBegin(local);
        host.frame();
        host.mpAutoJoin(local);
        game.setWorld(&host, kMap, "dm", 7);
        game.worldOwnedByHost = true;
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = kMap;
        server.info().gametype = "dm";
    }
    int connect(const std::string& name) {
        Client c;
        c.net = std::make_unique<net::GameClient>();
        c.net->name = name;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        c.net->connect(a, now);
        clients.push_back(std::move(c));
        for (int i = 0; i < 200 && clients.back().net->state() != net::ClientState::Active; ++i) frame();
        return clients.back().net->state() == net::ClientState::Active ? clients.back().net->clientNum : -1;
    }
    void frame() {
        for (Client& c : clients) {
            c.net->poll(now, 1);
            if (c.net->state() >= net::ClientState::Primed) {
                const net::UserCmd v = netgame::makeUserCmd(int(now), c.buttons, 0.0f, 0.0f, 0.0f, c.yaw, 0);
                const net::ClientSnapshot* ls = c.net->latest();
                c.net->sendCommand(ls ? netgame::viewCommand(v, ls->ps) : v, now);
            }
            (void)c.net->takeServerCommands();
        }
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
        now += 50;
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

// What a front end showed of the turret: flashes at its tag_flash, and the sounds of its weapon.
struct Seen {
    std::string flashFx, viewFx, loop, stop;
    int flashes = 0, viewFlashes = 0, loops = 0, stops = 0; // flashes: either effect; viewFlashes: the own turret's (viewFlashEffect)
    std::vector<int> live; // handles of the started loops not stopped yet
    std::map<int, std::string> open; // every voice started and not stopped (the fake mixer never lets one finish)
    int opened(int from, int to) const { // voices of the handles [from, to) still open
        int n = 0;
        for (const auto& [h, a] : open) n += h >= from && h < to;
        return n;
    }
    int nextHandle = 1;
    void attach(World& w) {
        w.playSound = [this](const std::string& alias, const game::Vec3*, float*, int) {
            if (alias == loop) {
                ++loops;
                live.push_back(nextHandle);
            }
            if (alias == stop) ++stops;
            open[nextHandle] = alias;
            return nextHandle++;
        };
        w.stopSound = [this](int h) {
            live.erase(std::remove(live.begin(), live.end(), h), live.end());
            open.erase(h);
        };
    }
    void drain(World& w) {
        for (const auto& f : w.takeFxEvents())
            if ((f.path == flashFx || f.path == viewFx) && f.tag == "tag_flash") ++flashes, viewFlashes += f.path == viewFx;
    }
};

void run(fs::Vfs& vfs) {
    Game g(vfs);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int gunner = g.connect("gunner");
    const int viewer = g.connect("viewer");
    CHECK(gunner > 0 && viewer > 0);
    if (gunner <= 0 || viewer <= 0) return;
    g.host.mpAutoJoin(gunner);
    g.host.mpAutoJoin(viewer);
    for (int i = 0; i < 40; ++i) g.frame();
    call(g.host, "setarchive", {Value(true)});
    Entity* pg = g.host.mpClientEntity(gunner);
    Entity* pv = g.host.mpClientEntity(viewer);
    Entity* hostPlayer = g.host.player();
    CHECK(pg && pv && hostPlayer);
    if (!pg || !pv || !hostPlayer) return;
    Entity* t = nullptr;
    for (const auto& e : g.host.entities())
        if (e->turret && !e->obj->removed && e->turret->weapon == "30cal_stand_mp") t = e.get();
    CHECK(t != nullptr);
    if (!t) return;
    const game::Vec3 to = origin(t), ta = t->obj->get("angles").asVector();
    const float yawRad = ta[1] * float(M_PI) / 180.0f;
    const game::Vec3 fwd{std::cos(yawRad), std::sin(yawRad), 0};
    const game::Vec3 behind{to[0] - fwd[0] * 60.0f, to[1] - fwd[1] * 60.0f, to[2] - 22.0f};
    const game::Vec3 side{to[0] - fwd[1] * 90.0f, to[1] + fwd[0] * 90.0f, to[2] - 22.0f}; // walking past the turret

    // The host's own view of the turret and the network viewer's front end.
    Seen hs, vs;
    for (Seen* s : {&hs, &vs}) {
        if (const auto* wd = g.host.weapon("30cal_stand_mp")) {
            if (const auto it = wd->find("worldflasheffect"); it != wd->end()) s->flashFx = it->second;
            if (const auto it = wd->find("viewflasheffect"); it != wd->end()) s->viewFx = it->second;
            if (const auto it = wd->find("loopfiresound"); it != wd->end()) s->loop = it->second;
            if (const auto it = wd->find("stopfiresound"); it != wd->end()) s->stop = it->second;
        }
    }
    CHECK(!hs.flashFx.empty() && !hs.loop.empty() && !hs.stop.empty());
    hs.attach(g.host);
    World view(vfs, kMap, true);
    view.mpStartRemote();
    vs.attach(view);
    netgame::RemoteView rv;
    Client& cg = g.clients[0];
    Client& cv = g.clients[1];
    cv.yaw = 0;
    auto step = [&]() {
        g.frame();
        hs.drain(g.host);
        if (const net::ClientSnapshot* s = cv.net->latest(); s && s->valid) {
            rv.apply(view, *s, cv.net->configstrings, viewer, view.timeMs());
            rv.turretEvents(view, *s, cv.net->configstrings);
            view.frame();
            vs.drain(view);
        }
    };
    // Phase A: the gunner walks past the idle turret.
    cg.yaw = ta[1];
    pg->obj->set("origin", Value(side));
    pv->obj->set("origin", Value(game::Vec3{side[0], side[1] + 400.0f, side[2]}));
    const int64_t aMs = g.host.timeMs();
    for (int i = 0; i < 30; ++i) {
        pg->obj->set("origin", Value(game::Vec3{side[0] + 40.0f * float(i % 2), side[1], side[2]}));
        step();
    }
    // Phase B: it gets on the turret and fires.
    pg->obj->set("origin", Value(behind));
    for (int i = 0; i < 3; ++i) step();
    cg.buttons = game::Button::Activate;
    for (int i = 0; i < 2; ++i) step();
    cg.buttons = 0;
    for (int i = 0; i < 10; ++i) step();
    CHECK(g.host.mpClientOnTurret(gunner));
    const int shots0 = t->turret->fireCount;
    const int64_t bMs = g.host.timeMs();
    cg.buttons = game::Button::Attack;
    for (int i = 0; i < 20; ++i) step();
    cg.buttons = 0;
    for (int i = 0; i < 4; ++i) step();
    const int shotsB = t->turret->fireCount - shots0;
    std::cout << "turret shots in the shown window: " << shotsB << "\n";
    CHECK(shotsB >= 5);
    // The gun's aim while it fired, and the eye of a player on it then: its tag_player (docs/spec/mp-spectate.md "The view
    // of a turret user").
    const float aimB[2] = {t->turret->pitch, t->turret->yaw};
    game::Vec3 eyeB{};
    CHECK(g.host.mpTurretEye(t->number, aimB, eyeB));
    // Phase C: idle again, the gun turned away from where it fired.
    cg.yaw = ta[1] + 20.0f;
    for (int i = 0; i < 30; ++i) step();
    {
        game::Vec3 eyeLive{};
        CHECK(g.host.mpTurretEye(t->number, nullptr, eyeLive));
        CHECK(std::hypot(eyeLive[0] - eyeB[0], eyeLive[1] - eyeB[1]) > 3.0f); // the live gun's tag_player is elsewhere
    }
    CHECK(hs.flashes >= shotsB); // the live shots were seen live
    CHECK(vs.flashes >= shotsB - 1);
    CHECK(!hs.viewFx.empty() && hs.viewFx != hs.flashFx && hs.viewFlashes == 0 && vs.viewFlashes == 0); // another client's gun: worldFlashEffect

    // --- A live follow starting is not a killcam (docs/spec/mp-hud.md "How the client knows it is in a killcam"): the
    // snapshot gets the follow bit with frameDeltaTime 0. The rings are the live ones still, so the turret's old shots are not
    // played again, and an event of the same snapshot on a player is not lost. ---
    if (const net::ClientSnapshot* s = cv.net->latest(); s && s->valid) {
        net::ClientSnapshot live = *s;
        ++live.messageNum;
        auto put = [](std::vector<uint8_t>& b, int at, int32_t v) { std::memcpy(b.data() + at, &v, 4); };
        auto get = [](const std::vector<uint8_t>& b, int at) {
            int32_t v = 0;
            std::memcpy(&v, b.data() + at, 4);
            return v;
        };
        put(live.ps, 12, get(live.ps, 12) | netgame::kPmfFollow);
        int players = 0;
        for (auto& [number, es] : live.entities)
            if ((get(es, 4) & 0xff) == netgame::kEtPlayer && (get(es, 144) & 0xff) == gunner) {
                const int seq = get(es, 164) & 0xff;
                put(es, 168 + 4 * (seq & 3), netgame::kEvFireWeapon);
                put(es, 164, (seq + 1) & 0xff);
                ++players;
            }
        view.mpSetRemotePlayers(netgame::RemoteView::players(*s, *s, 1.0f, viewer, cv.net->configstrings)); // the puppets
        view.frame();
        netgame::RemoteView follow = rv; // it has seen the turret's live ring
        follow.playerEvents(view, *s, cv.net->configstrings, viewer); // and the players'
        vs.flashes = 0;
        follow.turretEvents(view, live, cv.net->configstrings);
        view.frame();
        vs.drain(view);
        CHECK(vs.flashes == 0);
        const int voices = vs.nextHandle;
        follow.playerEvents(view, live, cv.net->configstrings, viewer);
        std::cout << "live follow start: " << vs.flashes << " old turret flashes, " << vs.nextHandle - voices << " voices of the gunner's shot\n";
        CHECK(players == 1);
        CHECK(vs.nextHandle > voices);
    }

    // --- Killcam X: the window of the shots, the turret idle now. Both the host and the network client see them. ---
    {
        const float delay = float(g.host.timeMs() - bMs + 100) * 0.001f;
        (void)g.host.takeFxEvents();
        hs.flashes = vs.flashes = hs.viewFlashes = vs.viewFlashes = hs.loops = vs.loops = hs.stops = vs.stops = 0;
        const int hostFrom = hs.nextHandle, viewerFrom = vs.nextHandle; // the voices of the replay start from here
        startKillcam(*pv, *pg, delay);
        startKillcam(*hostPlayer, *pg, delay);
        int hostIn = 0, viewerIn = 0, hostTurret = 0, viewerTurret = 0, hostTurretEnt = 0, viewerTurretEnt = 0;
        int hostEye = 0, viewerEye = 0;
        int replayFiring = 0, liveFiring = 0; // the gun's eFlags 0x40 in the viewer's copy (the shown frame's) and on the server now
        float bodyEyeOff = 0.0f;
        auto dist = [](const game::Vec3& a, const game::Vec3& b) { return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]); };
        for (int i = 0; i < 20 + 12 + 8; ++i) {
            step();
            hostIn += g.host.mpLocalInKillcam();
            const net::ClientSnapshot* s = cv.net->latest();
            viewerIn += s && s->valid && (getI(s->ps, 12) & netgame::kPmfFollow);
            // The shown frames of the shots had the gunner on the turret: the killcam view carries the turret use (the
            // turret's view, no view weapon), locally and in the followed player state the network client gets.
            if (const auto hv = g.host.mpKillcamView(1.0f); hv.active && i < 20) {
                hostTurret += hv.onTurret();
                hostTurretEnt += hv.turretEntity == t->number;
                // The camera is at the gun's tag_player as the gun pointed then, not at the body's origin plus view height.
                if (hv.onTurret()) {
                    hostEye += dist(g.host.mpKillcamViewOrigin(hv), eyeB) < 1.0f;
                    bodyEyeOff = std::max(bodyEyeOff, dist(hv.eye, eyeB));
                }
            }
            if (i < 20 && s && s->valid && (getI(s->ps, 12) & netgame::kPmfFollow)) {
                const auto nv = rv.killcamView(*s, *s, 1.0f, cv.net->configstrings, view.timeMs(), &view);
                viewerTurret += nv.active && nv.onTurret();
                if (nv.active && nv.onTurret()) viewerEye += dist(view.mpKillcamViewOrigin(nv), eyeB) < 1.0f;
                for (const auto& e : view.entities())
                    if (e->number == nv.turretEntity && e->turret && e->turret->weapon == "30cal_stand_mp") {
                        ++viewerTurretEnt;
                        replayFiring += e->turret->firing;
                    }
                liveFiring += t->turret->firing;
            }
        }
        // The replayed gun carries the fire bit of the frames it fired in (its fire animation), though it is idle now.
        std::cout << "killcam X gun eFlags 0x40: replayed in " << replayFiring << " snapshots, live in " << liveFiring << "\n";
        CHECK(replayFiring > 0 && liveFiring == 0);
        std::cout << "killcam X turret use: host " << hostTurret << "/" << hostTurretEnt << ", network " << viewerTurret << "/" << viewerTurretEnt << "\n";
        CHECK(hostTurret >= 15 && hostTurretEnt == hostTurret);
        CHECK(viewerTurret >= 15 && viewerTurretEnt == viewerTurret);
        std::cout << "killcam X view origin at the gun's tag_player: host " << hostEye << "/" << hostTurret << ", network " << viewerEye << "/"
                  << viewerTurret << "; the body's origin plus view height is " << bodyEyeOff << " away\n";
        CHECK(hostEye == hostTurret);
        CHECK(viewerEye == viewerTurret); // from the followed view's angles, whatever the client's own copy of the gun does between the snapshots
        CHECK(bodyEyeOff > 5.0f);
        std::cout << "killcam X (turret fired then, idle now): host " << hostIn << " frames, " << hs.flashes << " flashes, " << hs.loops
                  << " loops, " << hs.stops << " stops; network " << viewerIn << " snapshots, " << vs.flashes << " flashes, " << vs.loops
                  << " loops, " << vs.stops << " stops\n";
        CHECK(hostIn > 20 && viewerIn > 20);
        CHECK(hs.flashes == shotsB);
        CHECK(vs.flashes == shotsB);
        // The shown player state is the gunner's, so his gun flashes as the own turret (viewFlashEffect, 0x4d7143..0x4d7197).
        CHECK(hs.viewFlashes == shotsB && vs.viewFlashes == shotsB);
        CHECK(hs.loops >= 1 && vs.loops >= 1);
        CHECK(hs.stops == 1 && vs.stops == 1);
        CHECK(hs.live.empty() && vs.live.empty()); // the loops ended with the frames
        // The turret's shot sounds of the replayed frames sound until the killcam ends, and not after it.
        const int hostTo = hs.nextHandle, viewerTo = vs.nextHandle;
        CHECK(hs.opened(hostFrom, hostTo) >= 5 && vs.opened(viewerFrom, viewerTo) >= 5);
        endKillcam(*pv);
        endKillcam(*hostPlayer);
        for (int i = 0; i < 10; ++i) step();
        CHECK(hs.opened(hostFrom, hostTo) == 0 && vs.opened(viewerFrom, viewerTo) == 0);
        hs.live.clear();
        vs.live.clear();
    }

    // --- Killcam Y: the window of the walk past the idle turret, while the live gunner fires it. Nothing of the live fire shows. ---
    {
        const float delay = float(g.host.timeMs() - aMs + 100) * 0.001f;
        (void)g.host.takeFxEvents();
        hs.flashes = vs.flashes = hs.viewFlashes = vs.viewFlashes = hs.loops = vs.loops = hs.stops = vs.stops = 0;
        const int liveShots0 = t->turret->fireCount;
        cg.buttons = game::Button::Attack;
        startKillcam(*pv, *pg, delay);
        startKillcam(*hostPlayer, *pg, delay);
        int hostIn = 0, viewerIn = 0, turretShown = 0, replayFiringY = 0, liveFiringY = 0;
        for (int i = 0; i < 22; ++i) {
            step();
            if (const net::ClientSnapshot* ks = cv.net->latest(); i < 18 && ks && ks->valid && (getI(ks->ps, 12) & netgame::kPmfFollow)) {
                for (const auto& e : view.entities())
                    if (e->turret && e->mapIndex == t->mapIndex) replayFiringY += e->turret->firing;
                liveFiringY += t->turret->firing;
            }
            hostIn += g.host.mpLocalInKillcam();
            const net::ClientSnapshot* s = cv.net->latest();
            viewerIn += s && s->valid && (getI(s->ps, 12) & netgame::kPmfFollow);
            // Walking past the turret then: the hand weapon's view, not the turret's, although the live gunner is on it.
            if (const auto hv = g.host.mpKillcamView(1.0f); hv.active && i < 18) {
                turretShown += hv.onTurret();
                CHECK(g.host.mpKillcamViewOrigin(hv) == hv.eye); // off a turret: the body's eye
            }
            if (i < 18 && s && s->valid && (getI(s->ps, 12) & netgame::kPmfFollow))
                turretShown += rv.killcamView(*s, *s, 1.0f, cv.net->configstrings, view.timeMs(), &view).onTurret();
        }
        CHECK(turretShown == 0);
        CHECK(replayFiringY == 0 && liveFiringY > 0); // idle in the shown frames, firing now: no fire animation in the replay
        const int liveShots = t->turret->fireCount - liveShots0;
        std::cout << "killcam Y (turret idle then, " << liveShots << " live shots): host " << hostIn << " frames, " << hs.flashes
                  << " flashes, " << hs.loops << " loops; network " << viewerIn << " snapshots, " << vs.flashes << " flashes, " << vs.loops
                  << " loops, " << vs.stops << " stops\n";
        CHECK(liveShots >= 10);
        CHECK(hostIn >= 20 && viewerIn >= 20);
        CHECK(hs.flashes == 0 && vs.flashes == 0);
        CHECK(hs.loops == 0 && vs.loops == 0);
        CHECK(hs.stops == 0 && vs.stops == 0);
        CHECK(hs.live.empty() && vs.live.empty());
        endKillcam(*pv);
        endKillcam(*hostPlayer);
        // Out of the killcam the live turret is heard again: its loop (still firing) starts for the host, the viewer sees the shots.
        for (int i = 0; i < 10; ++i) step();
        std::cout << "after the killcam: host " << hs.flashes << " flashes, " << hs.loops << " loops; network " << vs.flashes << " flashes, "
                  << vs.loops << " loops\n";
        CHECK(hs.flashes >= 4 && vs.flashes >= 4);
        CHECK(hs.loops >= 1 && vs.loops >= 1);
        CHECK(!hs.live.empty() && !vs.live.empty()); // the live loop that starts after the killcam sounds on
        cg.buttons = 0;
    }

    // --- Killcam Z: the gunner turns the gun steadily without firing, then fires while it turns on. Between two archived
    // frames the drawn gun turns with the view: the camera stays at the drawn gun's tag_player and the barrel keeps its
    // place in the picture; nothing of the picture moves in steps of a server frame. ---
    {
        for (int i = 0; i < 10; ++i) step();
        CHECK(g.host.mpClientOnTurret(gunner));
        const int64_t zMs = g.host.timeMs();
        // The gunner's own snapshots (its own turret view): viewLockMode 1 on the gun, 2 only in a frame its turret fired.
        int ownIdleLock2 = 0, ownFireLock2 = 0, ownLock1 = 0;
        int liveOk = 0, liveIdleJitter = 0, liveFireJitter = 0;
        auto ownLock = [&]() {
            const net::ClientSnapshot* sn = cg.net->latest();
            return sn && sn->valid && (getI(sn->ps, 160) & 0x300) ? getI(sn->ps, 1424) : 0;
        };
        for (int i = 0; i < 30; ++i) { // turning, no fire
            cg.yaw = ta[1] + 20.0f - float(i);
            step();
            ownIdleLock2 += ownLock() == 2;
            ownLock1 += ownLock() == 1;
            // The live follow view of the host (a spectator following the gunner): the same turret view from the angles
            // the camera has; no jitter while the gunner does not fire.
            const auto lv = g.host.mpClientTurretView(gunner, {3.0f, cg.yaw, 0.0f});
            game::Vec3 at{};
            const float want[2] = {std::remainder(3.0f - ta[0], 360.0f), std::remainder(cg.yaw - ta[1], 360.0f)};
            liveOk += lv.valid && lv.turretEntity == t->number && std::fabs(lv.aim[0] - want[0]) < 0.001f && std::fabs(lv.aim[1] - want[1]) < 0.001f &&
                      g.host.mpTurretEye(t->number, want, at) && at == lv.origin;
            liveIdleJitter += lv.firing;
        }
        CHECK(liveOk == 30 && liveIdleJitter == 0);
        CHECK(!g.host.mpClientTurretView(viewer, {0, 0, 0}).valid); // not on a turret
        const int shotsZ0 = t->turret->fireCount;
        cg.buttons = game::Button::Attack;
        for (int i = 0; i < 16; ++i) { // turning on, firing
            const int f0 = t->turret->fireCount;
            cg.yaw = ta[1] - 10.0f - float(i);
            step();
            ownFireLock2 += ownLock() == 2;
            const bool fired = t->turret->fireCount != f0;
            liveFireJitter += g.host.mpClientTurretView(gunner, {0.0f, cg.yaw, 0.0f}).firing == fired;
        }
        CHECK(liveFireJitter == 16); // the live follow view jitters in the frames the turret fired, and only then
        cg.buttons = 0;
        for (int i = 0; i < 6; ++i) {
            step();
            if (i >= 3) ownIdleLock2 += ownLock() == 2;
        }
        std::cout << "the gunner's own snapshots: viewLockMode 2 in " << ownFireLock2 << " of 16 firing frames, in " << ownIdleLock2
                  << " frames without fire; 1 in " << ownLock1 << " of 30\n";
        CHECK(ownLock1 >= 29 && ownIdleLock2 == 0);
        CHECK(ownFireLock2 >= 5);
        const int shotsZ = t->turret->fireCount - shotsZ0;
        CHECK(shotsZ >= 5);
        const float delay = float(g.host.timeMs() - zMs + 100) * 0.001f;
        (void)g.host.takeFxEvents();
        (void)g.host.takeShakeEvents();
        (void)view.takeShakeEvents();
        hs.flashes = vs.flashes = 0;
        startKillcam(*pv, *pg, delay);
        startKillcam(*hostPlayer, *pg, delay);
        auto dist = [](const game::Vec3& a, const game::Vec3& b) { return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]); };
        // Host: every rendered sample (four per server frame).
        int samples = 0, rigid = 0, turning = 0, smooth = 0;
        float lastAim = 0.0f, maxStep = 0.0f, minStep = 1e9f;
        bool haveLast = false;
        // Per shown server frame: the turret's shots replayed with it, the screen shakes they start, the jitter flag.
        int idleFrames = 0, idleShakes = 0, idleJitter = 0, fireShakes = 0, fireJitter = 0, jitterNoShot = 0;
        int nIdle = 0, nIdleShakes = 0, nIdleJitter = 0, nFireShakes = 0, nFireJitter = 0, nRigid = 0, nSamples = 0;
        float vertJ = 0.0f, horizJ = 0.0f;
        for (int i = 0; i < 56; ++i) {
            const int hf0 = hs.flashes;
            step();
            const int hostShots = hs.flashes - hf0;
            const int hostShakes = int(g.host.takeShakeEvents().size());
            const int netShakes = int(view.takeShakeEvents().size());
            bool hostFiring = false;
            for (const float frac : {0.25f, 0.5f, 0.75f, 1.0f}) {
                const auto hv = g.host.mpKillcamView(frac);
                if (!hv.active || !hv.onTurret()) continue;
                const auto tv = g.host.mpKillcamTurretView(hv);
                CHECK(tv.valid && tv.turretEntity == t->number);
                if (!tv.valid) continue;
                ++samples;
                // The gun is aimed by the shown view: its yaw is the view's, and the camera sits on its tag_player.
                game::Vec3 at{};
                const bool ok = g.host.mpTurretEye(t->number, tv.aim, at);
                rigid += ok && std::fabs(std::remainder(ta[1] + tv.aim[1] - hv.angles[1], 360.0f)) < 0.01f &&
                         std::fabs(std::remainder(ta[0] + tv.aim[0] - hv.angles[0], 360.0f)) < 0.01f && dist(at, g.host.mpKillcamViewOrigin(hv)) < 0.01f;
                if (haveLast && i >= 4 && i < 26) { // the gunner turns 1 degree per server frame here, without firing
                    const float d = std::fabs(std::remainder(tv.aim[1] - lastAim, 360.0f));
                    ++turning;
                    smooth += d > 0.15f && d < 0.35f; // a quarter of it in every rendered sample
                    maxStep = std::max(maxStep, d);
                    minStep = std::min(minStep, d);
                }
                lastAim = tv.aim[1];
                haveLast = true;
                hostFiring = hostFiring || tv.firing;
                vertJ = tv.vertJitter, horizJ = tv.horizJitter;
            }
            if (i >= 2 && i < 26) {
                ++idleFrames;
                idleShakes += hostShakes;
                idleJitter += hostFiring;
            } else {
                fireShakes += hostShakes;
                fireJitter += hostFiring;
            }
            jitterNoShot += hostFiring && hostShots == 0;
            const net::ClientSnapshot* sn = cv.net->latest();
            if (sn && sn->valid && (getI(sn->ps, 12) & netgame::kPmfFollow)) {
                const auto nv = rv.killcamView(*sn, *sn, 1.0f, cv.net->configstrings, view.timeMs(), &view);
                if (nv.active && nv.onTurret()) {
                    const auto tv = view.mpKillcamTurretView(nv);
                    ++nSamples;
                    nRigid += tv.valid && std::fabs(std::remainder(ta[1] + tv.aim[1] - nv.angles[1], 360.0f)) < 0.01f &&
                              dist(tv.origin, view.mpKillcamViewOrigin(nv)) < 0.01f;
                    if (i >= 4 && i < 24) ++nIdle, nIdleShakes += netShakes, nIdleJitter += tv.valid && tv.firing;
                    else nFireShakes += netShakes, nFireJitter += tv.valid && tv.firing;
                }
            }
        }
        std::cout << "killcam Z (the gun turned, then fired " << shotsZ << " shots): host " << rigid << "/" << samples
                  << " rendered samples with the gun aimed by the view, " << smooth << "/" << turning << " turning steps even (" << minStep << " .. "
                  << maxStep << " degrees); not firing: " << idleFrames << " frames, " << idleShakes << " shakes, " << idleJitter
                  << " with jitter; firing: " << fireShakes << " shakes, " << fireJitter << " frames with jitter (" << vertJ << " / " << horizJ
                  << " degrees), " << jitterNoShot << " of them without a shot\n";
        std::cout << "killcam Z network: " << nRigid << "/" << nSamples << " snapshots with the gun aimed by the view; not firing: " << nIdle
                  << " snapshots, " << nIdleShakes << " shakes, " << nIdleJitter << " with jitter; firing: " << nFireShakes << " shakes, "
                  << nFireJitter << " with jitter\n";
        CHECK(samples >= 180 && rigid == samples);
        CHECK(turning >= 80 && smooth == turning);
        CHECK(idleFrames == 24 && idleShakes == 0 && idleJitter == 0); // nothing shakes while the shown gunner does not fire
        CHECK(fireShakes == shotsZ);                                    // one screen shake per shown shot
        CHECK(fireJitter >= shotsZ - 1 && jitterNoShot == 0);           // the jitter flag on the frames of the shots only
        CHECK(vertJ > 0.0f || horizJ > 0.0f);
        CHECK(nSamples >= 40 && nRigid == nSamples);
        CHECK(nIdle >= 15 && nIdleShakes == 0 && nIdleJitter == 0);
        CHECK(nFireShakes >= shotsZ - 1 && nFireShakes <= shotsZ);
        CHECK(nFireJitter >= shotsZ - 2 && nFireJitter <= shotsZ + 1);
        endKillcam(*pv);
        endKillcam(*hostPlayer);
        for (int i = 0; i < 10; ++i) step();
    }
    cg.net->disconnect();
    cv.net->disconnect();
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
    std::cout << (failures ? "mpkillcam_turret_e2e: FAILED\n" : "mpkillcam_turret_e2e: ok\n");
    return failures ? 1 : 0;
}
