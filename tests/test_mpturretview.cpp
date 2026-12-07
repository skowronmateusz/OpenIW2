// End to end over UDP (docs/spec/turrets.md "Multiplayer", docs/spec/net.md): a network client gets on the mp_carentan
// 30cal with the use button, its front end (RemoteView into a client World, the commands built by netgame::makeUserCmd
// as iw2view builds them) learns it is on the turret from the player state (eFlags 0x300 bits, viewLockMode,
// viewLockEntity), its prediction holds it behind the gun, the turret aim arrives in the turret's angles2, attack fires
// the turret and kills a second client in front of it with the turret weapon in the obituary, and a second use press
// gets it off. Run on a listen server (gunner = MP client 2) and on a dedicated-style server where the gunner is MP
// client 0, the client whose player state is the World's own. The turret stays drawn on the gunner's and another
// client's front end through all of it: its use, a kill, its release, the gunner dying on it, a client disconnecting
// on it and the intermission; a turret that comes back into the snapshots after being absent (a client that kept the
// level of the map before) is drawn again, and openiw2's hidden bit hides it. Needs IW2_MAIN.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <unistd.h>
#include <vector>

#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/server.h"
#include "net/netfields.h"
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
using game::Entity;
using game::World;
using script::Value;

constexpr const char* kMap = "mp_carentan";

int32_t getI(const std::vector<uint8_t>& b, size_t off) {
    int32_t v = 0;
    if (off + 4 <= b.size()) std::memcpy(&v, b.data() + off, 4);
    return v;
}

game::Vec3 origin(const Entity* e) { return e ? e->obj->get("origin").asVector() : game::Vec3{0, 0, 0}; }

struct Client {
    std::unique_ptr<net::GameClient> net;
    uint32_t buttons = 0;
    float forward = 0, pitch = 0, yaw = 0;
};

struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::vector<Client> clients;
    int64_t now = 1000;

    Game(fs::Vfs& vfs, bool listen) : host(vfs, kMap, true), game(nullptr, "", "", 7, 8), server(game, 5) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = kMap;
        if (!listen) host.mpSetDedicated(); // client 0 is a network client
        host.mpStart("dm");
        if (listen) { // a listen server's own player is MP client 0
            const int local = host.mpConnect("host");
            host.mpBegin(local);
            host.frame();
            host.mpAutoJoin(local);
        }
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
            if (c.net->state() >= net::ClientState::Primed)
            {  // c.pitch / c.yaw are the view; the command carries the view minus delta_angles (docs/spec/net.md section 10)
                const net::UserCmd v = netgame::makeUserCmd(int(now), c.buttons, c.forward, 0.0f, c.pitch, c.yaw, 0);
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

void run(fs::Vfs& vfs, bool listen) {
    const char* label = listen ? "listen" : "dedicated";
    Game g(vfs, listen);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int gunner = g.connect("gunner");
    const int victim = g.connect("victim");
    const int watcher = g.connect("watcher"); // stays out of the game (no team): another front end that sees the turret
    std::cout << label << ": gunner " << gunner << " victim " << victim << "\n";
    CHECK(gunner >= 0 && victim >= 0);
    if (gunner < 0 || victim < 0) return;
    CHECK(listen ? gunner > 0 : gunner == 0);
    g.host.mpAutoJoin(gunner);
    g.host.mpAutoJoin(victim);
    for (int i = 0; i < 40; ++i) g.frame();
    Entity* pg = g.host.mpClientEntity(gunner);
    Entity* pv = g.host.mpClientEntity(victim);
    CHECK(pg && pv && pg->obj->get("sessionstate").toString() == "playing");
    if (!pg || !pv) return;

    // The dm 30cal (weaponinfo 30cal_stand_mp), facing +y.
    Entity* t = nullptr;
    for (const auto& e : g.host.entities())
        if (e->turret && !e->obj->removed && e->turret->weapon == "30cal_stand_mp") t = e.get();
    CHECK(t != nullptr);
    if (!t) return;
    const game::Vec3 to = origin(t), ta = t->obj->get("angles").asVector();
    const float yawRad = ta[1] * float(M_PI) / 180.0f;
    const game::Vec3 fwd{std::cos(yawRad), std::sin(yawRad), 0};
    const game::Vec3 behind{to[0] - fwd[0] * 60.0f, to[1] - fwd[1] * 60.0f, to[2] - 22.0f};
    const game::Vec3 front{to[0] + fwd[0] * 110.0f, to[1] + fwd[1] * 110.0f, to[2] - 22.0f};

    // The gunner's front end.
    World view(vfs, kMap, true);
    view.mpStartRemote();
    netgame::RemoteView rv;
    Client& cg = g.clients[0];
    game::PlayerState predicted;
    netgame::PsFields psf;
    int flashes = 0;
    // The gunner's own gun flashes with the weapon's viewFlashEffect, another client's with worldFlashEffect (the fire event's
    // own flag, 0x4d7143..0x4d7197 -> 0x4d5c50; docs/spec/turrets.md "Multiplayer").
    std::string flashFx, ownFx;
    if (const auto* wd = view.weapon("30cal_stand_mp")) {
        if (const auto it = wd->find("worldflasheffect"); it != wd->end()) flashFx = it->second;
        if (const auto it = wd->find("viewflasheffect"); it != wd->end()) ownFx = it->second;
    }
    // The turret's sounds in the front end (the loop and its stop come from the server's entity state and events).
    struct Played { std::string alias; int handle; bool stopped = false; };
    std::vector<Played> played;
    view.playSound = [&](const std::string& alias, const game::Vec3*, float*, int) {
        played.push_back({alias, int(played.size()) + 1});
        return int(played.size());
    };
    view.stopSound = [&](int h) {
        if (h > 0 && size_t(h) <= played.size()) played[size_t(h - 1)].stopped = true;
    };
    auto count = [&](const std::string& alias) { return int(std::count_if(played.begin(), played.end(), [&](const Played& p) { return p.alias == alias; })); };
    auto looping = [&](const std::string& alias) {
        return std::any_of(played.begin(), played.end(), [&](const Played& p) { return p.alias == alias && !p.stopped; });
    };
    // The gunner hears the gun's loopFireSound / stopFireSound as everybody does; the player variants are single player's.
    std::string gunLoop, gunStop, plrLoop, plrStop;
    if (const auto* wd = view.weapon("30cal_stand_mp")) {
        if (const auto it = wd->find("loopfiresound"); it != wd->end()) gunLoop = it->second;
        if (const auto it = wd->find("stopfiresound"); it != wd->end()) gunStop = it->second;
        if (const auto it = wd->find("loopfiresoundplayer"); it != wd->end()) plrLoop = it->second;
        if (const auto it = wd->find("stopfiresoundplayer"); it != wd->end()) plrStop = it->second;
    }
    // The own turret's fire is predicted on the client's commands (docs/spec/net.md section 10 "Predicted turret
    // fire"); predict() alone is a frame whose snapshots have not come yet.
    netgame::PredictedTurret pt;
    // The gun is aimed by the view of the frame's command, as iw2view does it (World::mpAimRemoteTurret).
    float gunAim[2] = {0, 0};
    auto aimOfView = [&]() -> const float* {
        return view.playerTurretAnglesFor({cg.pitch, cg.yaw, 0}, gunAim[0], gunAim[1]) ? gunAim : nullptr;
    };
    auto predict = [&]() {
        if (const net::UserCmd* lc = cg.net->lastCommand())
            netgame::RemoteView::predictTurret(view, pt, lc->serverTime, (lc->buttons & 1) != 0, cg.net->latest(), aimOfView());
        view.frame();
        for (const auto& f : view.takeFxEvents())
            if (f.path == ownFx && f.tag == "tag_flash") ++flashes;
    };
    // The watcher's front end: the turret's loop and its stop come from the server's entity state and event ring.
    World wview(vfs, kMap, true);
    wview.mpStartRemote();
    netgame::RemoteView wrv;
    std::vector<Played> wplayed;
    wview.playSound = [&](const std::string& alias, const game::Vec3*, float*, int) {
        wplayed.push_back({alias, int(wplayed.size()) + 1});
        return int(wplayed.size());
    };
    wview.stopSound = [&](int h) {
        if (h > 0 && size_t(h) <= wplayed.size()) wplayed[size_t(h - 1)].stopped = true;
    };
    auto wcount = [&](const std::string& alias) { return int(std::count_if(wplayed.begin(), wplayed.end(), [&](const Played& p) { return p.alias == alias; })); };
    auto wlooping = [&](const std::string& alias) {
        return std::any_of(wplayed.begin(), wplayed.end(), [&](const Played& p) { return p.alias == alias && !p.stopped; });
    };
    std::string loopSnd, stopSnd;
    if (const auto* wd = view.weapon("30cal_stand_mp")) {
        if (const auto it = wd->find("loopfiresound"); it != wd->end()) loopSnd = it->second;
        if (const auto it = wd->find("stopfiresound"); it != wd->end()) stopSnd = it->second;
    }
    Client& cw = g.clients[2];
    int wflashes = 0;
    std::vector<net::ClientSnapshot> wsnaps, gsnaps; // the last few snapshots of the watcher and the gunner
    auto wframe = [&]() {
        wview.frame();
        for (const auto& f : wview.takeFxEvents())
            if (f.path == flashFx && f.tag == "tag_flash") ++wflashes;
    };
    auto showWatcher = [&]() {
        if (const net::ClientSnapshot* snap = cw.net->latest()) {
            wrv.apply(wview, *snap, cw.net->configstrings, watcher, wview.timeMs());
            wrv.turretEvents(wview, *snap, cw.net->configstrings);
            wframe();
            wsnaps.push_back(*snap);
            if (wsnaps.size() > 4) wsnaps.erase(wsnaps.begin());
        }
        if (const net::ClientSnapshot* snap = cg.net->latest()) {
            gsnaps.push_back(*snap);
            if (gsnaps.size() > 4) gsnaps.erase(gsnaps.begin());
        }
    };
    // The order of iw2view's frame: the snapshot, the turrets' events of it, then the frame's command on the own gun.
    // predictShots false: a client that predicts no shot of its gun, so the server's shot events are played as they come.
    auto show = [&](bool predictShots = true) {
        showWatcher();
        if (const net::ClientSnapshot* snap = cg.net->latest()) {
            rv.apply(view, *snap, cg.net->configstrings, gunner, view.timeMs());
            view.mpSetRemotePlayers(netgame::RemoteView::players(*snap, *snap, 1.0f, gunner)); // the other players, for the gun's traces
            rv.turretEvents(view, *snap, cg.net->configstrings, predictShots ? &pt : nullptr);
            if (const net::UserCmd* lc = cg.net->lastCommand())
                netgame::RemoteView::predictTurret(view, pt, lc->serverTime, predictShots && (lc->buttons & 1) != 0, cg.net->latest(), aimOfView());
            psf = netgame::readPs(snap->ps);
            predicted = netgame::predictPlayer(view.collision(), psf, cg.net->commandsAfter(psf.commandTime), &predicted);
            view.frame();
            for (const auto& f : view.takeFxEvents())
                if (f.path == ownFx && f.tag == "tag_flash") ++flashes;
        }
    };

    // Whether a front end draws its copy of the turret (docs/spec/net.md section 11).
    auto drawn = [&](World& w) {
        for (const auto& e : w.entities())
            if (e->turret && e->mapIndex == t->mapIndex && !e->obj->removed) return !e->obj->get("$hidden").truthy();
        return false;
    };
    const int turretWire = netgame::kFirstMapEntity + t->mapIndex - 1;

    pg->obj->set("origin", Value(behind));
    cg.yaw = ta[1];
    for (int i = 0; i < 20; ++i) {
        g.frame();
        show();
    }
    CHECK(!view.playerOnTurret());
    const int teleportBefore = psf.eFlags & 2;
    std::cout << label << ": use entity " << g.host.mpState().clients[size_t(gunner)].useEntity << " turret " << t->number << "\n";
    // F: on the turret on the server, and the front end follows from the player state.
    cg.buttons = game::Button::Activate;
    for (int i = 0; i < 2; ++i) g.frame();
    cg.buttons = 0;
    for (int i = 0; i < 10; ++i) {
        g.frame();
        show();
    }
    CHECK(g.host.mpClientOnTurret(gunner));
    std::cout << label << ": ps eFlags " << std::hex << psf.eFlags << std::dec << " viewLockMode " << psf.viewLockMode
              << " viewLockEntity " << psf.viewLockEntity << "\n";
    CHECK((psf.eFlags & 0x300) != 0);
    CHECK((psf.eFlags & 2) == teleportBefore); // getting on does not toggle the teleport bit (0x810c3de)
    CHECK(psf.viewLockMode == 1);
    CHECK(psf.viewLockEntity >= 64 && psf.viewLockEntity < 1022);
    CHECK(view.playerOnTurret());
    CHECK(view.playerTurretWeapon() == "30cal_stand_mp");
    CHECK(drawn(view) && drawn(wview));
    // The prediction keeps the server's place behind the gun, whatever the commands' move.
    cg.forward = 1.0f;
    for (int i = 0; i < 6; ++i) {
        g.frame();
        show();
    }
    const game::Vec3 held = origin(pg);
    CHECK(std::fabs(predicted.origin[0] - held[0]) < 0.5f && std::fabs(predicted.origin[1] - held[1]) < 0.5f);
    cg.forward = 0.0f;
    // Turning the view turns the turret; the front end's copy of it gets the aim from the snapshot.
    cg.yaw = ta[1] + 10.0f;
    Entity* vt = nullptr;
    for (const auto& e : view.entities())
        if (e->turret && e->mapIndex == t->mapIndex) vt = e.get();
    CHECK(vt != nullptr);
    for (int i = 0; i < 6; ++i) {
        g.frame();
        show();
    }
    std::cout << label << ": server turret yaw " << t->turret->yaw << " client " << (vt ? vt->turret->yaw : -999.0f) << "\n";
    CHECK(std::fabs(t->turret->yaw - 10.0f) < 0.5f);
    CHECK(vt && std::fabs(vt->turret->yaw - t->turret->yaw) < 0.5f);
    cg.yaw = ta[1];
    // Attack: the turret fires and kills the victim in front of it; the obituary names the turret weapon.
    const int flashes0 = flashes, shots0 = t->turret->fireCount;
    cg.buttons = game::Button::Attack;
    const size_t obits = g.host.mpState().obituaryLog.size();
    bool killed = false;
    bool lockFired = false;
    // The gun's eFlags 0x40 (a think that fired) reaches both clients; the watcher's gun plays the fire animation, the
    // gunner's own gun keeps the idle one (the patch 1.3 MP executable 0x4cc4e0..0x4cc509).
    Entity* wt = nullptr;
    for (const auto& e : wview.entities())
        if (e->turret && e->mapIndex == t->mapIndex) wt = e.get();
    CHECK(wt != nullptr);
    int firingFrames = 0, idleFrames = 0, gunnerBit = 0, watcherBit = 0, watcherAnim = 0, gunnerAnim = 0;
    for (int f = 0; f < 20 * 6 && !killed; ++f) {
        if (pv->obj->get("sessionstate").toString() == "playing") pv->obj->set("origin", Value(front));
        g.frame();
        show();
        (t->turret->firing ? firingFrames : idleFrames) += 1;
        if (vt && wt) {
            gunnerBit += vt->turret->firing;
            watcherBit += wt->turret->firing;
            gunnerAnim += view.turretDrawnFiring(*vt);
            watcherAnim += wview.turretDrawnFiring(*wt);
        }
        lockFired = lockFired || psf.viewLockMode == 2;
        const auto& log = g.host.mpState().obituaryLog;
        for (size_t i = obits; i < log.size(); ++i)
            if (log[i].victim == victim) {
                std::cout << label << ": kill weapon " << log[i].weapon << " attacker " << log[i].attacker << "\n";
                CHECK(log[i].attacker == gunner);
                CHECK(log[i].weapon == "30cal_stand_mp" || (log[i].modByte && log[i].mod == 8));
                killed = true;
            }
    }
    CHECK(killed);
    CHECK(lockFired);
    CHECK(drawn(view) && drawn(wview));
    // Every shot of the server is drawn once: predicted and matched by its event, not played a second time.
    std::cout << label << ": flashes " << flashes - flashes0 << " for " << t->turret->fireCount - shots0 << " server shots, "
              << pt.pending() << " predicted shots unmatched\n";
    CHECK(flashes - flashes0 == t->turret->fireCount - shots0);
    CHECK(pt.pending() <= 1);
    // The .30 cal fires every second server frame: the bit is on in the frames that fired only.
    std::cout << label << ": gun eFlags 0x40: server " << firingFrames << " frames on, " << idleFrames << " off; gunner's copy " << gunnerBit
              << ", watcher's copy " << watcherBit << "; fire animation wanted: watcher " << watcherAnim << ", gunner " << gunnerAnim << "\n";
    CHECK(firingFrames > 0 && idleFrames > 0 && std::abs(firingFrames - (t->turret->fireCount - shots0)) <= 1);
    CHECK(gunnerBit > 0 && watcherBit > 0 && watcherAnim == watcherBit && gunnerAnim == 0);
    // A stretch without snapshots while attack is held (a bursty path): the front end's world runs on, the fire loop
    // goes on and no stop sound plays; the loop is the gun's loopFireSound, not the player variant.
    // The drawn pair stepping back (a clock reset) and forward again replays no event: no flash, no stop sound, and
    // the gunner's predicted shots keep their matches.
    {
        CHECK(wsnaps.size() == 4 && gsnaps.size() == 4);
        const int wf0 = wflashes, f0 = flashes, pending0 = pt.pending(), wstops0 = wcount(stopSnd), stops0 = count(gunStop);
        if (wsnaps.size() == 4 && gsnaps.size() == 4) {
            wrv.turretEvents(wview, wsnaps[0], cw.net->configstrings);
            wrv.turretEvents(wview, wsnaps[3], cw.net->configstrings);
            wframe();
            rv.turretEvents(view, gsnaps[0], cg.net->configstrings, &pt);
            rv.turretEvents(view, gsnaps[3], cg.net->configstrings, &pt);
            view.frame();
            for (const auto& f : view.takeFxEvents())
                if (f.path == ownFx && f.tag == "tag_flash") ++flashes;
        }
        std::cout << label << ": a step back and forward: watcher flashes " << wflashes - wf0 << ", gunner flashes " << flashes - f0
                  << ", predicted shots unmatched " << pending0 << " -> " << pt.pending() << "\n";
        CHECK(wflashes == wf0 && flashes == f0 && pt.pending() == pending0);
        CHECK(wcount(stopSnd) == wstops0 && count(gunStop) == stops0);
    }
    const int stopsHeld = count(gunStop), wstopsHeld = wcount(stopSnd);
    const bool wloopFiring = wlooping(loopSnd);
    for (int i = 0; i < 6; ++i) {
        g.frame();
        view.frame();
        wframe();
    }
    for (int i = 0; i < 4; ++i) {
        g.frame();
        show();
    }
    std::cout << label << ": loop " << gunLoop << " playing " << looping(gunLoop) << ", stop sounds while held " << count(gunStop) - stopsHeld << "\n";
    CHECK(!gunLoop.empty() && !gunStop.empty());
    CHECK(looping(gunLoop));
    CHECK(count(gunStop) == stopsHeld);
    std::cout << label << ": watcher: loop " << loopSnd << " while firing " << wloopFiring << ", after the gap " << wlooping(loopSnd)
              << ", stop sounds while held " << wcount(stopSnd) - wstopsHeld << "\n";
    CHECK(!loopSnd.empty() && !stopSnd.empty() && loopSnd == gunLoop && stopSnd == gunStop);
    CHECK(!plrLoop.empty() && !plrStop.empty() && plrLoop != loopSnd && plrStop != stopSnd);
    CHECK(wloopFiring && wlooping(loopSnd));
    CHECK(wcount(stopSnd) == wstopsHeld);
    CHECK(wcount(plrLoop) == 0 && wcount(plrStop) == 0 && count(plrLoop) == 0 && count(plrStop) == 0);
    // Attack released: the server's stop sound event plays once and the loop ends.
    cg.buttons = 0;
    for (int i = 0; i < 8; ++i) {
        g.frame();
        show();
    }
    std::cout << label << ": after the release: stop sounds " << count(gunStop) - stopsHeld << ", loop playing " << looping(gunLoop) << "\n";
    CHECK(count(gunStop) == stopsHeld + 1);
    CHECK(!looping(gunLoop));
    CHECK(!t->turret->firing && vt && !vt->turret->firing && wt && !wt->turret->firing);
    std::cout << label << ": watcher after the release: stop sounds " << wcount(stopSnd) - wstopsHeld << ", loop playing " << wlooping(loopSnd) << "\n";
    CHECK(wcount(stopSnd) == wstopsHeld + 1);
    CHECK(!wlooping(loopSnd));
    // A press whose snapshots have not come yet: the predicted shot's flash and the fire loop start in that frame; the
    // server's shots that follow are matched, not drawn twice.
    {
        const int f0 = flashes, s0 = t->turret->fireCount;
        cg.buttons = game::Button::Attack;
        g.frame();
        predict();
        std::cout << label << ": press before its snapshot: " << flashes - f0 << " flash, loop " << looping(gunLoop) << "\n";
        CHECK(flashes - f0 == 1);
        CHECK(looping(gunLoop));
        for (int i = 0; i < 5; ++i) {
            g.frame();
            show();
        }
        cg.buttons = 0;
        for (int i = 0; i < 6; ++i) {
            g.frame();
            show();
        }
        std::cout << label << ": that burst: " << flashes - f0 << " flashes for " << t->turret->fireCount - s0 << " server shots\n";
        CHECK(flashes - f0 == t->turret->fireCount - s0);
        CHECK(!looping(gunLoop));
    }
    // A player state of pm_type 4 or more (the intermission's 5), or one that follows another client (a killcam of a
    // killer on a turret), predicts no turret shot and ends a predicted fire loop with its stop sound (PM_Weapon's
    // early-out; no prediction while following, docs/spec/turrets.md "Multiplayer").
    for (const bool followCase : {false, true}) {
        cg.buttons = game::Button::Attack;
        g.frame();
        predict(); // a shot predicted at once, the loop runs
        CHECK(looping(gunLoop));
        const int f0 = flashes, stops0 = count(gunStop);
        for (int i = 0; i < 4; ++i) {
            g.frame();
            net::ClientSnapshot blocked = *cg.net->latest();
            if (followCase) {
                const int32_t flags = getI(blocked.ps, 12) | 0x400000;
                std::memcpy(blocked.ps.data() + 12, &flags, 4);
            } else {
                netgame::PsFields f = netgame::readPs(blocked.ps);
                f.pmType = 5;
                netgame::writePs(blocked.ps, f);
            }
            if (const net::UserCmd* lc = cg.net->lastCommand()) netgame::RemoteView::predictTurret(view, pt, lc->serverTime, true, &blocked);
            view.frame();
            for (const auto& f : view.takeFxEvents())
                if (f.path == ownFx && f.tag == "tag_flash") ++flashes;
        }
        std::cout << label << (followCase ? ": following" : ": pm_type 5") << " on the turret: " << flashes - f0 << " predicted flashes, stop sounds "
                  << count(gunStop) - stops0 << ", loop " << looping(gunLoop) << "\n";
        CHECK(flashes == f0);
        CHECK(count(gunStop) == stops0 + 1);
        CHECK(!looping(gunLoop));
        CHECK(pt.pending() == 0);
        cg.buttons = 0;
        for (int i = 0; i < 10; ++i) {
            g.frame();
            show();
        }
    }
    // Firing while the view sweeps fast (16 degrees per game frame, 320 a second): every predicted shot and its tracer
    // leave along the view of the frame's command, from the gun as that view aims it, not along the aim of the newest
    // snapshot, which is the view of a round trip and a game frame ago (docs/spec/net.md section 10 "Predicted turret
    // fire").
    {
        cg.buttons = 0;
        cg.pitch = 0;
        cg.yaw = ta[1] - 24.0f;
        for (int i = 0; i < 6; ++i) {
            g.frame();
            show();
        }
        view.takeTracerEvents();
        wview.takeTracerEvents();
        float worstShot = 0, worstTracer = 0, worstStale = 0, worstStart = 0, worstWatched = 0;
        int sweepShots = 0, sweepTracers = 0, watchedTracers = 0;
        std::vector<float> views; // the gunner's view yaw of the last frames
        float step = 16.0f;
        cg.buttons = game::Button::Attack;
        for (int i = 0; i < 24; ++i) {
            if (std::fabs(cg.yaw + step - ta[1]) > 24.5f) step = -step;
            cg.yaw += step;
            const int before = view.stats.shots;
            const float snapshotYaw = t->turret->yaw; // the server's aim in the snapshot the client reads in this frame
            g.frame();
            show();
            const float yawRad = cg.yaw * 3.14159265f / 180.0f;
            const game::Vec3 fwd{std::cos(yawRad), std::sin(yawRad), 0};
            // The watcher: the tracers of the server's impact events run from his copy of the gun to the impact, along
            // the view the server shot with (one of the gunner's last frames), whatever aim his copy of the gun has.
            views.push_back(cg.yaw);
            if (views.size() > 4) views.erase(views.begin());
            for (const auto& tr : wview.takeTracerEvents()) {
                ++watchedTracers;
                const float along = std::atan2(tr.to[1] - tr.from[1], tr.to[0] - tr.from[0]) * 180.0f / 3.14159265f;
                float off = 360.0f;
                for (const float v : views) off = std::min(off, std::fabs(std::remainder(along - v, 360.0f)));
                worstWatched = std::max(worstWatched, off);
            }
            if (view.stats.shots != before) {
                ++sweepShots;
                const auto& shot = view.lastTurretShot();
                const game::Vec3 d{shot.end[0] - shot.start[0], shot.end[1] - shot.start[1], shot.end[2] - shot.start[2]};
                const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                const float c = len > 0 ? (d[0] * fwd[0] + d[1] * fwd[1]) / len : 0.0f;
                worstShot = std::max(worstShot, std::acos(std::min(1.0f, c)) * 180.0f / 3.14159265f);
                worstStale = std::max(worstStale, std::fabs(std::remainder(ta[1] + snapshotYaw - cg.yaw, 360.0f)));
                // The tracer of that shot: from the gun's tag_flash as the view aims it, along the view.
                game::Vec3 flash{};
                CHECK(view.playerTurretAnglesFor({cg.pitch, cg.yaw, 0}, gunAim[0], gunAim[1]) && vt && std::fabs(vt->turret->yaw - gunAim[1]) < 0.01f);
                CHECK(view.entityTagPosition(vt->number, "tag_flash", flash));
                for (const auto& tr : view.takeTracerEvents()) {
                    ++sweepTracers;
                    const float along = std::atan2(tr.to[1] - tr.from[1], tr.to[0] - tr.from[0]) * 180.0f / 3.14159265f;
                    worstTracer = std::max(worstTracer, std::fabs(std::remainder(along - cg.yaw, 360.0f)));
                    worstStart = std::max(worstStart, std::hypot(tr.from[0] - flash[0], tr.from[1] - flash[1], tr.from[2] - flash[2]));
                }
            }
        }
        std::cout << label << ": fast sweep: " << sweepShots << " predicted shots, off the view by up to " << worstShot << " degrees (the snapshot's aim was up to "
                  << worstStale << " behind); " << sweepTracers << " tracers, off the view by up to " << worstTracer << " degrees, their start "
                  << worstStart << " units from the gun's tag_flash; the watcher: " << watchedTracers << " tracers, off the gunner's view by up to "
                  << worstWatched << " degrees\n";
        CHECK(sweepShots >= 10 && sweepTracers >= 3);
        CHECK(worstStale > 10.0f);  // the sweep is fast enough to tell the two aims apart
        CHECK(worstShot < 3.0f);    // the weapon's spread only
        CHECK(worstTracer < 3.0f);
        CHECK(worstStart < 0.01f);
        CHECK(watchedTracers >= 3 && worstWatched < 3.0f);
        // A server shot of the own gun that no prediction stands for is played with the turrets' events of its snapshot,
        // before the frame's command: the gun still has the aim of the client's last frame (the snapshot does not put
        // its own, older aim back), and the shot is traced along that. A cycle of three game frames, one of them
        // with a client frame of another view between two snapshots.
        cg.buttons = 0;
        for (int i = 0; i < 10; ++i) {
            g.frame();
            show();
        }
        cg.buttons = game::Button::Attack;
        int unpredicted = 0, apart = 0;
        float worstUnpredicted = 0, aimedYaw = cg.yaw;
        const auto serverShot = [&](float yaw) {
            const float aimedBefore = aimedYaw;
            const float snapshotYaw = ta[1] + t->turret->yaw;
            const int before = view.stats.shots;
            cg.yaw = yaw;
            g.frame();
            show(false);
            aimedYaw = cg.yaw;
            if (view.stats.shots == before) return;
            ++unpredicted;
            if (std::fabs(std::remainder(snapshotYaw - aimedBefore, 360.0f)) > 10.0f) ++apart;
            const auto& shot = view.lastTurretShot();
            const float along = std::atan2(shot.end[1] - shot.start[1], shot.end[0] - shot.start[0]) * 180.0f / 3.14159265f;
            worstUnpredicted = std::max(worstUnpredicted, std::fabs(std::remainder(along - aimedBefore, 360.0f)));
        };
        for (int i = 0; i < 8; ++i) {
            serverShot(ta[1] - 20.0f);
            // A client frame without a snapshot: the view has moved on, the gun with it.
            cg.yaw = ta[1] + 12.0f;
            if (const net::UserCmd* lc = cg.net->lastCommand()) netgame::RemoteView::predictTurret(view, pt, lc->serverTime, false, cg.net->latest(), aimOfView());
            view.frame();
            for (const auto& f : view.takeFxEvents())
                if (f.path == ownFx && f.tag == "tag_flash") ++flashes;
            aimedYaw = cg.yaw;
            serverShot(ta[1] + 12.0f);
            serverShot(ta[1] + 12.0f);
        }
        std::cout << label << ": server shots of the own gun without a prediction: " << unpredicted << ", " << apart
                  << " of them with the snapshot's aim over 10 degrees from the client's; off the client's aim by up to " << worstUnpredicted << " degrees\n";
        CHECK(unpredicted >= 6 && apart >= 2);
        CHECK(worstUnpredicted < 3.0f);
        cg.buttons = 0;
        cg.yaw = ta[1];
        for (int i = 0; i < 10; ++i) {
            g.frame();
            show();
        }
    }
    // The front end plays the turret's shots (EV_FIRE_WEAPON_MG42 on the turret): the muzzle flash at tag_flash.
    std::cout << label << ": flashes " << flashes << " shots " << t->turret->fireCount << "\n";
    CHECK(!flashFx.empty() && !ownFx.empty() && ownFx != flashFx);
    CHECK(flashes > 0);
    CHECK(wflashes > 0); // the watcher saw the gun's worldFlashEffect
    // The bullets: the gunner's front end traces its own gun's shots (one per flash) and plays none of the server's world
    // hit events for them. A hit on a player is the server's alone (docs/spec/net.md section 13 "Bullet hit events"): the
    // traces draw no flesh impact where they meet the victim, and the gun's client-hit events (the rounds that killed the
    // victim) are the only events the gunner plays, a flesh impact each. The watcher traces nothing and shows the
    // server's hits, whose source entity is the turret.
    std::cout << label << ": gunner traced " << view.stats.shots << " shots (" << view.stats.predictedPlayerHits << " met a player), played "
              << view.stats.remoteBulletHits << " hit events, drew " << view.stats.fleshImpacts << " flesh impacts; watcher traced " << wview.stats.shots
              << ", played " << wview.stats.remoteBulletHits << " hit events for " << t->turret->fireCount << " server shots\n";
    CHECK(view.stats.shots == flashes);
    CHECK(view.stats.predictedPlayerHits > 0);
    CHECK(view.stats.remoteBulletHits > 0 && view.stats.remoteBulletHits == view.stats.fleshImpacts);
    CHECK(wview.stats.shots == 0 && wview.stats.remoteBulletHits > 0);
    // F again: off the turret, on the server and in the front end. The view was pitched on the gun; a player
    // state off the gun has the view the release set: level, with the yaw it had (docs/spec/turrets.md "Getting off: the
    // view"; the server sends it as delta angles).
    cg.buttons = 0;
    cg.pitch = 6.0f;
    for (int i = 0; i < 4; ++i) {
        g.frame();
        show();
    }
    CHECK((psf.eFlags & 0x300) != 0 && std::fabs(std::remainder(psf.viewangles[0] - 6.0f, 360.0f)) < 0.1f);
    cg.buttons = game::Button::Activate;
    const int teleportOn = psf.eFlags & 2;
    bool offSeen = false;
    float offPitch = 99.0f, offYaw = 0.0f;
    for (int i = 0; i < 12; ++i) {
        if (i == 2) cg.buttons = 0;
        g.frame();
        show();
        // The release happens in the game frame after the command; the next command gets the new delta angles. (This
        // harness then sends its fixed view minus the delta it was told, so later commands pitch the view again.)
        if ((psf.eFlags & 0x300) == 0 && std::fabs(std::remainder(psf.viewangles[0], 360.0f)) < std::fabs(std::remainder(offPitch, 360.0f)))
            offSeen = true, offPitch = psf.viewangles[0], offYaw = psf.viewangles[1];
    }
    std::cout << label << ": the view set off the gun: pitch " << offPitch << " yaw " << offYaw << " (the gunner's yaw " << cg.yaw << ")\n";
    CHECK(offSeen && std::fabs(std::remainder(offPitch, 360.0f)) < 0.1f && std::fabs(std::remainder(offYaw - cg.yaw, 360.0f)) < 0.5f);
    cg.pitch = 0.0f;
    CHECK(!g.host.mpClientOnTurret(gunner));
    CHECK(!t->turret->inUse);
    CHECK((psf.eFlags & 0x300) == 0 && psf.viewLockEntity == 1023);
    CHECK((psf.eFlags & 2) != teleportOn); // getting off toggles the teleport bit (0x810a775)
    CHECK(!view.playerOnTurret());
    std::cout << label << ": turret drawn after its use: gunner " << drawn(view) << " watcher " << drawn(wview) << "\n";
    CHECK(drawn(view) && drawn(wview));
    // A snapshot without the turret (a client that kept the level of the map before, where the gametype had deleted
    // it), then the snapshots with it again: hidden while absent, drawn again when it returns. The hidden bit of its
    // entity state hides it as it hides a script model.
    {
        net::ClientSnapshot absent = *cw.net->latest();
        CHECK(absent.entities.erase(turretWire) == 1);
        absent.messageNum = -1001; // a snapshot of its own: the view applies each message once
        wrv.apply(wview, absent, cw.net->configstrings, watcher, wview.timeMs());
        const bool hiddenWhileAbsent = !drawn(wview);
        g.frame();
        showWatcher();
        const bool drawnOnReturn = drawn(wview);
        net::ClientSnapshot flagged = *cw.net->latest();
        bool flagSet = false;
        if (auto it = flagged.entities.find(turretWire); it != flagged.entities.end() && it->second.size() >= 12) {
            const int32_t flags = getI(it->second, 8) | netgame::kEfHidden;
            std::memcpy(it->second.data() + 8, &flags, 4);
            flagSet = true;
        }
        flagged.messageNum = -1002;
        wrv.apply(wview, flagged, cw.net->configstrings, watcher, wview.timeMs());
        const bool hiddenByFlag = !drawn(wview);
        g.frame();
        showWatcher();
        std::cout << label << ": turret absent from a snapshot: hidden " << hiddenWhileAbsent << ", drawn on its return " << drawnOnReturn
                  << ", hidden by the hidden bit " << hiddenByFlag << ", drawn after it " << drawn(wview) << "\n";
        CHECK(hiddenWhileAbsent && drawnOnReturn && flagSet && hiddenByFlag && drawn(wview));
    }
    // The gunner dies on the gun: the turret is free, and drawn on both front ends through the death, the killcam and
    // after the respawn (use presses).
    {
        for (int i = 0; i < 4; ++i) {
            g.frame();
            show();
        }
        pg->obj->set("origin", Value(behind));
        cg.yaw = ta[1];
        // The use tests the gun after the command's move and needs the ground (lnxded 0x812110c -> 0x810c358): the client
        // put there lands first, as before the first use.
        for (int i = 0; i < 20; ++i) {
            g.frame();
            show();
        }
        cg.buttons = game::Button::Activate;
        for (int i = 0; i < 2; ++i) g.frame();
        cg.buttons = 0;
        for (int i = 0; i < 6; ++i) {
            g.frame();
            show();
        }
        CHECK(g.host.mpClientOnTurret(gunner) && view.playerOnTurret());
        g.host.vm().start("maps/mp/iw2test_turretview", "suicideof", {}, Value(pg->obj));
        int hiddenFrames = 0, frames = 0;
        bool dead = false, back = false;
        for (int i = 0; i < 400 && !back; ++i) {
            if (dead) cg.buttons = (i % 4) < 2 ? game::Button::Activate : 0u;
            g.frame();
            show();
            ++frames;
            if (!drawn(view) || !drawn(wview)) ++hiddenFrames;
            const Entity* p = g.host.mpClientEntity(gunner);
            dead = dead || !p || p->obj->get("sessionstate").toString() != "playing" || p->obj->get("health").asInt() <= 0;
            back = dead && p && p->obj->get("sessionstate").toString() == "playing" && p->obj->get("health").asInt() > 0;
        }
        cg.buttons = 0;
        for (int i = 0; i < 6; ++i) {
            g.frame();
            show();
        }
        std::cout << label << ": gunner died on the turret: dead " << dead << ", back " << back << ", frames with the turret hidden "
                  << hiddenFrames << " of " << frames << ", turret in use " << t->turret->inUse << "\n";
        CHECK(dead && back);
        CHECK(!g.host.mpClientOnTurret(gunner) && !t->turret->inUse && !view.playerOnTurret());
        CHECK(hiddenFrames == 0 && drawn(view) && drawn(wview));
        pg = g.host.mpClientEntity(gunner);
        CHECK(pg != nullptr);
        if (!pg) return;
    }
    // A client disconnects on the gun: the turret is free and stays drawn on the others' front ends.
    {
        pg->obj->set("origin", Value(front)); // the gunner leaves the place behind the gun
        Client& cv = g.clients[1];
        bool alive = false;
        for (int i = 0; i < 400 && !alive; ++i) {
            cv.buttons = (i % 4) < 2 ? game::Button::Activate : 0u;
            g.frame();
            show();
            const Entity* p = g.host.mpClientEntity(victim);
            alive = p && p->obj->get("sessionstate").toString() == "playing" && p->obj->get("health").asInt() > 0;
        }
        cv.buttons = 0;
        for (int i = 0; i < 4; ++i) {
            g.frame();
            show();
        }
        Entity* p = g.host.mpClientEntity(victim);
        CHECK(alive && p);
        if (!p) return;
        p->obj->set("origin", Value(behind));
        cv.yaw = ta[1];
        for (int i = 0; i < 20; ++i) { // he lands and the use search picks the turret from there
            g.frame();
            show();
        }
        cv.buttons = game::Button::Activate;
        for (int i = 0; i < 2; ++i) g.frame();
        cv.buttons = 0;
        for (int i = 0; i < 6; ++i) {
            g.frame();
            show();
        }
        const bool mounted = g.host.mpClientOnTurret(victim);
        cv.net->disconnect();
        int hiddenFrames = 0;
        for (int i = 0; i < 20; ++i) {
            g.frame();
            show();
            if (!drawn(view) || !drawn(wview)) ++hiddenFrames;
        }
        std::cout << label << ": a client disconnected on the turret: mounted " << mounted << ", turret in use " << t->turret->inUse
                  << ", frames with the turret hidden " << hiddenFrames << "\n";
        CHECK(mounted && !t->turret->inUse && hiddenFrames == 0);
    }
    // On the gun with attack held when the map ends (dm.gsc endMap -> spawnIntermission): the intermission spawn takes
    // the gunner off (docs/spec/turrets.md "Multiplayer"); his snapshot says so, the turret stops, the front end fires
    // nothing more.
    pg->obj->set("origin", Value(behind));
    cg.yaw = ta[1];
    for (int i = 0; i < 4; ++i) {
        g.frame();
        show();
    }
    cg.buttons = game::Button::Activate;
    for (int i = 0; i < 2; ++i) g.frame();
    cg.buttons = game::Button::Attack;
    for (int i = 0; i < 8; ++i) {
        g.frame();
        show();
    }
    CHECK(g.host.mpClientOnTurret(gunner) && view.playerOnTurret());
    g.host.vm().start("maps/mp/gametypes/dm", "endMap", {}, Value(g.host.vm().level()));
    for (int i = 0; i < 6; ++i) {
        g.frame();
        show();
    }
    const int endFlashes = flashes, endShots = t->turret->fireCount;
    for (int i = 0; i < 20; ++i) {
        g.frame();
        show();
    }
    std::cout << label << ": intermission with attack held: pm_type " << psf.pmType << ", eFlags 0x" << std::hex << psf.eFlags << std::dec
              << ", lock entity " << psf.viewLockEntity << ", " << flashes - endFlashes << " flashes, " << t->turret->fireCount - endShots << " shots\n";
    CHECK(pg->obj->get("sessionstate").toString() == "intermission");
    CHECK(psf.pmType == 5 && (psf.eFlags & 0x300) == 0 && psf.viewLockEntity == 1023);
    CHECK(!g.host.mpClientOnTurret(gunner) && !t->turret->inUse && !view.playerOnTurret());
    CHECK(flashes == endFlashes && t->turret->fireCount == endShots);
    CHECK(!looping(gunLoop));
    CHECK(drawn(view) && drawn(wview));
    CHECK(g.host.vm().errors().empty());
}

} // namespace

int main() {
    // Intermission (pm_type 5, docs/spec/mp-spectate.md "Intermission"): the view input is ignored and a network client takes
    // the server's view angles from the player state; other movement types keep the client's own look.
    {
        CHECK(netgame::viewInputIgnored(5));
        for (int t : {0, 1, 2, 3, 4, 6, 7}) CHECK(!netgame::viewInputIgnored(t));
        netgame::PsFields f;
        f.pmType = 5;
        f.viewangles[0] = 10.0f, f.viewangles[1] = 135.0f;
        std::vector<uint8_t> ps(size_t(net::kPlayerStateSize), 0);
        netgame::writePs(ps, f);
        const netgame::PsFields r = netgame::readPs(ps);
        CHECK(netgame::viewInputIgnored(r.pmType) && r.viewangles[0] == 10.0f && r.viewangles[1] == 135.0f);
    }
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "IW2_MAIN not set, skipped\n";
        return 0;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    // A small script for the gunner's death on the gun (written to a per-process temporary directory).
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("iw2test_mpturretview_" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir / "maps/mp");
    std::ofstream(dir / "maps/mp/iw2test_turretview.gsc") << "suicideof() { self suicide(); }\n";
    vfs.mountDirectory(dir.string());
    run(vfs, true);
    run(vfs, false);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    if (failures) std::cerr << failures << " failure(s)\n";
    return failures ? 1 : 0;
}
