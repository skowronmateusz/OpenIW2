// Getting on a map machine gun (docs/spec/mp-players.md "The gunner's place", docs/spec/mp-bots.md "Turrets"). Headless, on
// mp_carentan (dm, a dedicated server's world), for each of its three guns:
//   - a bot that wants to jump in the frame it presses use still gets on from the ground and is put at the gun: on the
//     floor behind it, in the gun's stance, its legs in the turret animation, for a whole sweep of the gun;
//   - its eye is the gun's tag_player (what a client following it is shown);
//   - another client standing in the gunner's place, jumping there and leaving does not lift the gunner off the floor;
// for the MG42 in the upstairs window (-495 1895 175):
//   - a bot on the wall top beside the gun, on its way to it, does not get on from up there but from the floor behind it;
//   - on the gun it fires at an enemy it has a clear line to from the muzzle, and never at one behind a wall;
// and for a network client: a use press together with a jump does not get him on (he has left the ground when the use
// tests the gun); a press after he has landed does, and puts him at the gun. Needs IW2_MAIN.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/collision.h"
#include "game/mpbots.h"
#include "game/mpplayers.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/server.h"
#include "netgame/netmove.h"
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
using game::Vec3;
using game::World;
using script::Value;

constexpr const char* kMap = "mp_carentan";
constexpr uint32_t kPointMask = 0x2810011u; // the point trace that sets a gunner on the ground

Entity* byNumber(World& w, int n) {
    for (const auto& e : w.entities())
        if (e->number == n) return e.get();
    return nullptr;
}
Vec3 originOf(const Entity* e) { return e->obj->get("origin").asVector(); }
float flat(const Vec3& a, const Vec3& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); }
float dist(const Vec3& a, const Vec3& b) { return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]); }
// How far the point is above the ground below it.
float aboveGround(World& w, const Vec3& o, int skip) {
    const game::TraceResult tr = w.collision().trace(Vec3{o[0], o[1], o[2] + 10.0f}, Vec3{o[0], o[1], o[2] - 190.0f}, {0, 0, 0}, {0, 0, 0}, kPointMask, skip);
    return 200.0f * tr.fraction - 10.0f;
}

struct Scene {
    std::unique_ptr<World> w;
    int bot = -1, human = -1;
    Entity* be = nullptr;
    game::MpBot* mb = nullptr;
};

Scene makeScene(const fs::Vfs& vfs, bool combat) {
    Scene s;
    s.w = std::make_unique<World>(vfs, kMap, true);
    World& w = *s.w;
    w.vm().setLoopGuardIterations(200000u);
    w.cvars["mapname"] = kMap;
    w.cvars["scr_dm_timelimit"] = "0";
    w.mpSetDedicated();
    w.mpStart("dm");
    s.human = w.mpConnect("human");
    w.mpBegin(s.human);
    w.frame();
    s.bot = w.mpAddBot();
    CHECK(s.bot >= 0);
    if (s.bot < 0) return s;
    w.mpBotSetCombat(s.bot, combat);
    for (int i = 0; i < 40; ++i) w.frame();
    s.be = w.mpClientEntity(s.bot);
    s.mb = w.mpBot(s.bot);
    CHECK(s.be && s.mb && s.be->obj->get("sessionstate").toString() == "playing");
    return s;
}

void sendToTurret(World& w, game::MpBot& mb, const game::BotTurret& bt, int idx) {
    if (mb.detour.kind == game::BotDetour::Turret) return;
    mb.detour = {};
    mb.detour.kind = game::BotDetour::Turret;
    mb.detour.entity = bt.entity;
    mb.detour.turret = idx;
    mb.detour.pos = bt.usePos;
    mb.detour.radius = 12.0f;
    mb.detour.use = true;
    mb.detour.sinceMs = w.debugTimeMs();
    mb.detour.untilMs = w.debugTimeMs() + 20000;
}

// The checks of a bot on the gun, for `frames` frames.
void checkGunner(World& w, Scene& s, Entity& t, const std::string& what, int frames) {
    const Vec3 to = originOf(&t);
    float maxUp = -1e9f, minBelow = 1e9f, maxBelow = -1e9f, maxEyeOff = 0.0f, bodyEyeUp = -1e9f, minYaw = 1e9f, maxYaw = -1e9f;
    int posed = 0, counted = 0;
    for (int i = 0; i < frames && w.mpClientOnTurret(s.bot); ++i) {
        w.frame();
        if (!w.mpClientOnTurret(s.bot)) break;
        ++counted;
        const Vec3 o = originOf(s.be);
        maxUp = std::max(maxUp, std::fabs(aboveGround(w, o, s.be->number)));
        minBelow = std::min(minBelow, to[2] - o[2]);
        maxBelow = std::max(maxBelow, to[2] - o[2]);
        posed += w.mpTurretPoseNode(s.bot) > 0;
        minYaw = std::min(minYaw, t.turret->yaw), maxYaw = std::max(maxYaw, t.turret->yaw);
        CHECK(flat(o, to) > 20.0f && flat(o, to) < 60.0f);
        CHECK((w.mpState().clients[size_t(s.bot)].turretUse.eFlags & 0x300u) == 0x300u); // a stand gun: the stand stance
        Vec3 eye{}, ang{}, tagPlayer{};
        CHECK(w.mpClientView(s.bot, eye, ang) && w.mpTurretEye(t.number, nullptr, tagPlayer));
        maxEyeOff = std::max(maxEyeOff, dist(eye, tagPlayer));
        bodyEyeUp = std::max(bodyEyeUp, o[2] + 60.0f - tagPlayer[2]);
    }
    std::cout << what << ": " << counted << " frames on the gun, " << posed << " posed, at most " << maxUp << " off the ground, feet " << minBelow << ".." << maxBelow
              << " below the gun's origin, gun yaw " << minYaw << ".." << maxYaw << ", eye " << maxEyeOff << " from tag_player (the body's origin + 60 up to "
              << bodyEyeUp << " above it)\n";
    CHECK(counted >= frames - 1);
    CHECK(posed == counted);
    CHECK(maxUp < 2.0f);
    CHECK(minBelow > 15.0f && maxBelow < 45.0f);
    CHECK(maxEyeOff < 0.5f);
}

// Every gun: a bot with a jump wish pending when it presses use.
void jumpMount(const fs::Vfs& vfs, size_t idx, size_t& count) {
    Scene s = makeScene(vfs, false);
    if (!s.be || !s.mb) return;
    World& w = *s.w;
    const auto& turrets = w.mpBotTurrets();
    count = turrets.size();
    if (idx >= turrets.size()) return;
    const game::BotTurret bt = turrets[idx];
    Entity* t = byNumber(w, bt.entity);
    CHECK(t && t->turret && bt.node >= 0);
    if (!t || bt.node < 0) return;
    const Vec3 to = originOf(t);
    const std::string what = t->turret->weapon + " at " + std::to_string(int(to[0])) + " " + std::to_string(int(to[1])) + " " + std::to_string(int(to[2]));
    s.be->obj->set("origin", Value(bt.usePos));
    w.frame();
    int f = 0;
    for (; f < 20 * 15 && !w.mpClientOnTurret(s.bot); ++f) {
        sendToTurret(w, *s.mb, bt, int(idx));
        s.mb->wantJump = true; // a jump wished for (a stuck watch, a jump link of the path it was on)
        s.mb->wantJumpMs = w.debugTimeMs();
        w.frame();
    }
    CHECK(w.mpClientOnTurret(s.bot));
    if (!w.mpClientOnTurret(s.bot)) {
        std::cerr << what << ": the bot did not get on\n";
        return;
    }
    const Vec3 got = t->turret->savedOrigin; // where it got on (and is put back to)
    std::cout << what << ": got on after " << f << " frames at " << got[0] << " " << got[1] << " " << got[2] << ", " << aboveGround(w, originOf(s.be), s.be->number)
              << " above the ground in that frame\n";
    CHECK(game::botTurretAtPlace(bt.usePos, got));
    for (int i = 0; i < 20; ++i) w.frame();
    checkGunner(w, s, *t, what, 240);
}

// How far the point is above the world below it (no entities).
float aboveWorld(World& w, const Vec3& o, int skip) {
    const game::TraceResult tr = w.collision().trace(Vec3{o[0], o[1], o[2] + 1.0f}, Vec3{o[0], o[1], o[2] - 299.0f}, {0, 0, 0}, {0, 0, 0}, 1u, skip);
    return 300.0f * tr.fraction - 1.0f;
}

// Every gun: another client stands in the gunner's place (it walked into him after the gun's sweep slid the gunner's box
// against it), jumps there and leaves. The gunner stays on the floor: the original's point trace would set him on the other
// client's head, he rode up with it and hung in the air for good once it had left (seen in free play on mp_carentan).
void bodyUnder(const fs::Vfs& vfs, size_t idx) {
    Scene s = makeScene(vfs, false);
    if (!s.be || !s.mb) return;
    World& w = *s.w;
    const int other = w.mpAddBot();
    CHECK(other >= 0);
    if (other < 0) return;
    w.mpBotSetCombat(other, false);
    for (int i = 0; i < 20; ++i) w.frame();
    Entity* oe = w.mpClientEntity(other);
    const auto& turrets = w.mpBotTurrets();
    if (!oe || idx >= turrets.size()) return;
    const game::BotTurret bt = turrets[idx];
    Entity* t = byNumber(w, bt.entity);
    s.be->obj->set("origin", Value(bt.usePos));
    w.frame();
    for (int f = 0; f < 20 * 15 && !w.mpClientOnTurret(s.bot); ++f) {
        sendToTurret(w, *s.mb, bt, int(idx));
        oe->obj->set("origin", Value(Vec3{bt.usePos[0] + 400.0f, bt.usePos[1], bt.usePos[2] + 2000.0f}));
        w.frame();
    }
    CHECK(w.mpClientOnTurret(s.bot));
    if (!t || !w.mpClientOnTurret(s.bot)) return;
    s.mb->turretHoldMs = 120000;
    for (int i = 0; i < 20; ++i) w.frame();
    float maxUp = 0.0f;
    int frames = 0;
    for (int i = 0; i < 80 && w.mpClientOnTurret(s.bot); ++i) {
        const Vec3 g = originOf(s.be);
        // In the gunner's place, on the floor (frames 0..29), 40 up in a jump (30..49), then far away.
        const Vec3 at = i < 50 ? Vec3{g[0] - 4.0f, g[1], g[2] + (i < 30 ? 0.0f : 40.0f)} : Vec3{bt.usePos[0] + 400.0f, bt.usePos[1], bt.usePos[2] + 2000.0f};
        oe->obj->set("origin", Value(at));
        oe->velocity = {0, 0, 0};
        w.frame();
        if (!w.mpClientOnTurret(s.bot)) break;
        ++frames;
        maxUp = std::max(maxUp, aboveWorld(w, originOf(s.be), s.be->number));
    }
    std::cout << t->turret->weapon << " at " << int(bt.origin[0]) << " " << int(bt.origin[1]) << " " << int(bt.origin[2]) << ", a client in the gunner's place: "
              << frames << " frames, the gunner at most " << maxUp << " above the floor\n";
    CHECK(frames == 80);
    CHECK(maxUp < 2.0f);
}

// The MG42 in the upstairs window (-495 1895 175).
int upstairsGun(World& w) {
    const auto& turrets = w.mpBotTurrets();
    int best = -1;
    for (size_t i = 0; i < turrets.size(); ++i)
        if (dist(turrets[i].origin, Vec3{-495.0f, 1895.0f, 175.0f}) < 8.0f) best = int(i);
    return best;
}

void wallTop(const fs::Vfs& vfs) {
    Scene s = makeScene(vfs, false);
    if (!s.be || !s.mb) return;
    World& w = *s.w;
    const int idx = upstairsGun(w);
    CHECK(idx >= 0);
    if (idx < 0) return;
    const game::BotTurret bt = w.mpBotTurrets()[size_t(idx)];
    Entity* t = byNumber(w, bt.entity);
    // On the wall top beside the gun, at the gun's height: the use search offers the gun from here (behind it, on the ground).
    const Vec3 top{-512.3f, 1902.3f, 176.1f};
    s.be->obj->set("origin", Value(top));
    int f = 0, offeredUp = 0;
    for (; f < 20 * 25 && !w.mpClientOnTurret(s.bot); ++f) {
        sendToTurret(w, *s.mb, bt, idx);
        w.frame();
        if (!w.mpClientOnTurret(s.bot) && originOf(s.be)[2] > bt.usePos[2] + 18.0f && w.mpState().clients[size_t(s.bot)].useEntity == bt.entity) ++offeredUp;
    }
    CHECK(w.mpClientOnTurret(s.bot));
    if (!w.mpClientOnTurret(s.bot)) return;
    const Vec3 got = t->turret->savedOrigin;
    std::cout << "wall top: offered the gun on " << offeredUp << " frames up there; got on after " << f << " frames at " << got[0] << " " << got[1] << " " << got[2]
              << " (the place to use it from " << bt.usePos[0] << " " << bt.usePos[1] << " " << bt.usePos[2] << ")\n";
    CHECK(offeredUp > 0); // the place the test starts from is one the use would have taken
    CHECK(game::botTurretAtPlace(bt.usePos, got));
    for (int i = 0; i < 20; ++i) w.frame();
    checkGunner(w, s, *t, "wall top", 60);
}

// The bot on the upstairs MG42 fires only with a clear line from the muzzle.
void throughWall(const fs::Vfs& vfs) {
    Scene s = makeScene(vfs, true);
    if (!s.be || !s.mb) return;
    World& w = *s.w;
    const int idx = upstairsGun(w);
    if (idx < 0) return;
    const game::BotTurret bt = w.mpBotTurrets()[size_t(idx)];
    Entity* t = byNumber(w, bt.entity);
    w.mpAutoJoin(s.human);
    for (int i = 0; i < 10; ++i) w.frame();
    Entity* he = w.mpClientEntity(s.human);
    CHECK(he && he->obj->get("sessionstate").toString() == "playing");
    if (!he) return;
    const Vec3 far{bt.origin[0] - 3000.0f, bt.origin[1], bt.origin[2] + 2000.0f}; // out of the way while the bot gets on
    he->obj->set("origin", Value(far));
    s.be->obj->set("origin", Value(bt.usePos));
    w.frame();
    for (int f = 0; f < 20 * 15 && !w.mpClientOnTurret(s.bot); ++f) {
        sendToTurret(w, *s.mb, bt, idx);
        he->obj->set("origin", Value(far));
        w.frame();
    }
    CHECK(w.mpClientOnTurret(s.bot));
    if (!w.mpClientOnTurret(s.bot)) return;
    for (int i = 0; i < 20; ++i) {
        he->obj->set("origin", Value(far));
        w.frame();
    }
    // Places inside the arcs, 300..1500 units out: one the muzzle has no line to although the body's origin raised by the
    // view height has (where the bot once fired through the wall), and one in the open.
    Vec3 muzzle{}, tagPlayer{};
    CHECK(w.entityTagPosition(t->number, "tag_flash", muzzle) && w.mpTurretEye(t->number, nullptr, tagPlayer));
    const Vec3 bo = originOf(s.be), bodyEye{bo[0], bo[1], bo[2] + 60.0f};
    auto clear = [&](const Vec3& from, const Vec3& to) {
        return w.collision().trace(from, to, {0, 0, 0}, {0, 0, 0}, game::Contents::SightMaskNoCharacters, t->number).fraction >= 0.999f;
    };
    const game::NavGraph& nav = w.mpNav();
    const size_t mainCount = nav.mainCount ? nav.mainCount : nav.size();
    Vec3 hidden{}, open{};
    bool haveHidden = false, haveOpen = false;
    int seenOnlyFromBody = 0;
    float hiddenDist = 1e9f;
    for (int pass = 0; pass < 2; ++pass)
        for (size_t i = 0; i < mainCount; ++i) {
            const auto& q = nav.nodes[i];
            const Vec3 p{q[0], q[1], q[2]};
            const float d = flat(p, bt.origin);
            if (d < 300.0f || d > 1500.0f || !game::botTurretCovers(bt, p, -10.0f)) continue;
            bool muzzleAny = false, muzzleAll = true, eyeAny = false;
            for (float h : {12.0f, 40.0f, 62.0f}) {
                const Vec3 at{p[0], p[1], p[2] + h};
                const bool m = clear(muzzle, at);
                muzzleAny |= m, muzzleAll &= m;
                eyeAny |= clear(bodyEye, at);
            }
            if (pass == 0) { // the place in the open: the nearest with clear lines
                if (muzzleAll && clear(tagPlayer, Vec3{p[0], p[1], p[2] + 40.0f}) && (!haveOpen || d < flat(open, bt.origin))) open = p, haveOpen = true;
            } else if (!muzzleAny) { // behind a wall: the one nearest the place in the open
                seenOnlyFromBody += eyeAny;
                if (haveOpen && dist(p, open) < hiddenDist) hidden = p, haveHidden = true, hiddenDist = dist(p, open);
            }
        }
    std::cout << "upstairs MG42: " << seenOnlyFromBody << " places seen from the body's origin + 60 but not from the muzzle\n";
    CHECK(haveHidden && haveOpen);
    if (!haveHidden || !haveOpen) return;
    s.mb->turretHoldMs = 120000; // stays on the gun for the test
    auto stand = [&](const Vec3& p, int frames, int& shots, int& lost) {
        const int shots0 = t->turret->fireCount;
        lost = 0;
        for (int i = 0; i < frames && w.mpClientOnTurret(s.bot); ++i) {
            if (he->obj->get("sessionstate").toString() == "playing") {
                he->obj->set("origin", Value(p));
                he->velocity = {0, 0, 0};
                const Value h = he->obj->get("health");
                if (h.isNumber() && h.asInt() < 100) lost += 100 - h.asInt(), he->obj->set("health", Value(int32_t(100)));
            } else {
                lost += 100;
            }
            w.frame();
        }
        shots = t->turret->fireCount - shots0;
    };
    // In the open the bot fires and hits; once the enemy is behind the wall (and the second of fire at the place it left is
    // over) no shot is fired and nothing hits it.
    int shots = 0, lost = 0;
    stand(open, 300, shots, lost);
    std::cout << "upstairs MG42: enemy in the open at " << open[0] << " " << open[1] << " " << open[2] << ": " << shots << " shots, " << lost << " damage\n";
    CHECK(shots >= 5 && lost > 0);
    stand(hidden, 40, shots, lost);
    stand(hidden, 200, shots, lost);
    std::cout << "upstairs MG42: enemy behind the wall at " << hidden[0] << " " << hidden[1] << " " << hidden[2] << " (" << hiddenDist << " from there): " << shots
              << " shots, " << lost << " damage\n";
    CHECK(w.mpClientOnTurret(s.bot));
    CHECK(shots == 0 && lost == 0);
}

// A network client that presses use and jump in one command.
struct NetGame {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::unique_ptr<net::GameClient> client;
    uint32_t buttons = 0;
    float pitch = 0, yaw = 0;
    int64_t now = 1000;
    int late = 0; // frames in which the server reads no packet (the client's commands arrive with the next one's)

    explicit NetGame(fs::Vfs& vfs) : host(vfs, kMap, true), game(nullptr, "", "", 7, 8), server(game, 5) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = kMap;
        host.mpSetDedicated();
        host.mpStart("dm");
        game.setWorld(&host, kMap, "dm", 7);
        game.worldOwnedByHost = true;
        // The command hold of a bursty path dates the packets by the real clock; this test runs on a simulated one.
        server.commandPlayout = false;
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = kMap;
        server.info().gametype = "dm";
    }
    int connect(const std::string& name) {
        client = std::make_unique<net::GameClient>();
        client->name = name;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        client->connect(a, now);
        for (int i = 0; i < 200 && client->state() != net::ClientState::Active; ++i) frame();
        return client->state() == net::ClientState::Active ? client->clientNum : -1;
    }
    void frame() {
        if (client) {
            client->poll(now, 1);
            if (client->state() >= net::ClientState::Primed) {
                // The command carries the client's clock as a client's does. A time ahead of the level time + 200 is
                // clamped to it (docs/spec/net.md section 10, 0x80f5d2e), and of two such commands read before the same
                // server frame the second is not newer than the first and is not run at all, its buttons included.
                const net::UserCmd v = netgame::makeUserCmd(client->commandTime(now), buttons, 0.0f, 0.0f, pitch, yaw, 0);
                const net::ClientSnapshot* ls = client->latest();
                client->sendCommand(ls ? netgame::viewCommand(v, ls->ps) : v, now);
            }
            (void)client->takeServerCommands();
        }
        if (late > 0) {
            --late;
            host.frame();
        } else {
            server.poll(now, 0);
            host.frame();
            server.poll(now, 0);
        }
        now += 50;
    }
};

// A network client gets on the upstairs MG42: with use alone from the top of the wall beside the gun (the original offers the
// gun there too), or from the place after a press of use and jump in one command did not get him on (he had left the
// ground). Either way it ends up on the floor at the gun.
// With `late` the command with the press reaches the server a frame late, in one read with the next command (what the
// loopback does now and then on its own): both run, and the press still counts.
void netMount(fs::Vfs& vfs, bool fromWall, bool late) {
    NetGame g(vfs);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int gunner = g.connect("gunner");
    CHECK(gunner >= 0);
    if (gunner < 0) return;
    g.host.mpAutoJoin(gunner);
    for (int i = 0; i < 40; ++i) g.frame();
    Entity* pg = g.host.mpClientEntity(gunner);
    CHECK(pg != nullptr);
    if (!pg) return;
    const int idx = upstairsGun(g.host);
    CHECK(idx >= 0);
    if (idx < 0) return;
    const game::BotTurret bt = g.host.mpBotTurrets()[size_t(idx)];
    Entity* t = byNumber(g.host, bt.entity);
    const Vec3 to = originOf(t);
    const std::array<float, 3> start = fromWall ? std::array<float, 3>{-512.3f, 1902.3f, 176.1f} : bt.usePos;
    pg->obj->set("origin", Value(start));
    const Vec3 eye{start[0], start[1], start[2] + 60.0f};
    g.yaw = std::atan2(to[1] - eye[1], to[0] - eye[0]) * 180.0f / float(M_PI);
    g.pitch = -std::atan2(to[2] - eye[2], flat(to, eye)) * 180.0f / float(M_PI);
    for (int i = 0; i < 10; ++i) g.frame();
    if (fromWall) CHECK(originOf(pg)[2] > bt.usePos[2] + 25.0f); // still stands up on the wall
    g.buttons = fromWall ? game::Button::Activate : game::Button::Activate | game::Button::Jump;
    g.late = late ? 1 : 0;
    g.frame();
    g.buttons = 0;
    float up0 = 0.0f;
    for (int i = 0; i < 3; ++i) {
        g.frame();
        up0 = std::max(up0, aboveGround(g.host, originOf(pg), pg->number));
    }
    if (!fromWall) {
        // The use comes after the move of its command and tests the gun again (lnxded 0x80f65f0 after the move at 0x80f63de,
        // 0x812110c -> 0x810c358, which needs a ground entity): the jump of the same command has left the ground, so the
        // press does nothing. Once he has landed, use alone gets him on.
        CHECK(!g.host.mpClientOnTurret(gunner));
        for (int i = 0; i < 20; ++i) g.frame();
        g.buttons = game::Button::Activate;
        g.frame();
        g.buttons = 0;
        for (int i = 0; i < 3; ++i) g.frame();
    }
    CHECK(g.host.mpClientOnTurret(gunner));
    if (!g.host.mpClientOnTurret(gunner)) return;
    if (fromWall) CHECK(t->turret->savedOrigin[2] > bt.usePos[2] + 25.0f); // it did get on from up there
    for (int i = 0; i < 20; ++i) g.frame();
    const Vec3 o = originOf(pg);
    const float up = aboveGround(g.host, o, pg->number);
    std::cout << "network client, " << (fromWall ? "use from the wall top" : "use and jump in one command") << (late ? ", read a frame late: " : ": ") << up0 << " above the ground just after, " << up << " a second later, turret animation node "
              << g.host.mpTurretPoseNode(gunner) << ", " << flat(o, to) << " from the gun\n";
    CHECK(g.host.mpClientOnTurret(gunner));
    CHECK(g.host.mpTurretPoseNode(gunner) > 0);
    CHECK(std::fabs(up) < 2.0f);
    CHECK(flat(o, to) > 20.0f && flat(o, to) < 60.0f);
    CHECK(std::fabs(o[2] - bt.usePos[2]) < 4.0f); // on the floor behind the gun, not on the wall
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
    size_t count = 1;
    for (size_t i = 0; i < count; ++i) jumpMount(vfs, i, count);
    CHECK(count == 3);
    for (size_t i = 0; i < count; ++i) bodyUnder(vfs, i);
    wallTop(vfs);
    throughWall(vfs);
    for (const bool late : {false, true}) {
        netMount(vfs, false, late);
        netMount(vfs, true, late);
    }
    std::cout << (failures ? "mpturretmount_e2e: FAILED\n" : "mpturretmount_e2e: ok\n");
    return failures ? 1 : 0;
}
