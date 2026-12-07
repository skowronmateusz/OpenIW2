// End to end, headless (docs/spec/net.md section 13): network players fight on a listen server. Two network clients
// and bots on mp_toujane (dm): a client shoots a bot dead with its usercmd buttons, a bot kills the other client, that
// client respawns with the use button and gets a weapon again; the other client sees the shooter's fire events in its
// snapshots. Then sd: a network client plants the bomb by holding use in a bomb zone, and a round restart (map_restart)
// keeps both clients connected and fighting. Then the own shots of a client run as iw2view runs one (docs/spec/net.md
// section 13 "Shot direction and spread" and "Bullet hit events"): the predicted bullet is the server's through a whole
// magazine, a flesh impact of an own shot shows only with the hit marker, and the killcam of its kill marks the view
// kick in the recorded angles. Needs IW2_MAIN. An argument (dm, sd, hints, shots) runs that part alone.
#include <map>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <functional>
#include <array>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <span>
#include <set>
#include <vector>

#include "assets/xanim.h"
#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/mpkillcam.h"
#include "game/playerweapon.h"
#include "game/pmove.h"
#include "game/viewweapon.h"
#include "game/healthoverlay.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/oob.h"
#include "net/server.h"
#include "netgame/netcombat.h"
#include "netgame/netmove.h"
#include "netgame/netshot.h"
#include "netgame/remoteview.h"
#include "netgame/spreadcheck.h"
#include "netgame/weaponselect.h"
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

std::string field(Entity* e, const char* f) { return e ? e->obj->get(f).toString() : std::string("<null>"); }
float health(Entity* e) {
    const Value v = e ? e->obj->get("health") : Value();
    return v.isNumber() ? v.asFloat() : -1;
}
game::Vec3 origin(Entity* e) { return e ? e->obj->get("origin").asVector() : game::Vec3{0, 0, 0}; }

int32_t angleShort(float deg) { return int32_t(std::lround(deg * 65536.0f / 360.0f)) & 0xffff; }

std::pair<int, std::string> hintOf(const net::GameClient& c);

// A listen server (host player 0 and its World) with network clients.
struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::vector<std::unique_ptr<net::GameClient>> clients;
    std::vector<net::UserCmd> cmds;  // the command each client sends every frame (serverTime filled in)
    int64_t now = 1000;
    int external = -1;  // a client the test runs itself (Shooter): frame() leaves it alone

    Game(fs::Vfs& vfs, const char* gt) : host(vfs, "mp_toujane", true), game(nullptr, "", "", 7, 8), server(game, 5) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = "mp_toujane";
        host.mpStart(gt);
        const int local = host.mpConnect("host");
        host.mpBegin(local);
        host.frame();
        game.setWorld(&host, "mp_toujane", gt, 7);
        game.worldOwnedByHost = true;
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = "mp_toujane";
        server.info().gametype = gt;
    }
    bool open() { return server.open(0); }
    int connect(const std::string& name) {
        auto c = std::make_unique<net::GameClient>();
        c->name = name;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        c->connect(a, now);
        clients.push_back(std::move(c));
        cmds.emplace_back();
        for (int i = 0; i < 200 && clients.back()->state() != net::ClientState::Active; ++i) frame();
        return clients.back()->state() == net::ClientState::Active ? clients.back()->clientNum : -1;
    }
    void frame() {
        for (size_t i = 0; i < clients.size(); ++i) {
            if (int(i) == external) continue;
            clients[i]->poll(now, 1);
            if (clients[i]->state() >= net::ClientState::Primed) {
                net::UserCmd c = cmds[i];
                c.serverTime = int(now);
                clients[i]->sendCommand(c, now);
            }
            (void)clients[i]->takeServerCommands();
        }
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
        now += 50;
    }
    int slotOf(int client) const {
        for (const auto& [s, n] : game.slots())
            if (n == client) return s;
        return -1;
    }
    // Client i looks at the point (its view from the eye the server uses: origin + view height 60, standing).
    void aim(size_t i, const game::Vec3& at) {
        const game::Vec3 o = origin(host.mpClientEntity(clients[i]->clientNum));
        const float dx = at[0] - o[0], dy = at[1] - o[1], dz = at[2] - (o[2] + 60.0f);
        cmds[i].angles[1] = angleShort(std::atan2(dy, dx) * 180.0f / float(M_PI));
        cmds[i].angles[0] = angleShort(-std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * 180.0f / float(M_PI));
        // The server adds the client's delta_angles to the command (as a real client, send the view minus it).
        if (const net::ClientSnapshot* s = clients[i]->latest()) {
            const netgame::PsFields f = netgame::readPs(s->ps);
            for (int k = 0; k < 2; ++k) cmds[i].angles[k] = (cmds[i].angles[k] - f.deltaAngles[k]) & 0xffff;
        }
    }
    // Moves a player next to `target` where the line between them is clear (the movement restarts there); with `face`
    // it looks at the target (a bot sees only what is in its view).
    bool placeNear(Entity* p, Entity* target, float dist, bool face = false) {
        if (!p || !target) return false;
        const game::Vec3 t = origin(target);
        for (int k = 0; k < 16; ++k) {
            const float a = float(k) * float(M_PI) / 8.0f;
            const game::Vec3 c{t[0] + std::cos(a) * dist, t[1] + std::sin(a) * dist, t[2]};
            const auto tr = host.collision().trace({t[0], t[1], t[2] + 40}, {c[0], c[1], c[2] + 40}, {-16, -16, -16}, {16, 16, 16},
                                                   game::Contents::PlayerClipMask, target->number);
            if (tr.fraction < 1 || tr.startSolid) continue;
            p->obj->set("origin", Value(c));
            if (face) p->obj->set("angles", Value(game::Vec3{0.0f, std::atan2(t[1] - c[1], t[0] - c[0]) * 180.0f / float(M_PI), 0.0f}));
            return true;
        }
        return false;
    }
    std::pair<int, std::string> hintOf(size_t i) const { return ::hintOf(*clients[i]); }
    bool obituary(int victim, int attacker) const {
        for (const auto& ob : host.mpState().obituaryLog)
            if (ob.victim == victim && (attacker < 0 || ob.attacker == attacker)) return true;
        return false;
    }
};

// The cursor hint of client i's newest snapshot: hintType (+0x598) and the hint string configstring (+0x59c).
std::pair<int, std::string> hintOf(const net::GameClient& c) {
    const net::ClientSnapshot* s = c.latest();
    if (!s || s->ps.size() < 1440) return {-1, ""};
    int32_t type = 0, idx = 0;
    std::memcpy(&type, s->ps.data() + 1432, 4);
    std::memcpy(&idx, s->ps.data() + 1436, 4);
    std::string text;
    if (idx >= 0) {
        auto it = c.configstrings.find(netgame::kHintConfigstrings + idx);
        if (it != c.configstrings.end()) text = it->second;
    }
    return {type & 0xff, text};
}

// A standing spot on the floor inside a bomb zone trigger (also for a zone the gametype removed).
bool zoneSpot(Game& g, Entity* zone, Entity* p, game::Vec3& spot) {
    game::Vec3 mn, mx;
    if (!g.host.submodelBounds(zone->obj->get("model").toString(), mn, mx)) return false;
    const Value ov = zone->obj->get("origin");
    const game::Vec3 zo = ov.isVector() ? ov.asVector() : game::Vec3{0, 0, 0};
    const float cx = zo[0] + (mn[0] + mx[0]) * 0.5f, cy = zo[1] + (mn[1] + mx[1]) * 0.5f;
    const auto down = g.host.collision().trace({cx, cy, zo[2] + mx[2]}, {cx, cy, zo[2] + mn[2] - 64}, {-15, -15, 0}, {15, 15, 70},
                                               game::Contents::PlayerClipMask, p->number);
    if (down.startSolid) return false;
    spot = {cx, cy, down.endPos[2] + 1};
    return true;
}

// A client's snapshot shows another player's fire event in that player's entity event ring.
bool sawFireEvent(const net::GameClient& c, int shooter) {
    const net::ClientSnapshot* s = c.latest();
    if (!s) return false;
    auto it = s->entities.find(shooter);
    if (it == s->entities.end()) return false;
    for (int i = 0; i < 4; ++i) {
        int32_t ev = 0;
        std::memcpy(&ev, it->second.data() + 168 + 4 * i, 4);
        if (ev == netgame::kEvFireWeapon || ev == netgame::kEvFireWeaponLastShot) return true;
    }
    return false;
}

void dm(fs::Vfs& vfs) {
    Game g(vfs, "dm");
    g.host.mpAutoJoin(0);
    if (!g.open()) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int bot1 = g.host.mpAddBot("bot1");
    g.frame();
    const int bot2 = g.host.mpAddBot("bot2");
    g.frame();
    g.host.mpBotSetCombat(bot1, false);
    g.host.mpBotSetCombat(bot2, false);
    const int a = g.connect("alpha");
    const int b = g.connect("bravo");
    CHECK(a > 0 && b > 0 && a != b);
    if (a <= 0 || b <= 0) return;
    // The serverinfo menu's limits come from the synced dvars of the gamestate (makeCvarServerInfo in dm.gsc).
    {
        const auto dv = netgame::RemoteView::syncedDvars(g.clients[0]->configstrings);
        const auto sl = dv.find("ui_dm_scorelimit"), tl = dv.find("ui_dm_timelimit");
        std::cout << "synced ui_dm_scorelimit '" << (sl == dv.end() ? "-" : sl->second) << "' ui_dm_timelimit '"
                  << (tl == dv.end() ? "-" : tl->second) << "'\n";
        CHECK(sl != dv.end() && !sl->second.empty());
        CHECK(tl != dv.end() && !tl->second.empty());
    }
    // The clients look somewhere else than the spawn points face: the spawn turns their view by delta_angles.
    g.cmds[0].angles[1] = angleShort(123.0f);
    g.cmds[1].angles[1] = angleShort(-40.0f);
    g.host.mpAutoJoin(a);
    g.host.mpAutoJoin(b);
    for (int i = 0; i < 100; ++i) g.frame();
    // View angles set by the server (docs/spec/net.md section 10 "View angles"): after the spawn the player state's view
    // is the spawn point's yaw, delta_angles carries the difference to the client's command angles, and the commands
    // keep their angles (the client's view is command + delta).
    auto viewOf = [&](size_t ci, float& yaw, float& viaDelta) {
        const net::ClientSnapshot* snap = g.clients[ci]->latest();
        if (!snap) return false;
        const netgame::PsFields f = netgame::readPs(snap->ps);
        yaw = f.viewangles[1];
        const net::UserCmd moved = netgame::withDeltaAngles(g.cmds[ci], f.deltaAngles);
        viaDelta = float(moved.angles[1] & 0xffff) * 360.0f / 65536.0f;
        return true;
    };
    auto sameAngle = [](float x, float y) { return std::fabs(std::remainder(x - y, 360.0f)) < 0.05f; };
    {
        float yaw = 0, viaDelta = 0;
        const Value ea = g.host.mpClientEntity(a)->obj->get("angles");
        const float spawnYaw = ea.isVector() ? ea.asVector()[1] : -999.0f;
        CHECK(viewOf(0, yaw, viaDelta));
        std::cout << "spawn view alpha: ps yaw " << yaw << " command+delta " << viaDelta << " entity " << spawnYaw << "\n";
        CHECK(sameAngle(yaw, spawnYaw) && sameAngle(viaDelta, spawnYaw));
        CHECK(!sameAngle(spawnYaw, 123.0f));
        // setPlayerAngles on a network client: its view goes there the same way.
        std::vector<Value> args{Value(script::Vec3{10.0f, 77.0f, 0.0f})};
        script::Thread t;
        script::CallContext cc{g.host.vm(), t, Value(g.host.mpClientEntity(b)->obj), std::span<Value>(args)};
        g.host.vm().builtin("setplayerangles")(cc);
        for (int i = 0; i < 6; ++i) g.frame();
        CHECK(viewOf(1, yaw, viaDelta));
        std::cout << "setplayerangles bravo: ps yaw " << yaw << " command+delta " << viaDelta << "\n";
        CHECK(sameAngle(yaw, 77.0f) && sameAngle(viaDelta, 77.0f));
        const netgame::PsFields fb = netgame::readPs(g.clients[1]->latest()->ps);
        CHECK(std::fabs(fb.viewangles[0] - 10.0f) < 0.05f);
        g.cmds[0].angles[1] = 0;
        g.cmds[1].angles[1] = 0;
        for (int i = 0; i < 4; ++i) g.frame();
    }
    const netgame::NetCombat* ca = g.game.combat(g.slotOf(a));
    const netgame::NetCombat* cb = g.game.combat(g.slotOf(b));
    CHECK(ca && cb);
    if (!ca || !cb) return;
    CHECK(field(g.host.mpClientEntity(a), "sessionstate") == "playing");
    CHECK(ca->weapon().equipped());
    std::cout << "alpha " << a << " weapon " << ca->weapon().name() << " clip " << ca->weapon().clip() << "\n";

    // A weapon change by the command's weapon byte: alpha selects another owned weapon, the server puts it in hand and
    // keeps it (no switching back from the scripted $weapon), then alpha selects the first one again.
    {
        const std::string first = ca->weapon().name();
        std::string other;
        for (const std::string& wn : g.host.inventory(*g.host.mpClientEntity(a)).owned) {
            const auto* d = g.host.weapon(wn);
            const auto t = d ? d->find("weapontype") : decltype(d->end()){};
            if (wn != first && d && t != d->end() && t->second == "bullet") other = wn;
        }
        CHECK(!other.empty());
        std::cout << "switch " << first << " -> " << other << "\n";
        g.cmds[0].weapon = uint8_t(g.game.weaponByte(other));
        for (int i = 0; i < 60; ++i) g.frame();
        CHECK(ca->weapon().name() == other && field(g.host.mpClientEntity(a), "$weapon") == other);
        for (int i = 0; i < 40; ++i) g.frame();
        CHECK(ca->weapon().name() == other);
        g.cmds[0].weapon = uint8_t(g.game.weaponByte(first));
        for (int i = 0; i < 60; ++i) g.frame();
        CHECK(ca->weapon().name() == first);
    }

    // Bravo's front end: a remote World showing the snapshots; alpha's shots reach it as entity events.
    World view(vfs, "mp_toujane", true);
    view.mpStartRemote();
    netgame::RemoteView rv;
    int viewEffects = 0;
    // Alpha shoots bot1 dead: next to it, aiming at its chest, the attack button held.
    bool alphaKill = false, bravoSaw = false;
    for (int i = 0; i < 400 && !alphaKill; ++i) {
        Entity* bot = g.host.mpClientEntity(bot1);
        if (i % 20 == 0) g.placeNear(bot, g.host.mpClientEntity(a), 120);
        g.aim(0, {origin(bot)[0], origin(bot)[1], origin(bot)[2] + 40});
        g.cmds[0].buttons = int32_t((i / 2) % 2 == 0 ? game::Button::Attack : 0);  // semi-automatic weapons need presses
        g.frame();
        alphaKill = g.obituary(bot1, a);
        bravoSaw |= sawFireEvent(*g.clients[1], a);
        if (const net::ClientSnapshot* snap = g.clients[1]->latest()) {
            view.mpSetRemotePlayers(netgame::RemoteView::players(*snap, *snap, 1.0f, b));
            rv.playerEvents(view, *snap, g.clients[1]->configstrings, b);
            viewEffects += int(view.takeFxEvents().size() + view.takeTracerEvents().size());
        }
    }
    for (int i = 0; i < 4; ++i) {  // the last shots' snapshots
        g.frame();
        if (const net::ClientSnapshot* snap = g.clients[1]->latest()) {
            rv.playerEvents(view, *snap, g.clients[1]->configstrings, b);
            viewEffects += int(view.takeFxEvents().size() + view.takeTracerEvents().size());
        }
    }
    // The shooter's puppet in bravo's world holds alpha's weapon; the shots made impacts there (no damage: the server's).
    Entity* puppet = view.mpClientEntity(netgame::RemoteView::worldSlot(a, b));
    std::cout << "bravo view: puppet weapon " << field(puppet, "$weapon") << " effects " << viewEffects << "\n";
    CHECK(field(puppet, "$weapon") == ca->weapon().name());
    CHECK(viewEffects > 0);
    g.cmds[0].buttons = 0;
    std::cout << "alpha shots " << ca->shots() << " kill " << alphaKill << " bravo saw fire " << bravoSaw << "\n";
    CHECK(ca->shots() > 0);
    CHECK(alphaKill);
    CHECK(bravoSaw);

    // Alpha runs: its footsteps reach bravo in alpha's entity event ring and bravo's world plays the non-"_plr" step
    // and gear sounds at alpha's puppet (MP 0x4e0a64); the listen host hears them too (docs/spec/net.md section 13).
    {
        std::vector<std::pair<std::string, bool>> viewSounds, hostSounds;
        view.playSound = [&](const std::string& a, const game::Vec3* o, float*, int) { viewSounds.push_back({a, o != nullptr}); return 0; };
        g.host.playSound = [&](const std::string& a, const game::Vec3* o, float*, int) { hostSounds.push_back({a, o != nullptr}); return 0; };
        bool ringStep = false;
        net::ClientSnapshot midRun, lastRun;
        for (int i = 0; i < 80; ++i) {
            g.cmds[0].forwardmove = 127;
            if (i % 40 == 0) g.cmds[0].angles[1] = angleShort(float(i * 4.5f));
            g.frame();
            if (const net::ClientSnapshot* snap = g.clients[1]->latest()) {
                if (auto it = snap->entities.find(a); it != snap->entities.end())
                    for (int k = 0; k < 4; ++k) {
                        int32_t ev = 0;
                        std::memcpy(&ev, it->second.data() + 168 + 4 * k, 4);
                        ringStep |= ev >= 1 && ev < 0x18;
                    }
                view.mpSetRemotePlayers(netgame::RemoteView::players(*snap, *snap, 1.0f, b));
                rv.playerEvents(view, *snap, g.clients[1]->configstrings, b);
                if (i == 50) midRun = *snap;
                lastRun = *snap;
            }
        }
        // The events are those of the snapshot given, each once, in the snapshots' order (the front end gives the
        // drawn pair's newer snapshot, docs/spec/net.md section 13): the same snapshot again plays nothing, and neither
        // does an older one (its ring's last events would play again; they did before the order was checked).
        {
            CHECK(midRun.valid && lastRun.valid && lastRun.messageNum > midRun.messageNum);
            const size_t played = viewSounds.size();
            rv.playerEvents(view, lastRun, g.clients[1]->configstrings, b);
            CHECK(viewSounds.size() == played);
            rv.playerEvents(view, midRun, g.clients[1]->configstrings, b);
            CHECK(viewSounds.size() == played);
            rv.playerEvents(view, lastRun, g.clients[1]->configstrings, b);
            CHECK(viewSounds.size() == played);
        }
        g.cmds[0].forwardmove = 0;
        auto heard = [](const std::vector<std::pair<std::string, bool>>& v, const std::string& prefix) {
            for (const auto& [a, positional] : v)
                if (a.rfind(prefix, 0) == 0 && positional) return true;
            return false;
        };
        auto plr = [](const std::vector<std::pair<std::string, bool>>& v) {
            for (const auto& [a, positional] : v)
                if (a.find("_plr") != std::string::npos && a.rfind("step", 0) == 0) return true;
            return false;
        };
        std::cout << "alpha steps: in ring " << ringStep << " bravo heard " << heard(viewSounds, "step_run_") << " host heard "
                  << heard(hostSounds, "step_run_") << "\n";
        CHECK(ringStep);
        CHECK(heard(viewSounds, "step_run_") && heard(viewSounds, "gear_rattle_run"));
        CHECK(!plr(viewSounds));
        CHECK(heard(hostSounds, "step_run_"));
        view.playSound = [](const std::string&, const game::Vec3*, float*, int) { return 0; };
        g.host.playSound = [](const std::string&, const game::Vec3*, float*, int) { return 0; };
    }

    // Bravo falls from a height (docs/spec/mp-hud.md "Hit direction and damage feedback"): the fall damage reaches its
    // player state as a damage frame from the world (damageEvent advanced, pitch and yaw 255, a count), and its front
    // end's world takes it as new damage feedback (the view kick; no direction icon for world damage).
    {
        Entity* pb = g.host.mpClientEntity(b);
        CHECK(pb != nullptr);
        int ev0 = -1;
        if (const net::ClientSnapshot* s = g.clients[1]->latest()) ev0 = s->ps[284];
        World bview(vfs, "mp_toujane", true);
        bview.mpStartRemote();
        netgame::RemoteView brv;
        if (const net::ClientSnapshot* s = g.clients[1]->latest()) brv.apply(bview, *s, g.clients[1]->configstrings, b, 0, nullptr);
        const int viewEvent0 = bview.playerDamageFeedback().event;
        const int hp0 = pb ? pb->obj->get("health").asInt() : 0;
        if (pb) {
            game::Vec3 o = origin(pb);
            o[2] += 260.0f; // about 8 m: damage, not death
            pb->obj->set("origin", Value(o));
        }
        int ev = ev0, yaw = 0, pitch = 0, count = 0;
        for (int i = 0; i < 60; ++i) {
            g.frame();
            if (const net::ClientSnapshot* s = g.clients[1]->latest()) {
                brv.apply(bview, *s, g.clients[1]->configstrings, b, 0, nullptr);
                if (s->ps[284] != ev) ev = s->ps[284], yaw = s->ps[288], pitch = s->ps[292], count = s->ps[296];
            }
        }
        const int hp1 = pb ? pb->obj->get("health").asInt() : 0;
        std::cout << "bravo fall: health " << hp0 << " -> " << hp1 << ", damageEvent " << ev0 << " -> " << ev << " yaw " << yaw << " pitch "
                  << pitch << " count " << count << ", its view's feedback events " << bview.playerDamageFeedback().event - viewEvent0 << "\n";
        CHECK(hp1 < hp0 && hp1 > 0);
        CHECK(ev != ev0 && yaw == 255 && pitch == 255 && count > 0);
        CHECK(bview.playerDamageFeedback().event > viewEvent0 && bview.playerDamageFeedback().count == count);
        // The cgame's damage feedback for that frame (docs/spec/mp-hud.md): damage from the world kicks the pitch by the whole kick
        // (count * 0.2, at least 5), so the screen flashes red at alpha 0.7 whatever health is left, and the kick is the MP one.
        {
            game::ViewImpulses vi;
            const auto& df = bview.playerDamageFeedback();
            vi.damage(df.yaw, df.pitch, df.count, {1, 0, 0}, {0, 1, 0}, 5000, game::ViewImpulses::kMpKickScale);
            const float kick = std::max(5.0f, float(count) * 0.2f);
            std::cout << "bravo fall: flash alpha " << vi.damageFlashAlpha(5000) << " kick " << vi.damageKick(5100, 0, false)[0] << "\n";
            CHECK(std::fabs(vi.damageFlashAlpha(5000) - 0.7f) < 1e-3f && vi.damageFlashAlpha(5499) > 0 && vi.damageFlashAlpha(5500) == 0);
            CHECK(std::fabs(vi.damageKick(5100, 0, false)[0] + kick) < 1e-3f);
        }
        // The spawn count rides in stats[5] (ps+320), and a player state of another client or another life is no new damage:
        // the same snapshot with another clientNum or spawn count and an advanced damageEvent gives no feedback but the respawn
        // reset; with the same identity and the follow bit (a spectator's or killcam viewer's snapshot) it is feedback.
        if (const net::ClientSnapshot* s = g.clients[1]->latest()) {
            CHECK(s->ps[204] == b && s->ps[320] == (g.host.mpState().clients[size_t(b)].spawnCount & 0xff) && s->ps[320] != 0);
            bview.takeDamageFeedbackReset(); // (the view's first snapshot was a change of identity)
            const int before = bview.playerDamageFeedback().event;
            const int resets = bview.mpRespawnResets(); // each reset also restarts the low-health overlay (0x4e0190)
            net::ClientSnapshot other = *s;
            ++other.messageNum;
            other.ps[320] = uint8_t(other.ps[320] + 1); // the next life
            other.ps[284] = uint8_t(other.ps[284] + 1);
            other.ps[296] = 40;
            brv.apply(bview, other, g.clients[1]->configstrings, b, 0, nullptr);
            CHECK(bview.playerDamageFeedback().event == before && bview.takeDamageFeedbackReset());
            CHECK(bview.mpRespawnResets() == resets + 1);
            ++other.messageNum;
            other.ps[204] = uint8_t(a); // another client's player state (a killcam starts)
            other.ps[12 + 2] |= 0x40;   // pm_flags 0x400000: following
            other.ps[284] = uint8_t(other.ps[284] + 1);
            brv.apply(bview, other, g.clients[1]->configstrings, b, 0, nullptr);
            CHECK(bview.playerDamageFeedback().event == before && bview.takeDamageFeedbackReset());
            CHECK(bview.mpRespawnResets() == resets + 2); // the killcam's start
            ++other.messageNum;
            other.ps[284] = uint8_t(other.ps[284] + 1); // the followed client is hit
            other.ps[288] = 64, other.ps[292] = 0, other.ps[296] = 33;
            brv.apply(bview, other, g.clients[1]->configstrings, b, 0, nullptr);
            CHECK(bview.playerDamageFeedback().event == before + 1 && bview.playerDamageFeedback().count == 33 && bview.playerDamageFeedback().yaw == 64);
            CHECK(!bview.takeDamageFeedbackReset());
            ++other.messageNum;
            brv.apply(bview, *s, g.clients[1]->configstrings, b, 0, nullptr); // (stale message number: ignored)
            net::ClientSnapshot back = *s;
            back.messageNum = other.messageNum + 1; // back to the own player state: again no feedback
            brv.apply(bview, back, g.clients[1]->configstrings, b, 0, nullptr);
            CHECK(bview.playerDamageFeedback().event == before + 1 && bview.takeDamageFeedbackReset());
            CHECK(bview.mpRespawnResets() == resets + 3); // the killcam's end: the killer's low health leaves no overlay
        }
        // The count rides only in the snapshots of the damage's own frame (the server clears it in the next): a front end
        // that looks after two more snapshots still gets the feedback when it hands over all of them in order.
        if (const net::ClientSnapshot* s = g.clients[1]->latest()) {
            const int before = bview.playerDamageFeedback().event;
            net::ClientSnapshot hit = *s, after = *s;
            hit.messageNum = s->messageNum + 200, after.messageNum = s->messageNum + 201;
            hit.ps[284] = after.ps[284] = uint8_t(s->ps[284] + 1);
            hit.ps[288] = hit.ps[292] = after.ps[288] = after.ps[292] = 255;
            hit.ps[296] = 39, after.ps[296] = 0;
            brv.damageFeedback(bview, {&hit, &after});
            brv.apply(bview, after, g.clients[1]->configstrings, b, 0, nullptr);
            CHECK(bview.playerDamageFeedback().event == before + 1 && bview.playerDamageFeedback().count == 39);
            bview.frame(); // the client's own world frame leaves the feedback alone until the front end has read it
            CHECK(bview.playerDamageFeedback().event == before + 1 && bview.playerDamageFeedback().count == 39);
            net::ClientSnapshot back = *s;
            back.messageNum = after.messageNum + 1;
            brv.apply(bview, back, g.clients[1]->configstrings, b, 0, nullptr);
        }
        // A message number far below the last one is a new connection: its first player state is no damage, the next one is.
        if (const net::ClientSnapshot* s = g.clients[1]->latest()) {
            netgame::RemoteView rc;
            World cview(vfs, "mp_toujane", true);
            cview.mpStartRemote();
            net::ClientSnapshot first = *s, again = *s, hit = *s;
            first.messageNum = 5000, again.messageNum = 12, hit.messageNum = 13;
            again.ps[284] = uint8_t(s->ps[284] + 3), again.ps[296] = 20;
            hit.ps[284] = uint8_t(s->ps[284] + 4), hit.ps[296] = 25;
            rc.damageFeedback(cview, {&first});
            const int before = cview.playerDamageFeedback().event;
            rc.damageFeedback(cview, {&again});
            CHECK(cview.playerDamageFeedback().event == before);
            rc.damageFeedback(cview, {&hit});
            CHECK(cview.playerDamageFeedback().event == before + 1 && cview.playerDamageFeedback().count == 25);
        }
        // The shell shock of the player state (docs/spec/mp.md "Per-client player state"): its start moves onto the client's
        // clock once; later snapshots of the same shock keep it whatever the measured clock offset is, a new shock takes the
        // offset of its first snapshot.
        if (const net::ClientSnapshot* s = g.clients[1]->latest()) {
            net::ClientSnapshot sh = *s;
            sh.messageNum += 100;
            auto put = [&](int off, int32_t v) { std::memcpy(sh.ps.data() + off, &v, 4); };
            put(1496, 1), put(1500, sh.serverTime - 200), put(1504, 3000);
            brv.apply(bview, sh, g.clients[1]->configstrings, b, int64_t(sh.serverTime) + 5000, nullptr);
            const auto s0 = bview.shellShock();
            CHECK(s0.index > 0 && s0.durationMs == 3000 && s0.startMs == int64_t(sh.serverTime) - 200 + 5000 && bview.shellShockRecord());
            for (int k = 1; k <= 3; ++k) { // the offset is measured anew: 25, 50, 75 ms off
                ++sh.messageNum;
                sh.serverTime += 50;
                brv.apply(bview, sh, g.clients[1]->configstrings, b, int64_t(sh.serverTime) + 5000 + 25 * k, nullptr);
                CHECK(bview.shellShock().startMs == s0.startMs);
            }
            ++sh.messageNum;
            put(1500, sh.serverTime), put(1504, 2000); // the next shock
            brv.apply(bview, sh, g.clients[1]->configstrings, b, int64_t(sh.serverTime) + 5075, nullptr);
            CHECK(bview.shellShock().startMs == int64_t(sh.serverTime) + 5075 && bview.shellShock().durationMs == 2000);
            ++sh.messageNum;
            put(1496, 0), put(1500, 0), put(1504, 0); // the spawn clears it
            brv.apply(bview, sh, g.clients[1]->configstrings, b, int64_t(sh.serverTime) + 5075, nullptr);
            CHECK(bview.shellShock().index == 0 && !bview.shellShockRecord());
            net::ClientSnapshot back = *s;
            back.messageNum = sh.messageNum + 1;
            brv.apply(bview, back, g.clients[1]->configstrings, b, 0, nullptr);
        }
        if (pb) pb->obj->set("health", Value(100)); // full health again for the rest
        // A fall that leaves bravo at or below 35 % health (docs/spec/mp-hud.md "Low-health overlay"): its front end's
        // player gets the health of the player state and the overlay pulses from that fraction (the red screen).
        for (int i = 0; i < 10; ++i) g.frame();
        if (pb) {
            game::Vec3 o = origin(pb);
            o[2] += 430.0f;
            pb->obj->set("origin", Value(o));
        }
        for (int i = 0; i < 60; ++i) {
            g.frame();
            if (const net::ClientSnapshot* s = g.clients[1]->latest()) brv.apply(bview, *s, g.clients[1]->configstrings, b, 0, nullptr);
        }
        const int hp2 = pb ? pb->obj->get("health").asInt() : 0;
        const Value vh = bview.player() ? bview.player()->obj->get("health") : Value(),
                    vm = bview.player() ? bview.player()->obj->get("maxhealth") : Value();
        const float frac = game::healthOverlayFraction(vh.isNumber() ? vh.asInt() : 0, vm.isNumber() ? vm.asInt() : 0, 0);
        game::HealthOverlay overlay;
        const game::HealthOverlayParams hp;
        overlay.reset(hp);
        float alpha = 0;
        for (int64_t ms = 0; ms <= 200; ms += 16) alpha = std::max(alpha, overlay.frame(1.0f, 10000 + ms, hp));
        for (int64_t ms = 216; ms <= 600; ms += 16) alpha = std::max(alpha, overlay.frame(frac, 10000 + ms, hp));
        std::cout << "bravo big fall: health " << hp2 << ", its view's health " << (vh.isNumber() ? vh.asInt() : -1) << " / "
                  << (vm.isNumber() ? vm.asInt() : -1) << ", overlay alpha up to " << alpha << "\n";
        CHECK(hp2 > 0 && hp2 <= 35);
        CHECK(vh.isNumber() && vh.asInt() == hp2);
        CHECK(alpha > 0.5f);
        if (pb) pb->obj->set("health", Value(100));
    }

    // bot2 kills bravo. bot2 is shell shocked meanwhile: the killcam's copy of its player state carries the shock (below).
    {
        std::vector<Value> args{Value(std::string("default")), Value(40.0f)};
        script::Thread th;
        script::CallContext cc{g.host.vm(), th, Value(g.host.mpClientEntity(bot2)->obj), std::span<Value>(args)};
        g.host.vm().builtin("shellshock")(cc);
        CHECK(g.host.mpState().clients[size_t(bot2)].shockIndex > 0);
    }
    g.host.mpBotSetCombat(bot2, true);
    bool botKill = false;
    for (int i = 0; i < 1200 && !botKill; ++i) {
        if (i % 40 == 0 && field(g.host.mpClientEntity(b), "sessionstate") == "playing")
            g.placeNear(g.host.mpClientEntity(bot2), g.host.mpClientEntity(b), 150, true);
        g.frame();
        botKill = g.obituary(b, bot2);
    }
    // The eyes of bot2 in the archived frames around the kill (the killcam must replay them).
    std::vector<game::Vec3> killEyes;
    if (const game::MpArchive* ar = g.host.mpArchive())
        for (size_t k = ar->frames.size() > 4 ? ar->frames.size() - 4 : 0; k < ar->frames.size(); ++k)
            if (size_t(bot2) < ar->frames[k].clients.size() && ar->frames[k].clients[size_t(bot2)].active)
                killEyes.push_back(ar->frames[k].clients[size_t(bot2)].eye);
    // Bravo's own archived place in its last playing frames (the killcam shows its body there).
    std::vector<game::Vec3> victimSpots;
    if (const game::MpArchive* ar = g.host.mpArchive())
        for (size_t k = ar->frames.size() > 8 ? ar->frames.size() - 8 : 0; k < ar->frames.size(); ++k)
            if (size_t(b) < ar->frames[k].clients.size() && ar->frames[k].clients[size_t(b)].active) {
                const game::ArchivedFrame& fr = ar->frames[k];
                const game::ArchivedEntity* ae = fr.find(fr.clients[size_t(b)].entity);
                if (ae && ae->sessionstate == "playing") victimSpots.push_back(fr.clients[size_t(b)].origin);
            }
    for (int i = 0; i < 3; ++i) g.frame();
    std::cout << "bot kill " << botKill << "\n";
    CHECK(botKill);
    g.host.mpBotSetCombat(bot2, false);
    CHECK(!cb->weapon().equipped());  // dead: nothing in hand
    // Bravo's body in alpha's view (docs/spec/net.md section 11): the body model with its head and helmet, posed by the
    // death animation sent in legsAnim (not the bind pose).
    {
        World aview(vfs, "mp_toujane", true);
        aview.mpStartRemote();
        netgame::RemoteView arv;
        for (int i = 0; i < 3; ++i) g.frame();
        const net::ClientSnapshot* snap = g.clients[0]->latest();
        CHECK(snap != nullptr);
        if (snap) arv.apply(aview, *snap, g.clients[0]->configstrings, a, aview.timeMs());
        Entity* body = nullptr;
        for (const auto& e : aview.entities())
            if (e->classname == "script_model" && !e->obj->removed && e->obj->get("model").toString().rfind("xmodel/playerbody", 0) == 0)
                body = e.get();
        std::cout << "alpha view: body " << (body ? field(body, "model") : std::string("none")) << " attachments "
                  << (body ? body->attachments.size() : 0) << " anim " << (body && body->anim ? 1 : 0) << "\n";
        CHECK(body && !body->attachments.empty() && body->anim);
    }
    // Bravo's killcam over the network (docs/spec/mp-hud.md "Killcam"): the server sends bot2's archived player state
    // with the follow bit; bravo's camera is bot2's eye, and the replay reaches the frames of the kill.
    {
        int followSnaps = 0, killSeen = 0, ownSeen = 0, ownAtDeath = 0;
        float minDist = 1e9f;
        World kview(vfs, "mp_toujane", true);
        kview.mpStartRemote();
        netgame::RemoteView krv;
        std::string ownModel, ownWeapon;
        int kcShots = 0, kcEffects = 0, kcFireAnim = 0, kcAgeSteps = 0;
        int kcFirstItems = -1, kcLastItems = 0; // dropped weapons of the shown frames: the victim's drops only at its death
        // Bravo's body in the replay: none while its puppet is alive, then at the place of its death, in frames of the
        // archive even though the live body is gone by then (the queue of 8 reuses slots within a replay).
        int bodyWithPuppet = 0, bodyAfter = 0, bodyNew = 0, otherBodyNew = 0, otherBodies = 0;
        bool puppetGone = false;
        net::ClientSnapshot lastFollow;
        std::set<int> kcShockStarts; // the followed client's shock start in the replay's player states
        for (int i = 0; i < 260; ++i) {
            g.frame();
            const net::ClientSnapshot* s = g.clients[1]->latest();
            // In the replay this client's input drives no weapon of its own (the killcam view weapon is the followed one).
            if (s) CHECK(netgame::RemoteView::ownWeaponRuns(s) == !netgame::RemoteView::following(*s));
            if (s && netgame::RemoteView::following(*s)) CHECK(!netgame::RemoteView::ownWeaponRuns(s));
            if (!s || !netgame::RemoteView::following(*s)) {
                if (followSnaps > 0) {  // the killcam ended
                    // The newest snapshot is live, the drawn time still in the replay: the view stays on the last followed one.
                    float e0[3], a0[3], e1[3], a1[3];
                    CHECK(s && netgame::RemoteView::followView(lastFollow, *s, 0.5f, e1, a1));
                    netgame::RemoteView::followView(lastFollow, lastFollow, 1.0f, e0, a0);
                    CHECK(e0[0] == e1[0] && e0[1] == e1[1] && e0[2] == e1[2] && a0[1] == a1[1]);
                    const auto held = krv.killcamView(lastFollow, *s, 0.5f, g.clients[1]->configstrings, int64_t(i) * 50);
                    CHECK(held.active && !held.weapon.empty() && held.fireCount == kcShots);
                    CHECK(netgame::RemoteView::players(lastFollow, *s, 0.5f, b).size() == netgame::RemoteView::players(lastFollow, lastFollow, 0.5f, b).size());
                    break;
                }
                continue;
            }
            lastFollow = *s;
            {
                int32_t type = 0, start = 0;
                std::memcpy(&type, s->ps.data() + 1496, 4);
                std::memcpy(&start, s->ps.data() + 1500, 4);
                if (type != 0) kcShockStarts.insert(start);
            }
            // The copied player state is the followed client's: its number and its spawn count (stats[5]).
            CHECK(s->ps[204] == bot2 && s->ps[320] != 0);
            if (++followSnaps == 1)
                for (const auto& e : g.host.entities())  // as a reuse of its slot would
                    if (e->classname == "playercorpse" && e->obj->get("$bodyclient").asInt() == b) e->obj->removed = true;
            for (const auto& [number, es] : s->entities) {
                int32_t type = 0, flags = 0, client = 0;
                std::memcpy(&type, es.data() + 4, 4);
                std::memcpy(&flags, es.data() + 8, 4);
                std::memcpy(&client, es.data() + 144, 4);
                if ((type & 0xff) != netgame::kEtCorpse) continue;
                const bool isNew = (flags & netgame::kEfBodyNew) != 0;
                if ((client & 63) != b) {
                    ++otherBodies;
                    // A body that really died within its death animation before the first replayed frame is still in its death animation
                    // there (the bots fight on, so that happens); only one older than that must not die again.
                    if (isNew && followSnaps == 1) {
                        const game::MpArchive* ar = g.host.mpArchive();
                        const Value at = g.host.mpClientEntity(b)->obj->get("archivetime");
                        int ms = int(std::trunc(at.asFloat() * 1000.0f));
                        const int64_t n = game::archiveLookup(*ar, ms, game::kMpServerFps);
                        if (const game::ArchivedFrame* f = ar->frame(n))
                            for (const game::ArchivedEntity& ae : f->entities)
                                if (ae.bodySlot >= 0 && ae.bodyClient == (client & 63) && f->timeMs >= ae.bodyThinkMs + 100)
                                    ++otherBodyNew;
                    }
                    continue;
                }
                if (s->entities.count(b)) ++bodyWithPuppet;
                else ++bodyAfter;
                bodyNew += isNew;
                float o[3];
                std::memcpy(o, es.data() + 24, 12);
                float best = 1e9f;
                for (const game::Vec3& v : victimSpots) best = std::min(best, std::hypot(o[0] - v[0], o[1] - v[1], o[2] - v[2]));
                CHECK(best < 1.0f);
            }
            puppetGone = puppetGone || (ownSeen > 0 && !s->entities.count(b));
            krv.apply(kview, *s, g.clients[1]->configstrings, b, kview.timeMs());
            // The killer's shots of the archived frames: the player state's event ring, played from its eye (impacts,
            // tracers) and timed for the view model's fire animation.
            {
                const int64_t nowMs = int64_t(i) * 50;
                krv.followEvents(kview, *s, g.clients[1]->configstrings, nowMs);
                kcEffects += int(kview.takeFxEvents().size() + kview.takeTracerEvents().size());
                const auto kv = krv.killcamView(*s, *s, 1.0f, g.clients[1]->configstrings, nowMs);
                CHECK(kv.active && !kv.weapon.empty());
                kcShots = kv.fireCount;
                if (kv.fireAgeMs == 0) {  // a shot of this snapshot starts the fire animation now
                    ++kcFireAnim;
                    // The age runs on the drawn frame's clock, not in server frames.
                    kcAgeSteps += krv.killcamView(*s, *s, 1.0f, g.clients[1]->configstrings, nowMs + 7).fireAgeMs == 7;
                }
            }
            {
                int items = 0;
                for (const auto& [num, es] : s->entities) { int t = 0; std::memcpy(&t, es.data() + 4, 4); items += t == netgame::kEtItem; }
                if (kcFirstItems < 0) kcFirstItems = items;
                kcLastItems = items;
            }
            float eye[3], ang[3];
            CHECK(netgame::RemoteView::followView(*s, *s, 1.0f, eye, ang));
            const netgame::PsFields f = netgame::readPs(s->ps);
            CHECK(f.pmType == 0);
            int32_t hp = 0, wn = 0;
            std::memcpy(&hp, s->ps.data() + 300, 4);
            std::memcpy(&wn, s->ps.data() + 212, 4);
            CHECK(hp > 0 && wn > 0);           // the killer's health and weapon
            CHECK(!s->entities.count(bot2));   // the followed bot is the camera, not an entity
            // Bravo's own body at its archived place (while it was playing then): an entity of the snapshot, a puppet
            // with its model and weapon in bravo's world.
            if (s->entities.count(b)) {
                ++ownSeen;
                kview.mpSetRemotePlayers(netgame::RemoteView::players(*s, *s, 1.0f, b, g.clients[1]->configstrings));
                krv.playerEvents(kview, *s, g.clients[1]->configstrings, b);
                if (Entity* own = kview.mpClientEntity(netgame::RemoteView::kOwnBodySlot)) {
                    ownModel = field(own, "model");
                    ownWeapon = field(own, "$weapon");
                    for (const game::Vec3& v : victimSpots)
                        if (std::hypot(origin(own)[0] - v[0], origin(own)[1] - v[1], origin(own)[2] - v[2]) < 1.0f) ++ownAtDeath;
                }
            }
            for (const game::Vec3& k : killEyes) {
                const float d = std::hypot(eye[0] - k[0], eye[1] - k[1], eye[2] - k[2]);
                minDist = std::min(minDist, d);
                if (d < 1.0f) ++killSeen;
            }
        }
        std::cout << "net killcam: " << followSnaps << " follow snapshots, kill frames seen " << killSeen << ", nearest eye "
                  << minDist << "\n";
        std::cout << "net killcam: own body in " << ownSeen << " snapshots, at its last places " << ownAtDeath << ", model "
                  << ownModel << " weapon " << ownWeapon << "\n";
        std::cout << "net killcam: killer shots " << kcShots << " effects " << kcEffects << " fire anims " << kcFireAnim << "\n";
        std::cout << "net killcam: own body with the puppet " << bodyWithPuppet << ", after it " << bodyAfter << ", new " << bodyNew
                  << ", other bodies " << otherBodies << " new at the start " << otherBodyNew << "\n";
        CHECK(kcFirstItems <= kcLastItems);
        CHECK(puppetGone);
        CHECK(bodyWithPuppet == 0);
        CHECK(bodyAfter >= 10);
        CHECK(bodyNew >= 1 && bodyNew <= bodyAfter);  // the flag lasts as long as the death animation, which may outlast the replay
        CHECK(otherBodyNew == 0);                    // a body older than the replay does not die again at its start
        CHECK(kcAgeSteps >= 1);
        CHECK(kcShots >= 1);
        CHECK(kcEffects >= 1);
        CHECK(kcFireAnim >= 1);
        CHECK(ownSeen >= 20);
        CHECK(ownAtDeath >= 1);
        CHECK(ownModel.rfind("xmodel/playerbody", 0) == 0);
        CHECK(!ownWeapon.empty());
        CHECK(followSnaps >= 60);  // about 7 s of 20 snapshots a second (the client's snapshot rate)
        // The shocked killer's shock rides in the copied player state with one start for the whole replay (a moving start
        // would be a new shock for the viewer with every snapshot, docs/spec/mp.md "Per-client player state").
        std::cout << "killcam: " << kcShockStarts.size() << " shock start(s) of the followed client\n";
        CHECK(kcShockStarts.size() == 1);
        CHECK(killSeen >= 1);
        // After the killcam bravo is no longer following.
        const net::ClientSnapshot* s = g.clients[1]->latest();
        CHECK(s && !netgame::RemoteView::following(*s));
        CHECK(netgame::RemoteView::ownWeaponRuns(s));
        CHECK(!netgame::RemoteView::ownWeaponRuns(nullptr));
    }
    CHECK(netgame::sayCommand(false, "hi there") == "say \x15hi there");
    CHECK(netgame::sayCommand(true, "go") == "say_team \x15go");

    // Bravo respawns with the use button and holds a weapon again.
    bool back = false;
    for (int i = 0; i < 300 && !back; ++i) {
        g.cmds[1].buttons = int32_t((i % 4) < 2 ? game::Button::Activate : 0);
        g.frame();
        back = field(g.host.mpClientEntity(b), "sessionstate") == "playing" && health(g.host.mpClientEntity(b)) > 0 &&
               cb->weapon().equipped();
    }
    g.cmds[1].buttons = 0;
    std::cout << "respawn " << back << "\n";
    CHECK(back);

    // A team change from the in-game team menu: the menu response of a network client (mr <serverId> <menu> <response>).
    {
        int teamMenu = -1;
        for (int i = netgame::kMenuConfigstrings; g.clients[0]->configstrings.count(i); ++i)
            if (g.clients[0]->configstrings[i].rfind("team_", 0) == 0) teamMenu = i - netgame::kMenuConfigstrings;
        CHECK(teamMenu >= 0);
        g.clients[0]->addReliableCommand("mr " + std::to_string(g.clients[0]->serverId) + " " + std::to_string(teamMenu) + " spectator");
        for (int i = 0; i < 20; ++i) g.frame();
        std::cout << "team change: alpha " << field(g.host.mpClientEntity(a), "sessionteam") << " "
                  << field(g.host.mpClientEntity(a), "sessionstate") << "\n";
        CHECK(field(g.host.mpClientEntity(a), "sessionteam") == "spectator");
        CHECK(field(g.host.mpClientEntity(a), "sessionstate") == "spectator");
        g.clients[0]->addReliableCommand("mr " + std::to_string(g.clients[0]->serverId) + " " + std::to_string(teamMenu) + " autoassign");
        for (int i = 0; i < 20; ++i) g.frame();
        // autoassign opens the side's weapon menu; the team is set when a weapon is chosen.
        const std::string wm = g.host.mpState().clients[size_t(a)].openMenu;
        std::cout << "team change: weapon menu " << wm << "\n";
        CHECK(wm.rfind("weapon_", 0) == 0);
        g.clients[0]->addReliableCommand("mr " + std::to_string(g.clients[0]->serverId) + " " + wm + " " +
                                         (wm == "weapon_german" ? "mp40_mp" : "thompson_mp"));
        for (int i = 0; i < 20; ++i) g.frame();
        std::cout << "team change: alpha " << field(g.host.mpClientEntity(a), "sessionteam") << "\n";
        CHECK(field(g.host.mpClientEntity(a), "sessionteam") != "spectator");
    }
    // A kick (rcon kick / clientkick drops the slot): the client is disconnected, and connects again.
    {
        const int slot = g.slotOf(b);
        CHECK(slot >= 0);
        g.server.dropClient(slot, "EXE_PLAYERKICKED");
        for (int i = 0; i < 10; ++i) g.frame();
        std::cout << "kick: bravo state " << int(g.clients[1]->state()) << " error '" << g.clients[1]->error << "'\n";
        CHECK(g.clients[1]->state() == net::ClientState::Disconnected);
        CHECK(g.clients[1]->error == "EXE_PLAYERKICKED");
        CHECK(g.slotOf(b) < 0);
        const int again = g.connect("bravo");
        std::cout << "kick: reconnected as " << again << "\n";
        CHECK(again > 0);
        if (again > 0) {
            g.host.mpAutoJoin(again);
            bool playing = false;
            for (int i = 0; i < 100 && !playing; ++i) {
                g.frame();
                playing = field(g.host.mpClientEntity(again), "sessionstate") == "playing";
            }
            CHECK(playing);
        }
    }
    for (const auto& e : g.host.vm().errors()) std::cerr << "dm script error: " << e << "\n";
}

void sd(fs::Vfs& vfs) {
    Game g(vfs, "sd");
    g.host.cvars["scr_sd_roundlength"] = "2";
    if (!g.open()) {
        ++failures;
        return;
    }
    const int a = g.connect("alpha");
    const int b = g.connect("bravo");
    CHECK(a > 0 && b > 0);
    if (a <= 0 || b <= 0) return;
    const std::string attackers = g.host.vm().game()->get("attackers").toString();
    const std::string defenders = attackers == "allies" ? "axis" : "allies";
    auto join = [&](int client, const std::string& team) {
        g.host.mpMenuResponse(client, g.host.vm().game()->get("menu_team").toString(), team);
        g.frame();
        const std::string menu = g.host.mpState().clients[size_t(client)].openMenu;
        g.host.mpMenuResponse(client, menu, menu == "weapon_german" ? "mp40_mp" : menu == "weapon_russian" ? "ppsh_mp" : "thompson_mp");
        g.frame();
    };
    join(0, defenders);
    join(a, attackers);
    join(b, defenders);
    // The first round is a reset round once both teams have players: map_restart with the clients connected.
    for (int i = 0; i < 400 && g.host.mpRestarts() == 0; ++i) g.frame();
    CHECK(g.host.mpRestarts() == 1);
    for (int i = 0; i < 60; ++i) g.frame();
    CHECK(field(g.host.mpClientEntity(a), "sessionstate") == "playing");
    CHECK(field(g.host.mpClientEntity(b), "sessionstate") == "playing");
    const netgame::NetCombat* ca = g.game.combat(g.slotOf(a));
    CHECK(ca && ca->weapon().equipped());

    // Alpha plants: in a bomb zone of the bomb mode (each zone in turn), the use button held for the plant time.
    std::vector<Entity*> zones;
    for (const auto& e : g.host.entities())
        if (!e->obj->removed && e->obj->get("targetname").toString() == "bombzone" && e->classname.rfind("trigger", 0) == 0)
            zones.push_back(e.get());
    CHECK(!zones.empty());
    bool planted = false;
    for (Entity* zone : zones) {
        game::Vec3 mn, mx;
        if (!g.host.submodelBounds(zone->obj->get("model").toString(), mn, mx)) continue;
        const game::Vec3 zo = origin(zone);
        // The floor under the zone's centre: a player box traced down from the top of the zone.
        const float cx = zo[0] + (mn[0] + mx[0]) * 0.5f, cy = zo[1] + (mn[1] + mx[1]) * 0.5f;
        const auto down = g.host.collision().trace({cx, cy, zo[2] + mx[2]}, {cx, cy, zo[2] + mn[2] - 64}, {-15, -15, 0}, {15, 15, 70},
                                                   game::Contents::PlayerClipMask, g.host.mpClientEntity(a)->number);
        if (down.startSolid) continue;
        const game::Vec3 spot{cx, cy, down.endPos[2] + 1};
        g.host.mpClientEntity(a)->obj->set("origin", Value(spot));
        for (int i = 0; i < 160 && !planted; ++i) {
            g.cmds[0].buttons = int32_t(i < 20 ? 0 : game::Button::Activate);  // land first: the plant needs isOnGround
            g.frame();
            if (i == 19) {  // standing in the zone: the server's use search gives the zone's hint (sd.gsc sets it)
                const auto h = g.hintOf(0);
                std::cout << "sd zone hint " << h.first << " '" << h.second << "'\n";
                CHECK(h.first == 2);
                CHECK(h.second == "PLATFORM_HOLD_TO_PLANT_EXPLOSIVES");
                // Bravo (a defender, the zone is the attackers') gets no hint anywhere near it.
                CHECK(g.hintOf(1).first == 0);
            }
            planted = g.host.vm().level()->get("bombplanted").truthy();
        }
        if (planted) break;
    }
    g.cmds[0].buttons = 0;
    std::cout << "planted " << planted << "\n";
    CHECK(planted);

    // The round ends (the defenders are killed) and restarts with both clients still connected and able to fire.
    g.host.mpDebugDamage(0, a, 500, "MOD_RIFLE_BULLET");
    g.host.mpDebugDamage(b, a, 500, "MOD_RIFLE_BULLET");
    const int restarts = g.host.mpRestarts();
    for (int i = 0; i < 600 && g.host.mpRestarts() == restarts; ++i) g.frame();
    CHECK(g.host.mpRestarts() == restarts + 1);
    for (int i = 0; i < 80; ++i) g.frame();
    CHECK(g.clients[0]->state() == net::ClientState::Active && g.clients[1]->state() == net::ClientState::Active);
    CHECK(field(g.host.mpClientEntity(a), "sessionstate") == "playing");
    CHECK(field(g.host.mpClientEntity(b), "sessionstate") == "playing");
    ca = g.game.combat(g.slotOf(a));
    const int before = ca ? ca->shots() : 0;
    for (int i = 0; i < 60; ++i) {
        g.cmds[0].buttons = int32_t((i / 2) % 2 == 0 ? game::Button::Attack : 0);
        g.frame();
    }
    g.cmds[0].buttons = 0;
    std::cout << "shots after restart " << (ca ? ca->shots() - before : -1) << "\n";
    CHECK(ca && ca->shots() > before);
    for (const auto& e : g.host.vm().errors()) std::cerr << "sd script error: " << e << "\n";
}

// Use hints of a network client in dm on the same map: no hint in a bomb zone (dm removes the sd triggers), a weapon
// on the ground gives its weapon hint (weapon number + 4, the client side shows the pickup prompt), and so does a
// turret seen from behind with its useHintString.
void dmHints(fs::Vfs& vfs) {
    // The zones' model and origin from an sd world, which keeps them (map entities get the same numbers): dm frees the triggers,
    // and a freed entity keeps no fields.
    std::map<int, std::pair<Value, Value>> zones;
    World probe(vfs, "mp_toujane", true);
    probe.vm().setLoopGuardIterations(200000u);
    probe.cvars["mapname"] = "mp_toujane";
    probe.mpStart("sd");
    for (const auto& e : probe.entities())
        if (e->obj->get("targetname").toString() == "bombzone" && e->classname.rfind("trigger", 0) == 0)
            zones[e->number] = {e->obj->get("model"), e->obj->get("origin")};
    Game g(vfs, "dm");
    g.host.mpAutoJoin(0);
    if (!g.open()) {
        ++failures;
        return;
    }
    const int a = g.connect("alpha");
    CHECK(a > 0);
    if (a <= 0) return;
    g.host.mpAutoJoin(a);
    for (int i = 0; i < 100; ++i) g.frame();
    Entity* pa = g.host.mpClientEntity(a);
    CHECK(field(pa, "sessionstate") == "playing");
    if (!pa) return;
    int zonesTried = 0;
    for (const auto& e : g.host.entities()) {
        const auto z = zones.find(e->number);
        if (z == zones.end()) continue;
        if (e->obj->removed) { // restore what the placed zone had for zoneSpot (the entity stays freed)
            e->obj->set("model", z->second.first);
            e->obj->set("origin", z->second.second);
        }
        game::Vec3 spot;
        if (!zoneSpot(g, e.get(), pa, spot)) continue;
        pa->obj->set("origin", Value(spot));
        for (int i = 0; i < 25; ++i) g.frame();
        ++zonesTried;
        CHECK(g.hintOf(0).first == 0);
    }
    std::cout << "dm bomb zones tried " << zonesTried << "\n";
    CHECK(zonesTried > 0);

    // A weapon item alpha does not own, in front of it.
    std::string item;
    for (const char* w : {"kar98k_mp", "m1garand_mp", "mosin_nagant_mp", "enfield_mp", "springfield_mp"})
        if (g.host.weapon(w) && !g.host.inventory(*pa).owned.count(w)) { item = w; break; }
    CHECK(!item.empty());
    if (!item.empty()) {
        for (int i = 0; i < 10; ++i) g.frame();
        const game::Vec3 o = origin(pa);
        // The host's random spawn can be next to the spot, and it would touch the items first.
        g.host.mpClientEntity(0)->obj->set("origin", Value(game::Vec3{o[0] + 4000, o[1], o[2]}));
        g.host.debugDropItem(item, {o[0] + 30, o[1], o[2] + 8}, {0, 0, 0});  // falls in front of alpha
        bool seen = false;
        for (int i = 0; i < 20 && !seen; ++i) {
            g.aim(0, {o[0] + 30, o[1], o[2] + 2});
            g.frame();
            const auto h = g.hintOf(0);
            seen = h.first > 4 && netgame::weaponNameFromList(g.clients[0]->configstrings, h.first - 4) == item;
        }
        std::cout << "weapon item hint " << g.hintOf(0).first << "\n";
        CHECK(seen);
        // Alpha's front end shows it as a weapon hint with the pickup prompt.
        World view(vfs, "mp_toujane", true);
        view.mpStartRemote();
        const auto h = g.hintOf(0);
        view.mpSetRemoteUseHint(h.first, h.second, netgame::weaponNameFromList(g.clients[0]->configstrings, h.first - 4));
        view.frame();
        CHECK(view.playerUseHint().weapon == item);
        CHECK(!view.playerUseHint().text.empty());
        // One press of use takes the hinted item; a second press takes the dropped weapon back. The front end's world, fed by
        // RemoteView::apply from each newest snapshot, shows the prompt on every frame with a weapon hint for a weapon the player
        // does not hold: the icon and the text come and go together.
        {
            netgame::RemoteView srv;
            int shown = 0, bad = 0, swaps = 0;
            std::string held = field(pa, "$weapon"), start = held;
            const auto step = [&](bool press) {
                g.cmds[0].buttons = int32_t(press ? game::Button::Activate : 0);
                g.aim(0, {o[0] + 30, o[1], o[2] + 2});
                g.frame();
                const net::ClientSnapshot* snap = g.clients[0]->latest();
                if (!snap) return;
                srv.apply(view, *snap, g.clients[0]->configstrings, g.clients[0]->clientNum, view.timeMs());
                view.frame();
                const auto& uh = view.playerUseHint();
                if (!uh.weapon.empty()) {
                    ++shown;
                    int32_t psWeapon = 0;
                    std::memcpy(&psWeapon, snap->ps.data() + 212, 4);
                    const std::string cur = netgame::weaponNameFromList(g.clients[0]->configstrings, psWeapon);
                    if (uh.text.empty() && uh.weapon != cur) {
                        ++bad;
                        std::cout << "hint without prompt: weapon " << uh.weapon << " current " << cur << "\n";
                    }
                }
                if (!uh.text.empty() && uh.weapon.empty()) ++bad;  // a prompt without its icon
                const std::string now = field(pa, "$weapon");
                if (now != held) ++swaps, held = now;
            };
            for (int i = 0; i < 2; ++i) step(true);  // down for two server frames, then up
            for (int i = 0; i < 20; ++i) step(false);
            CHECK(g.host.inventory(*pa).owned.count(item) == 1);
            CHECK(held == item);
            for (int i = 0; i < 20; ++i) step(false);  // the hint is the dropped weapon now
            for (int i = 0; i < 2; ++i) step(true);
            for (int i = 0; i < 20; ++i) step(false);
            g.cmds[0].buttons = 0;
            std::cout << "use presses: swaps " << swaps << ", hint frames " << shown << ", without prompt " << bad << ", weapon " << start << " -> " << held << "\n";
            CHECK(swaps == 2);
            CHECK(held == start);
            CHECK(shown > 0);
            CHECK(bad == 0);
        }
        // Out of touch range: the press takes what the use search picked, as the hint promised.
        for (const auto& e : g.host.entities())
            if (!e->obj->removed && e->classname.rfind("weapon_", 0) == 0) e->obj->removed = true;
        std::string far;
        for (const char* w : {"m1garand_mp", "mosin_nagant_mp", "enfield_mp", "springfield_mp"})
            if (g.host.weapon(w) && !g.host.inventory(*pa).owned.count(w)) { far = w; break; }
        CHECK(!far.empty());
        g.host.debugDropItem(far, {o[0] + 40, o[1], o[2] + 8}, {0, 0, 0});
        for (int i = 0; i < 20; ++i) g.frame();  // it lands first: the hint of a falling item says nothing about the item at rest
        bool farSeen = false;
        for (int i = 0; i < 20 && !farSeen; ++i) {
            g.aim(0, {o[0] + 40, o[1], o[2] + 2});
            g.frame();
            const auto fh = g.hintOf(0);
            farSeen = fh.first > 4 && netgame::weaponNameFromList(g.clients[0]->configstrings, fh.first - 4) == far;
        }
        CHECK(farSeen);
        for (int i = 0; i < 20 && !g.host.inventory(*pa).owned.count(far); ++i) { // press only while hinted (a press needs the hint of a frame before)
            const auto fh = g.hintOf(0);
            const bool hinted = fh.first > 4 && netgame::weaponNameFromList(g.clients[0]->configstrings, fh.first - 4) == far;
            g.cmds[0].buttons = int32_t(hinted && (i % 2) == 0 ? game::Button::Activate : 0);
            g.aim(0, {o[0] + 40, o[1], o[2] + 2});
            g.frame();
        }
        g.cmds[0].buttons = 0;
        for (int i = 0; i < 3; ++i) g.frame();
        std::cout << "use press out of touch range: weapon " << field(pa, "$weapon") << "\n";
        CHECK(g.host.inventory(*pa).owned.count(far) == 1);
    }

    // A turret: alpha stands behind it (one of the spots around it whose direction is inside the arc).
    Entity* turret = nullptr;
    for (const auto& e : g.host.entities())
        if (!e->obj->removed && e->turret) { turret = e.get(); break; }
    std::cout << "turret " << (turret ? turret->classname : std::string("none")) << "\n";
    CHECK(turret);
    if (turret) {
        bool seen = false;
        const std::string tw = turret->turret->weapon;
        for (int k = 0; k < 16 && !seen; ++k) {
            if (!g.placeNear(pa, turret, 40)) break;
            const game::Vec3 t = origin(turret);
            const float ang = float(k) * float(M_PI) / 8.0f;
            pa->obj->set("origin", Value(game::Vec3{t[0] + std::cos(ang) * 40, t[1] + std::sin(ang) * 40, t[2]}));
            for (int i = 0; i < 8 && !seen; ++i) {
                g.aim(0, {t[0], t[1], t[2] + 40});
                g.frame();
                const auto h = g.hintOf(0);
                seen = h.first > 4 && netgame::weaponNameFromList(g.clients[0]->configstrings, h.first - 4) == tw;
                if (seen) {
                    std::cout << "turret hint " << h.first << " '" << h.second << "'\n";
                    const auto* d = g.host.weapon(tw);
                    const auto u = d ? d->find("usehintstring") : decltype(d->end()){};
                    if (d && u != d->end() && !u->second.empty()) CHECK(h.second == u->second);
                }
            }
        }
        CHECK(seen);
        // A press of use gets on the picked turret; on it the hint is the weapon's drop hint.
        const game::Vec3 tp = origin(turret);
        for (int i = 0; i < 40 && !g.host.mpClientOnTurret(a); ++i) {
            if (g.host.mpState().clients[size_t(a)].useEntity == turret->number) g.cmds[0].buttons = int32_t((i % 2) ? game::Button::Activate : 0);
            else g.cmds[0].buttons = 0;
            g.aim(0, {tp[0], tp[1], tp[2] + 40});
            g.frame();
        }
        g.cmds[0].buttons = 0;
        for (int i = 0; i < 4; ++i) g.frame();
        std::cout << "use entity " << g.host.mpState().clients[size_t(a)].useEntity << " turret " << turret->number << "\n";
        CHECK(g.host.mpClientOnTurret(a));
        const auto* d = g.host.weapon(tw);
        const auto dh = d ? d->find("drophintstring") : decltype(d->end()){};
        const auto h = g.hintOf(0);
        std::cout << "on turret " << g.host.mpClientOnTurret(a) << " hint " << h.first << " '" << h.second << "'\n";
        if (d && dh != d->end() && !dh->second.empty()) CHECK(h.first > 4 && h.second == dh->second);
        // The turret holds the client behind the gun while he turns, and puts him down on release: his movement
        // state goes on from there (no cleared player state outside a spawn).
        const int clears = g.game.stateClears;
        const game::Vec3 before = origin(g.host.mpClientEntity(a));
        for (int i = 0; i < 20; ++i) {
            g.cmds[0].buttons = 0;
            g.cmds[0].angles[1] = int32_t(std::lround((10.0f + float(i)) * 65536.0f / 360.0f)) & 0xffff;
            g.frame();
        }
        const game::Vec3 after = origin(g.host.mpClientEntity(a));
        std::cout << "turret turn moved " << std::fabs(after[0] - before[0]) + std::fabs(after[1] - before[1]) << " clears " << g.game.stateClears - clears << "\n";
        CHECK(g.game.stateClears == clears);
        for (int i = 0; i < 40 && g.host.mpClientOnTurret(a); ++i) {
            g.cmds[0].buttons = int32_t((i % 2) ? game::Button::Activate : 0);
            g.frame();
        }
        g.cmds[0].buttons = 0;
        for (int i = 0; i < 5; ++i) g.frame();
        CHECK(!g.host.mpClientOnTurret(a));
        CHECK(g.game.stateClears == clears);
    }
    for (const auto& e : g.host.vm().errors()) std::cerr << "dm hints script error: " << e << "\n";
}

// ---------------------------------------------------------------------------------------------------------------
// The own shots of a network client (docs/spec/net.md section 13 "Shot direction and spread", "Bullet hit events").

float angleBetween(const game::Vec3& a, const game::Vec3& b) {
    const double cx = double(a[1]) * b[2] - double(a[2]) * b[1], cy = double(a[2]) * b[0] - double(a[0]) * b[2],
                 cz = double(a[0]) * b[1] - double(a[1]) * b[0];
    const double dot = double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2];
    return float(std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz), dot) * 180.0 / M_PI);
}
game::Vec3 viewForward(float pitch, float yaw) {
    const float pr = pitch * float(M_PI) / 180.0f, yr = yaw * float(M_PI) / 180.0f;
    return {std::cos(pr) * std::cos(yr), std::cos(pr) * std::sin(yr), -std::sin(pr)};
}
std::string lowerName(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// A network client run as iw2view runs one: the snapshots applied to a remote World, the own weapon predicted on every
// command, the recoil's view kick in the command angles and the predicted shots fired with netgame::fireShot.
struct Shooter {
    net::GameClient& gc;
    const fs::Vfs& vfs;
    World view;
    netgame::RemoteView rv;
    game::PlayerWeapon pweapon;
    game::PlayerState ps;
    netgame::Predictor predictor;
    netgame::PredictedWeapon predicted;
    netgame::NetWeaponSelection selection;
    std::string weaponSelect;
    game::RecoilKick recoil;
    int predictorGamestate = -1, lastSnapMsg = -1;
    int64_t lastFrameMs = 0, lastWorldMs = 0;
    // The input of the next frame: the view without the kick, the buttons and the move.
    float pitch = 0, yaw = 0;
    uint32_t buttons = 0;
    float forward = 0, right = 0;
    int shifted = -1;         // a player (its slot in the view world) drawn away from its place by `shift`
    game::Vec3 shift{0, 0, 0};
    // What the client saw.
    std::vector<World::FiredBullet> bullets;  // the predicted bullets
    std::vector<float> sentKick;              // per predicted shot: how far the kick turned the view its command carried, degrees
    int bloodSnapshots = 0;      // snapshots whose events drew a flesh impact
    int bloodWithoutMarker = 0;  // ... without a new hit marker in the same snapshot
    int markers = 0;             // snapshots that started the hit marker
    int markersWithoutBlood = 0;
    int predictedFlesh = 0;      // flesh impacts drawn by the prediction itself
    int64_t markerStart = -1;    // the server time the hit marker's fade last started at
    // A client that uses the spread seed (docs/spec/net.md section 13 "Spread check"): Against turns the view of every
    // command against the point a shot of its next command would get; Pick takes, of the six milliseconds from its
    // clock's time on, the command time whose point lies nearest the middle.
    enum class SeedUse { None, Against, Pick };
    SeedUse seedUse = SeedUse::None;
    int sentTime = 0, plannedTime = 0;
    std::array<float, 2> meant{};                 // the view the last command would have carried without the turn
    std::vector<std::array<float, 2>> meantAim;   // per predicted shot: the view its player meant it to be fired along

    Shooter(net::GameClient& client, fs::Vfs& files) : gc(client), vfs(files), view(files, "mp_toujane", true) {
        view.vm().setLoopGuardIterations(200000u);
        view.cvars["mapname"] = "mp_toujane";
        view.mpStartRemote();
        std::vector<std::string> menus;
        for (int i = netgame::kMenuConfigstrings; gc.configstrings.count(i); ++i) menus.push_back(gc.configstrings[i]);
        view.mpSetMenuNames(std::move(menus));
        view.firedBulletLog = &bullets;
        // The client's own weapon as iw2view keeps it (its syncWeapon).
        World* w = &view;
        pweapon.lookup = [w](const std::string& n) { return w->weapon(n); };
        pweapon.mpAnimRates = true;
        const fs::Vfs* fsys = &vfs;
        pweapon.animLength = [fsys](const std::string& n) {
            static std::map<std::string, std::optional<assets::XAnim>> cache;
            if (n.empty()) return 0.0f;
            auto [it, inserted] = cache.try_emplace(lowerName(n));
            if (inserted) {
                try {
                    if (const auto d = fsys->read("xanim/" + lowerName(n))) it->second = assets::parseXAnim(*d);
                } catch (const std::exception&) {
                }
            }
            return it->second && !it->second->looping ? it->second->length() : 0.0f;
        };
        pweapon.findOffhand = [w](const std::string& cls) { return w->playerOffhandFor(cls); };
        pweapon.binocularDef = [w]() { return w->binocularWeapon(); };
        auto key = [w](const std::string& weapon, const char* k) {
            const auto* d = w->weapon(weapon);
            const auto it = d ? d->find(k) : decltype(d->end()){};
            return d && it != d->end() ? it->second : std::string();
        };
        pweapon.readAmmo = [w, key](const std::string& n) -> std::optional<std::pair<int, int>> {
            if (!w->player()) return std::nullopt;
            game::Inventory& inv = w->inventory(*w->player());
            const std::string k = lowerName(n);
            if (!inv.owned.count(k)) return std::nullopt;
            return std::make_pair(inv.clip[key(k, "clipname")], inv.ammo[key(k, "ammoname")]);
        };
        pweapon.writeAmmo = [w, key](const std::string& n, int clip, int stock) {
            if (!w->player()) return;
            game::Inventory& inv = w->inventory(*w->player());
            const std::string k = lowerName(n);
            if (!inv.owned.count(k)) return;
            inv.clip[key(k, "clipname")] = clip;
            inv.ammo[key(k, "ammoname")] = stock;
        };
    }

    game::Vec3 eye() const { return {ps.origin[0], ps.origin[1], ps.origin[2] + ps.viewHeight}; }
    void aimAt(const game::Vec3& at) {
        const game::Vec3 e = eye();
        const float dx = at[0] - e[0], dy = at[1] - e[1], dz = at[2] - e[2];
        yaw = std::atan2(dy, dx) * 180.0f / float(M_PI);
        pitch = -std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * 180.0f / float(M_PI);
    }

    // One client frame at the real time `now`.
    void frame(int64_t now) {
        gc.poll(now, 1);
        for (const std::string& sc : gc.takeServerCommands()) {
            const auto tok = net::tokenize(sc);
            if (!tok.empty() && tok[0] == "a") netgame::NetWeaponSelection::serverCommand(tok, gc.configstrings, weaponSelect);
        }
        if (gc.state() < net::ClientState::Primed) return;
        for (const auto& [n, val] : netgame::RemoteView::syncedDvars(gc.configstrings)) view.cvars[n] = val;
        const net::ClientSnapshot *a = nullptr, *b = nullptr;
        float frac = 0;
        if (gc.interpolation(gc.renderTime(now), a, b, frac)) {
            auto players = netgame::RemoteView::players(*a, *b, frac, gc.clientNum, gc.configstrings);
            for (auto& p : players)
                if (p.client == shifted)
                    for (size_t k = 0; k < 3; ++k) p.origin[k] += shift[k];
            view.mpSetRemotePlayers(players);
        }
        // The newest snapshot: the HUD with the hit marker and the event entities with the hits of the own shots.
        const net::ClientSnapshot* last = gc.latest();
        const bool newSnap = last && last->messageNum != lastSnapMsg;
        if (last) {
            lastSnapMsg = last->messageNum;
            const int flesh = view.stats.fleshImpacts;
            const int64_t offset = view.timeMs() - last->serverTime;  // the HUD's times are shifted by it
            rv.apply(view, *last, gc.configstrings, gc.clientNum, view.timeMs(), &predicted.ammo);
            rv.playerEvents(view, *last, gc.configstrings, gc.clientNum);
            const int blood = view.stats.fleshImpacts - flesh;
            bool marker = false;
            if (newSnap) {
                int64_t start = -1;
                for (const auto& h : view.hudElems()) {
                    if (!h || h->get("$shader").toString() != "damage_feedback") continue;
                    if (const Value fs = h->get("$fadestart"); fs.isNumber()) start = int64_t(std::llround(fs.asFloat())) - offset;
                }
                marker = start >= 0 && start != markerStart;
                if (start >= 0) markerStart = start;
            }
            if (blood > 0) {
                ++bloodSnapshots;
                if (!marker) ++bloodWithoutMarker;
            }
            if (marker) {
                ++markers;
                if (blood == 0) ++markersWithoutBlood;
            }
        }
        if (now - lastWorldMs >= 50) {
            lastWorldMs = now;
            view.frame();
        }
        (void)view.takeMpObituaries();
        (void)view.takeFxEvents();
        (void)view.takeTracerEvents();
        const float dt = lastFrameMs ? float(now - lastFrameMs) / 1000.0f : 0.01f;
        lastFrameMs = now;
        Entity* pl = view.player();

        // The command and the prediction (iw2view's sendNetCommand): the view with the kick the recoil has now.
        int weaponByte = 0;
        for (int wi = 1; wi <= netgame::kWeaponConfigstringCount && !weaponSelect.empty(); ++wi)
            if (netgame::weaponNameFromList(gc.configstrings, wi) == weaponSelect) {
                weaponByte = wi;
                break;
            }
        auto kv = netgame::kickedView(pitch, yaw, recoil.viewKick());
        const float carried = angleBetween(viewForward(pitch, yaw), viewForward(kv[0], kv[1]));
        int commandTime = gc.commandTime(now);
        const std::array<float, 2> meantBefore = meant;  // the shot of this command is fired along the view before it
        meant = kv;
        if (seedUse != SeedUse::None) {
            if (plannedTime > sentTime) commandTime = plannedTime;
            commandTime = std::max(commandTime, sentTime + 1);
            plannedTime = 0;
            if (seedUse == SeedUse::Pick) {
                int best = commandTime;
                for (int k = 1; k < 6; ++k)
                    if (netgame::spreadDiscPoint(netgame::shotSpreadSeed(commandTime + k, 0)).radius <
                        netgame::spreadDiscPoint(netgame::shotSpreadSeed(best, 0)).radius)
                        best = commandTime + k;
                commandTime = best;
            } else {
                plannedTime = commandTime + 10;  // its next frame's command
                const float deg = view.weaponFireSpread(pweapon.name(), ps.viewHeight, ps.aimSpread, pweapon.adsFrac());
                const auto o = netgame::spreadTurn(netgame::spreadDiscPoint(netgame::shotSpreadSeed(plannedTime, 0)), deg);
                kv = {kv[0] - o[0], kv[1] - o[1] / std::cos(kv[0] * float(M_PI) / 180.0f)};
            }
        }
        sentTime = commandTime;
        const net::UserCmd uv = netgame::makeUserCmd(commandTime, buttons, forward, right, kv[0], kv[1], weaponByte);
        gc.sendCommand(last ? netgame::viewCommand(uv, last->ps) : uv, now);
        bool dead = true;
        if (last) {
            const netgame::PsFields f = netgame::readPs(last->ps);
            const bool following = netgame::RemoteView::following(*last);
            dead = f.pmType != 0 || following;
            const netgame::WeaponMove wm = netgame::weaponMoveOf(pweapon);
            if (predictorGamestate != gc.gamestates) {
                predictorGamestate = gc.gamestates;
                predictor.reset();
                predicted.clear();
            }
            if (newSnap && pl && !following) {
                game::Inventory& inv = view.inventory(*pl);
                predicted.snapshot(f, netgame::weaponNameFromList(gc.configstrings, f.weapon), pweapon, inv.clip, inv.ammo);
            }
            ps = predictor.predict(view.collision(), f, following ? std::vector<net::UserCmd>{} : gc.commandsAfter(f.commandTime), &wm,
                                   now, pl ? pl->number : -1);
            if (netgame::viewInputIgnored(f.pmType)) pitch = f.viewangles[0], yaw = f.viewangles[1];
        }
        if (!pl) return;

        // The weapon (syncWeapon, the weapon step of the command just sent, the recoil and the shots).
        if (pl->obj->get("$weapontaken").truthy()) {
            pl->obj->set("$weapontaken", Value());
            pweapon.weaponTaken();
        }
        const Value held = pl->obj->get("$weapon");
        const std::string name = held.isString() && !held.asString().empty() && held.asString() != "none" ? held.asString() : std::string();
        if (last) selection.snapshot(netgame::readPs(last->ps).pmType, gc.gamestates, name, view.inventory(*pl).owned, weaponSelect);
        if (!pweapon.equipped() && !pweapon.holstered())
            if (const auto* def = view.weapon(weaponSelect)) pweapon.equip(weaponSelect, *def);
        game::PlayerWeapon::Input wi;
        wi.fire = (buttons & game::Button::Attack) != 0;
        wi.ads = ps.ads;
        wi.weapon = weaponSelect;
        wi.holster = game::moveLowersWeapon(ps, false);
        wi.proneMoving = ps.stance == game::Stance::Prone && (forward != 0 || right != 0);
        wi.dead = dead;
        if (wi.proneMoving || pweapon.stateNumber() == 10 || pweapon.stateNumber() == 11) ps.aimSpread = 255.0f;
        game::Inventory& inv = view.inventory(*pl);
        const net::UserCmd* cmd = gc.lastCommand();
        const int shots = cmd ? predicted.command(cmd->serverTime, wi, pweapon, inv.clip, inv.ammo) : 0;
        if (game::writesHeldWeapon(pweapon, weaponSelect)) pl->obj->set("$weapon", Value(pweapon.name()));
        for (const auto& e : pweapon.takeEvents())
            if (e.kind == game::PlayerWeapon::Event::WeaponRaised) ps.aimSpread = e.alt ? std::max(ps.aimSpread, 128.0f) : 255.0f;
        (void)pweapon.takeSounds();
        const auto number = [&](const char* k) { return pweapon.number(k); };
        recoil.update(number, int(std::min(dt, 0.1f) * 1000.0f), true, pweapon.adsFrac());
        {
            game::HipSpread hs;
            hs.fireAdd = pweapon.number("hipSpreadFireAdd");
            for (int i = 0; i < shots; ++i) game::addFireSpread(ps, hs, pweapon.adsFrac());
        }
        for (int i = 0; i < shots; ++i) recoil.fire(number, pweapon.adsFrac(), pweapon.reducedKick());
        const int flesh = view.stats.fleshImpacts;
        for (int i = 0; i < shots; ++i) {
            const bool lastShot = pweapon.clip() == 0 && i == shots - 1;
            const auto push = netgame::fireShot(view, *pl, pweapon.name(), ps, predictor.shotAim(), cmd->serverTime, i, lastShot, pweapon.adsFrac(), true);
            for (size_t k = 0; k < 3; ++k) ps.velocity[k] -= push[k];
            sentKick.push_back(carried);
            meantAim.push_back(meantBefore);
        }
        predictedFlesh += view.stats.fleshImpacts - flesh;
        if (cmd && !wi.dead) predictor.noteAimSpread(cmd->serverTime, ps.aimSpread);
        view.setPlayerOrigin({ps.origin[0], ps.origin[1], ps.origin[2]}, {0, yaw, 0});
    }
};

// One server frame after five frames of the shooter's client, 10 ms apart, each with the input `input` sets. The
// server reads every command when it comes and sends the shooter its snapshots between the game frames (docs/spec/net.md
// section 10 "Snapshot rate"), as iw2server does.
template <class Input>
void stepShooter(Game& g, Shooter& sh, Input&& input) {
    for (int k = 0; k < 5; ++k) {
        input();
        sh.frame(g.now - 40 + k * 10);
        if (k < 4) g.server.poll(g.now - 40 + k * 10, 0);
    }
    g.frame();
}

// The bullets of the two sides joined by their spread seed (the command's time and the shot's number in it): the widest
// angle between a predicted bullet and the server's, and the farthest their start points lie apart.
struct BulletJoin {
    int joined = 0, clientOnly = 0, serverOnly = 0;
    float angle = 0, start = 0;
};
BulletJoin joinBullets(const std::vector<World::FiredBullet>& client, size_t clientFrom, const std::vector<World::FiredBullet>& server,
                       size_t serverFrom, int serverShooter) {
    std::multimap<int64_t, const World::FiredBullet*> bySeed;
    for (size_t i = serverFrom; i < server.size(); ++i)
        if (server[i].shooter == serverShooter && server[i].seed >= 0) bySeed.emplace(server[i].seed, &server[i]);
    BulletJoin out;
    for (size_t i = clientFrom; i < client.size(); ++i) {
        const World::FiredBullet& c = client[i];
        const auto it = bySeed.find(c.seed);
        if (it == bySeed.end()) {
            ++out.clientOnly;
            continue;
        }
        const World::FiredBullet& s = *it->second;
        ++out.joined;
        out.angle = std::max(out.angle, angleBetween({c.end[0] - c.start[0], c.end[1] - c.start[1], c.end[2] - c.start[2]},
                                                     {s.end[0] - s.start[0], s.end[1] - s.start[1], s.end[2] - s.start[2]}));
        out.start = std::max(out.start, std::sqrt((c.start[0] - s.start[0]) * (c.start[0] - s.start[0]) +
                                                  (c.start[1] - s.start[1]) * (c.start[1] - s.start[1]) +
                                                  (c.start[2] - s.start[2]) * (c.start[2] - s.start[2])));
        bySeed.erase(it);
    }
    out.serverOnly = int(bySeed.size());
    return out;
}

void ownShots(fs::Vfs& vfs) {
    Game g(vfs, "dm");
    g.host.mpAutoJoin(0);
    if (!g.open()) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int a = g.connect("alpha");
    const int b = g.connect("bravo");
    CHECK(a > 0 && b > 0 && a != b);
    if (a <= 0 || b <= 0) return;
    g.host.mpAutoJoin(a, "mp40_mp", "axis");
    g.host.mpAutoJoin(b);
    for (int i = 0; i < 10; ++i) g.frame();
    Shooter sh(*g.clients[0], vfs);
    g.external = 0;
    std::vector<World::FiredBullet> served;
    g.host.firedBulletLog = &served;
    const auto idle = [&] {
        sh.buttons = 0;
        sh.forward = sh.right = 0;
    };
    for (int i = 0; i < 60; ++i) stepShooter(g, sh, idle);
    Entity* ae = g.host.mpClientEntity(a);
    Entity* be = g.host.mpClientEntity(b);
    CHECK(ae && be && field(ae, "sessionstate") == "playing" && field(be, "sessionstate") == "playing");
    CHECK(sh.pweapon.name() == "mp40_mp" && sh.pweapon.clip() == 32);
    std::cout << "shooter weapon " << sh.pweapon.name() << " clip " << sh.pweapon.clip() << " state " << sh.pweapon.stateNumber() << "\n";
    if (!ae || !be) return;

    // 1. The direction (the join test): a whole magazine in one burst while the view turns and the player strafes for a part
    //    of it. Every predicted bullet is the server's: the same direction within 0.5 degrees, from the same eye.
    {
        const size_t served0 = served.size(), fired0 = sh.bullets.size(), kick0 = sh.sentKick.size();
        const float yaw0 = sh.yaw;
        int frames = 0;
        const auto burst = [&] {
            ++frames;
            sh.buttons = game::Button::Attack;
            sh.yaw = yaw0 + 0.2f * float(frames);  // 20 degrees a second
            sh.pitch = 5.0f * std::sin(float(frames) * 0.02f);
            sh.forward = 0;
            sh.right = frames > 120 && frames < 260 ? 1.0f : 0.0f;
        };
        for (int i = 0; i < 120 && sh.pweapon.clip() > 0; ++i) stepShooter(g, sh, burst);
        for (int i = 0; i < 10; ++i) stepShooter(g, sh, idle);
        const BulletJoin j = joinBullets(sh.bullets, fired0, served, served0, ae->number);
        float kick = 0;
        for (size_t i = kick0; i < sh.sentKick.size(); ++i) kick = std::max(kick, sh.sentKick[i]);
        std::cout << "burst: predicted " << sh.bullets.size() - fired0 << " joined " << j.joined << " client only " << j.clientOnly
                  << " server only " << j.serverOnly << "; widest angle " << j.angle << " deg, start apart " << j.start
                  << "; the view kick in the commands up to " << kick << " deg\n";
        CHECK(j.joined >= 30);
        CHECK(j.clientOnly == 0 && j.serverOnly == 0);
        CHECK(j.angle <= 0.5f);
        CHECK(j.start <= 1.0f);
        // The rule before fired the server's bullet along the command without the kick and the client's along the kicked
        // view: this burst would have put them that far apart.
        CHECK(kick > 3.0f);
    }

    // 2. Blood and the hit marker: the flesh impact of an own shot is the server's event, in the snapshot of the marker.
    {
        for (int i = 0; i < 80; ++i) stepShooter(g, sh, idle);  // the magazine again
        CHECK(g.placeNear(ae, be, 200));
        for (int i = 0; i < 30; ++i) stepShooter(g, sh, idle);
        const game::Vec3 ao = origin(ae), bo = origin(be);
        float dx = bo[0] - ao[0], dy = bo[1] - ao[1];
        const float dl = std::max(1.0f, std::sqrt(dx * dx + dy * dy));
        // Where the client will draw the target in b) and c): 80 units across the line of fire, on a side the shooter sees.
        game::Vec3 aside{-dy / dl * 80.0f, dx / dl * 80.0f, 0.0f};
        const auto sees = [&](const game::Vec3& off) {
            const auto tr = g.host.collision().trace({ao[0], ao[1], ao[2] + 60}, {bo[0] + off[0], bo[1] + off[1], bo[2] + 40}, {0, 0, 0}, {0, 0, 0},
                                                   game::Contents::BulletMask, ae->number);
            return tr.fraction == 1 && !tr.startSolid;
        };
        if (!sees(aside)) aside = {-aside[0], -aside[1], 0.0f};
        CHECK(sees(aside));
        const int slot = netgame::RemoteView::worldSlot(b, a);
        int frames = 0;
        bool atPicture = true;  // aim at the target as the client draws it, else at its place on the server
        const auto fire = [&] {
            ++frames;
            be->obj->set("$demigod", Value(int32_t(1)));  // the target lives through it
            be->obj->set("health", Value(int32_t(100)));
            // Short bursts, so the kick comes back between them; the first after the view has settled on the target.
            sh.buttons = frames % 100 >= 20 && frames % 100 < 50 ? uint32_t(game::Button::Attack) : 0u;
            sh.forward = sh.right = 0;
            const game::Vec3 at = origin(atPicture ? sh.view.mpClientEntity(slot) : be);
            sh.aimAt({at[0], at[1], at[2] + 40.0f});
        };
        struct Seen { int blood, without, markers, markersAlone, predictedFlesh, predictedHits; };
        const auto seen = [&] {
            return Seen{sh.bloodSnapshots, sh.bloodWithoutMarker, sh.markers, sh.markersWithoutBlood, sh.predictedFlesh, sh.view.stats.predictedPlayerHits};
        };
        const auto phase = [&](const char* what) {
            const Seen s0 = seen();
            const int shots0 = int(sh.bullets.size());
            frames = 0;
            for (int i = 0; i < 60; ++i) stepShooter(g, sh, fire);
            for (int i = 0; i < 10; ++i) stepShooter(g, sh, idle);
            const Seen s1 = seen();
            const Seen d{s1.blood - s0.blood, s1.without - s0.without, s1.markers - s0.markers, s1.markersAlone - s0.markersAlone,
                         s1.predictedFlesh - s0.predictedFlesh, s1.predictedHits - s0.predictedHits};
            std::cout << what << ": shots " << int(sh.bullets.size()) - shots0 << ", snapshots with blood " << d.blood << " (without a marker "
                      << d.without << "), marker starts " << d.markers << " (without blood " << d.markersAlone
                      << "), hits the prediction saw " << d.predictedHits << " (flesh impacts it drew " << d.predictedFlesh << ")\n";
            return d;
        };
        // a) Both sides have the target in the line of fire.
        Seen d = phase("target in both lines");
        CHECK(d.blood > 0 && d.without == 0);
        CHECK(d.markers > 0 && d.markersAlone == 0);
        CHECK(d.predictedHits > 0 && d.predictedFlesh == 0);
        // b) The client draws it in the line, the server has it elsewhere (the picture is behind): the prediction hits, the
        //    server does not. Neither blood nor marker.
        sh.shifted = slot;
        sh.shift = aside;
        d = phase("target in the client's line only");
        CHECK(d.predictedHits > 0 && d.predictedFlesh == 0);
        CHECK(d.blood == 0 && d.markers == 0);
        // c) The client draws it off the line, the server has it in the line: blood and marker, both the server's.
        atPicture = false;
        d = phase("target in the server's line only");
        CHECK(d.predictedHits == 0 && d.predictedFlesh == 0);
        CHECK(d.blood > 0 && d.without == 0);
        CHECK(d.markers > 0 && d.markersAlone == 0);
        sh.shifted = -1;
    }

    // 3. The killcam of this client's kill (docs/spec/mp-hud.md "The recorded view state"): the record of a network client
    //    holds the view its commands carried, kick included, and says so; the followed player state takes the mark to the
    //    viewer, who then adds no kick of its own. The record of the host's own player has no kick in it.
    {
        be->obj->set("$demigod", Value(int32_t(0)));
        const int slot = netgame::RemoteView::worldSlot(b, a);
        const auto kill = [&] {
            sh.buttons = uint32_t(game::Button::Attack);
            sh.forward = sh.right = 0;
            if (Entity* puppet = sh.view.mpClientEntity(slot)) {
                const game::Vec3 at = origin(puppet);
                sh.aimAt({at[0], at[1], at[2] + 40.0f});
            }
        };
        for (int i = 0; i < 200 && field(be, "sessionstate") == "playing"; ++i) stepShooter(g, sh, kill);
        CHECK(field(be, "sessionstate") != "playing");
        const game::MpArchive* ar = g.host.mpArchive();
        const game::ArchivedFrame* newest = ar ? ar->frame(ar->count - 1) : nullptr;
        CHECK(newest && size_t(a) < newest->clients.size() && newest->clients[size_t(a)].kickInView);
        CHECK(newest && !newest->clients[0].kickInView);
        int followed = 0, marked = 0, viewMarked = 0;
        netgame::RemoteView krv;
        for (int i = 0; i < 240; ++i) {
            stepShooter(g, sh, idle);
            const net::ClientSnapshot* s = g.clients[1]->latest();
            if (!s || !netgame::RemoteView::following(*s)) {
                if (followed) break;
                continue;
            }
            ++followed;
            int32_t mark = 0;
            std::memcpy(&mark, s->ps.data() + netgame::kPsFollowKick, 4);
            marked += mark == netgame::kFollowKickInView;
            viewMarked += krv.killcamView(*s, *s, 1.0f, g.clients[1]->configstrings, int64_t(i) * 50).kickInView;
        }
        std::cout << "killcam of the kill: " << followed << " followed snapshots, " << marked << " with the kick mark, " << viewMarked
                  << " views that take the kick from the record\n";
        CHECK(followed > 0 && marked == followed && viewMarked == followed);
    }
    for (const auto& e : g.host.vm().errors()) std::cerr << "own shots script error: " << e << "\n";
}

// The server's spread check on real connections (docs/spec/net.md section 13 "Spread check"): a client run as iw2view
// runs one is never flagged, whatever it does with its view while it fires; one that turns its commands' views against
// the coming spread point, or picks its command times by their points, fires without spread and is flagged within a
// few magazines, and dropped when the server is set to.
void spreadCheckRuns(fs::Vfs& vfs) {
    Game g(vfs, "dm");
    g.host.mpAutoJoin(0);
    if (!g.open()) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int a = g.connect("alpha");
    CHECK(a > 0);
    if (a <= 0) return;
    g.host.mpAutoJoin(a, "mp40_mp", "axis");
    for (int i = 0; i < 10; ++i) g.frame();
    Shooter sh(*g.clients[0], vfs);
    g.external = 0;
    std::vector<World::FiredBullet> served;
    g.host.firedBulletLog = &served;
    const auto idle = [&] {
        sh.buttons = 0;
        sh.forward = sh.right = 0;
    };
    for (int i = 0; i < 60; ++i) stepShooter(g, sh, idle);
    Entity* ae = g.host.mpClientEntity(a);
    CHECK(ae && field(ae, "sessionstate") == "playing" && sh.pweapon.name() == "mp40_mp");
    if (!ae) return;
    const int slot = g.slotOf(a);
    const netgame::SpreadCheck* check = g.game.spreadCheck(slot);
    CHECK(check != nullptr);
    if (!check) return;
    using netgame::SpreadCheck;

    // One magazine fired with `input`, the next one loaded after it. Returns how far the server's bullets went from the
    // views the player meant them to be fired along: the median and the widest angle, degrees.
    struct Spread { float median = 0, widest = 0; int bullets = 0; };
    int frames = 0;
    const auto magazine = [&](const std::function<void()>& input) {
        const size_t served0 = served.size(), fired0 = sh.bullets.size();
        frames = 0;
        if (Entity* e = g.host.mpClientEntity(a))  // the stock never runs out
            for (auto& [name, rounds] : g.host.inventory(*e).ammo) rounds = std::max(rounds, 96);
        for (int i = 0; i < 120 && sh.pweapon.clip() > 0; ++i) stepShooter(g, sh, input);
        for (int i = 0; i < 80; ++i) stepShooter(g, sh, idle);
        std::map<int64_t, const World::FiredBullet*> bySeed;
        for (size_t i = served0; i < served.size(); ++i)
            if (served[i].shooter == ae->number) bySeed[served[i].seed] = &served[i];
        std::vector<float> off;
        for (size_t i = fired0; i < sh.bullets.size(); ++i) {
            const auto it = bySeed.find(sh.bullets[i].seed);
            if (it == bySeed.end()) continue;
            const World::FiredBullet& b = *it->second;
            off.push_back(angleBetween(viewForward(sh.meantAim[i][0], sh.meantAim[i][1]), {b.end[0] - b.start[0], b.end[1] - b.start[1], b.end[2] - b.start[2]}));
        }
        std::sort(off.begin(), off.end());
        return off.empty() ? Spread{} : Spread{off[off.size() / 2], off.back(), int(off.size())};
    };
    const float yaw0 = sh.yaw;
    const auto turning = [&] {  // the burst of ownShots: a turn of 20 degrees a second, a strafe for a part of it
        ++frames;
        sh.buttons = game::Button::Attack;
        sh.yaw = yaw0 + 0.2f * float(frames);
        sh.pitch = 5.0f * std::sin(float(frames) * 0.02f);
        sh.forward = 0;
        sh.right = frames > 120 && frames < 260 ? 1.0f : 0.0f;
    };
    const auto pulling = [&] {  // the sights pulled down against the recoil, with a hand that is not steady
        ++frames;
        sh.buttons = game::Button::Attack;
        sh.pitch = std::min(20.0f, 0.03f * float(frames)) + 0.4f * std::sin(float(frames) * 0.31f);
        sh.yaw = yaw0 + 0.6f * std::sin(float(frames) * 0.17f);
        sh.forward = sh.right = 0;
    };
    const auto steady = [&] {  // a still view
        ++frames;
        sh.buttons = game::Button::Attack;
        sh.pitch = 2.0f;
        sh.yaw = yaw0 + 30.0f;
        sh.forward = sh.right = 0;
    };
    const auto widest = [&] {
        float w = 0;
        for (int t = 0; t < SpreadCheck::kTests; ++t) {
            const SpreadCheck::Stat st = check->stat(t);
            w = std::max({w, st.z, st.zAll});
        }
        return w;
    };

    // 0. Switched off: nothing is counted.
    g.host.cvars["sv_spreadCheck"] = "0";
    (void)magazine(turning);
    CHECK(check->shots() == 0);
    g.host.cvars["sv_spreadCheck"] = "1";

    // 1. The honest client: six magazines, turning and strafing, pulling down, holding still. Never flagged; its
    //    bullets have the weapon's spread.
    Spread honest;
    for (int m = 0; m < 6; ++m) {
        const Spread sp = magazine(m % 3 == 0 ? std::function<void()>(turning) : m % 3 == 1 ? std::function<void()>(pulling) : std::function<void()>(steady));
        honest.median = std::max(honest.median, sp.median);
        honest.widest = std::max(honest.widest, sp.widest);
        honest.bullets += sp.bullets;
    }
    std::cout << "honest client: " << check->shots() << " shots counted, " << check->flags() << " flags, widest sum " << widest() << " (limit "
              << SpreadCheck::kFlagZ << "); its bullets up to " << honest.widest << " deg from the view (median of a magazine up to " << honest.median
              << ")\n";
    CHECK(check->shots() >= 150 && honest.bullets >= 150);
    CHECK(check->flags() == 0);
    CHECK(widest() < SpreadCheck::kFlagZ);
    CHECK(honest.widest > 2.0f);

    // 2. The view turned against the coming point: the bullets go where the player's view points, and the turns give
    //    the client away.
    {
        sh.seedUse = Shooter::SeedUse::Against;
        const int shots0 = check->shots();
        Spread used;
        int magazines = 0;
        while (check->flags() == 0 && magazines < 10) {
            const Spread sp = magazine(turning);
            used.median = std::max(used.median, sp.median);
            used.widest = std::max(used.widest, sp.widest);
            ++magazines;
        }
        std::cout << "view against the point: flagged after " << check->shots() - shots0 << " shots (" << magazines << " magazines); its bullets up to "
                  << used.widest << " deg from the meant view (median up to " << used.median << ")\n";
        // (The recoil's kick is in the same views and turns them more than the points do: it takes a few magazines.)
        CHECK(check->flags() == 1);
        CHECK(magazines <= 8);
        CHECK(used.median < 0.25f * honest.median);
        sh.seedUse = Shooter::SeedUse::None;
    }

    // 3. The command time picked by its point: the points lie near the middle. With sv_spreadCheck 2 the flagged client
    //    is dropped at the next game frame.
    {
        std::vector<int> dropped;
        g.game.dropClient = [&](int s, const std::string& reason) {
            dropped.push_back(s);
            g.server.dropClient(s, reason);
        };
        g.host.cvars["sv_spreadCheck"] = "2";
        sh.seedUse = Shooter::SeedUse::Pick;
        const int shots0 = check->shots(), flags0 = check->flags();
        Spread used;
        int magazines = 0, shots = 0;
        while (dropped.empty() && magazines < 6) {
            const Spread sp = magazine(steady);
            used.median = std::max(used.median, sp.median);
            ++magazines;
            if (const netgame::SpreadCheck* c = g.game.spreadCheck(slot)) shots = c->shots() - shots0;
            else break;
        }
        std::cout << "command time picked: dropped after " << magazines << " magazines (" << shots << " shots counted before the last); its bullets' median up to "
                  << used.median << " deg from the meant view\n";
        CHECK(dropped.size() == 1 && dropped[0] == slot);
        CHECK(magazines <= 4);
        CHECK(g.game.spreadCheck(slot) == nullptr || g.game.spreadCheck(slot)->flags() > flags0);
        CHECK(used.median < 0.5f * honest.median);
        CHECK(g.game.slots().count(slot) == 0);
    }
    for (const auto& e : g.host.vm().errors()) std::cerr << "spread check script error: " << e << "\n";
}

} // namespace

int main(int argc, char** argv) {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    const std::string only = argc > 1 ? argv[1] : "";
    if (only.empty() || only == "dm") dm(vfs);
    if (only.empty() || only == "sd") sd(vfs);
    if (only.empty() || only == "hints") dmHints(vfs);
    if (only.empty() || only == "shots") ownShots(vfs);
    if (only.empty() || only == "check") spreadCheckRuns(vfs);
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "mpnetcombat: ok\n";
    return failures ? 1 : 0;
}
