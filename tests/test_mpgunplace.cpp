// The gunner's place in every situation (docs/spec/mp-players.md "The gunner's place", docs/spec/turrets.md
// "Multiplayer"). Headless over UDP: a dedicated server World (tdm), bots, a network client that plays (the "human") and a
// second network client that only watches (its RemoteView World draws the others as a client does). On every map turret
// of mp_carentan and on the first gun of every other stock map with mounted guns, a list of scenarios gets a bot or the
// human on the gun, and on every frame on it after the first two the gunner must:
//   - stand on the floor (his server origin within 2 units above the world below it),
//   - be posed by his turret animation, within 15..60 units of the gun (flat),
//   - be hit where he stands (a trace across his place stops on his body),
//   - be drawn by the watching client where the server has him;
// and after getting off (or dying, a restart, leaving) the gun is free, he stands on the floor, not inside the world or
// another player, and the gun can be used again. Needs IW2_MAIN and IW2_NAV_CACHE. IW2_GUNPLACE_MAPS (comma list)
// limits the maps.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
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
#include "netgame/remoteview.h"
#include "netgame/worldgame.h"

namespace {

using namespace iw2;
using game::Entity;
using game::Vec3;
using game::World;
using script::Value;

int failures = 0;
std::vector<std::string> results; // one line per scenario
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

constexpr uint32_t kWorldClip = 0x810011u; // the player clip mask without bodies
constexpr uint32_t kBody = 0x2000000u;

Vec3 originOf(const Entity* e) { return e->obj->get("origin").asVector(); }
float flat(const Vec3& a, const Vec3& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); }

struct Rig {
    std::string map;
    World host;
    netgame::WorldGame game;
    net::Server server;
    net::GameClient human, watcher;
    World view;
    netgame::RemoteView rv;
    uint32_t buttons = 0;
    float pitch = 0, yaw = 0;
    int64_t now = 1000;
    int humanNum = -1, watcherNum = -1;
    std::vector<int> bots;
    std::map<int, std::vector<std::pair<int, Vec3>>> history; // client -> (server time, origin) of the last frames

    Rig(fs::Vfs& vfs, const std::string& m) : map(m), host(vfs, m, true), game(nullptr, "", "", 7, 8), server(game, 5), view(vfs, m, true) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = map;
        host.cvars["scr_tdm_timelimit"] = "0";
        host.cvars["scr_tdm_scorelimit"] = "0";
        host.cvars["scr_forcerespawn"] = "1"; // the dead respawn without a button
        host.mpSetDedicated();
        host.mpStart("tdm");
        (void)host.mpNav();
        game.setWorld(&host, map, "tdm", 7);
        game.worldOwnedByHost = true;
        server.commandPlayout = false;
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = map;
        server.info().gametype = "tdm";
        view.mpStartRemote();
    }
    bool open() {
        if (!server.open(0)) return false;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        human.name = "human";
        watcher.name = "watcher";
        human.connect(a, now);
        for (int i = 0; i < 200 && human.state() != net::ClientState::Active; ++i) frame();
        watcher.connect(a, now);
        for (int i = 0; i < 200 && watcher.state() != net::ClientState::Active; ++i) frame();
        if (human.state() != net::ClientState::Active || watcher.state() != net::ClientState::Active) return false;
        humanNum = human.clientNum;
        watcherNum = watcher.clientNum;
        host.mpAutoJoin(humanNum, "", "allies");
        for (int i = 0; i < 2; ++i) {
            const int b = host.mpAddBot();
            if (b < 0) return false;
            host.mpBotSetCombat(b, false);
            bots.push_back(b);
        }
        for (int i = 0; i < 60; ++i) frame();
        return true;
    }
    void frame() {
        for (net::GameClient* c : {&human, &watcher}) {
            c->poll(now, 1);
            if (c->state() >= net::ClientState::Primed) {
                const bool h = c == &human;
                const net::UserCmd v = netgame::makeUserCmd(c->commandTime(now), h ? buttons : 0, 0.0f, 0.0f, h ? pitch : 0.0f, h ? yaw : 0.0f, 0);
                const net::ClientSnapshot* ls = c->latest();
                c->sendCommand(ls ? netgame::viewCommand(v, ls->ps) : v, now);
            }
            (void)c->takeServerCommands();
        }
        server.poll(now, 0);
        host.frame();
        for (int c = 0; c < 64; ++c)
            if (Entity* e = host.mpClientEntity(c); e && e->obj->get("origin").isVector()) {
                auto& h = history[c];
                h.push_back({int(host.debugTimeMs()), e->obj->get("origin").asVector()});
                if (h.size() > 6) h.erase(h.begin());
            }
        server.poll(now, 0);
        now += 50;
        watcher.poll(now, 1);
        if (const net::ClientSnapshot* s = watcher.latest(); s && s->valid) {
            rv.apply(view, *s, watcher.configstrings, watcherNum, view.timeMs());
            view.frame();
        }
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) frame();
    }
    Entity* ent(int c) { return host.mpClientEntity(c); }
    game::MpBot* bot(int c) { return host.mpBot(c); }
    bool playing(int c) {
        Entity* e = ent(c);
        return e && e->obj->get("sessionstate").toString() == "playing" && e->obj->get("health").asInt() > 0;
    }
    Entity* turretEnt(int number) {
        for (const auto& e : host.entities())
            if (e->number == number && e->turret && !e->obj->removed) return e.get();
        return nullptr;
    }
    // The same for the player's box (standing on an edge counts).
    float boxAboveWorld(const Vec3& o, int skip) {
        const game::TraceResult tr = host.collision().trace(Vec3{o[0], o[1], o[2] + 0.25f}, Vec3{o[0], o[1], o[2] - 299.75f}, {-15, -15, 0}, {15, 15, 30}, kWorldClip, skip);
        return 300.0f * tr.fraction - 0.25f;
    }
    float aboveWorld(const Vec3& o, int skip) {
        const game::TraceResult tr = host.collision().trace(Vec3{o[0], o[1], o[2] + 1.0f}, Vec3{o[0], o[1], o[2] - 299.0f}, {0, 0, 0}, {0, 0, 0}, kWorldClip, skip);
        return 300.0f * tr.fraction - 1.0f;
    }
};

// What went wrong in a scenario (frames counted).
struct Tally {
    int onFrames = 0, offFloor = 0, unposed = 0, far = 0, notHit = 0, drawnOff = 0, offBad = 0, notOn = 0, other = 0;
    float maxUp = 0, maxDrawn = 0;
    bool ok() const { return !offFloor && !unposed && !far && !notHit && !drawnOff && !offBad && !notOn && !other; }
    std::string str() const {
        std::ostringstream o;
        o << onFrames << " frames on";
        if (offFloor) o << ", " << offFloor << " off the floor (max " << maxUp << ")";
        if (unposed) o << ", " << unposed << " unposed";
        if (far) o << ", " << far << " away from the gun";
        if (notHit) o << ", " << notHit << " not hit at his place";
        if (drawnOff) o << ", " << drawnOff << " drawn elsewhere (max " << maxDrawn << ")";
        if (offBad) o << ", got off badly";
        if (notOn) o << ", never got on";
        if (other) o << ", " << other << " other failures";
        return o.str();
    }
};

// One frame's checks of a client on the gun.
void checkOn(Rig& r, int c, Entity& t, Tally& ty) {
    Entity* e = r.ent(c);
    if (!e) return;
    ++ty.onFrames;
    const Vec3 o = originOf(e), to = originOf(&t);
    const float up = r.aboveWorld(o, e->number);
    if (std::fabs(up) > 2.0f) ++ty.offFloor, ty.maxUp = std::max(ty.maxUp, std::fabs(up));
    if (r.host.mpTurretPoseNode(c) <= 0) {
        ++ty.unposed;
        if (std::getenv("IW2_GUNPLACE_TRACE") && ty.unposed < 4) {
            const auto& an = r.host.mpState().clients[size_t(c)].anim;
            std::cerr << "   unposed: moveType " << an.moveType << " legs " << an.legsNode << " turretAnim " << an.legsTurretAnim << " held " << (an.legsHeldUntilMs - r.host.debugTimeMs())
                      << " serverLegs " << an.legsToggle << " at " << o[0] << " " << o[1] << " " << o[2] << " up " << up << "\n";
        }
    }
    const float d = flat(o, to);
    if (d < 15.0f || d > 60.0f) ++ty.far;
    // A shot across his place at hip height, from behind him (away from the gun), stops on his body; skipped while
    // another player stands within reach of the line. The line starts 40 units out and a body reaches 15 units from its
    // middle (21 at a corner of its box), so a player up to 61 units away can stand on it: at 50 units the check missed a
    // bot at 52 units whose box held the start of the line (two bots contesting the gun on mp_carentan).
    bool crowded = false;
    for (int k = 0; k < 64; ++k)
        if (k != c && r.playing(k) && flat(originOf(r.ent(k)), o) < 62.0f) crowded = true;
    if (!crowded) {
        const float len = std::max(d, 1.0f);
        const Vec3 dir{(o[0] - to[0]) / len, (o[1] - to[1]) / len, 0};
        const Vec3 a{o[0] + dir[0] * 40.0f, o[1] + dir[1] * 40.0f, o[2] + 30.0f}, b{o[0] - dir[0] * 8.0f, o[1] - dir[1] * 8.0f, o[2] + 30.0f};
        const game::TraceResult tr = r.host.collision().trace(a, b, {0, 0, 0}, {0, 0, 0}, kBody, t.number);
        if (tr.entity != e->number) ++ty.notHit;
    }
    // Drawn by the watching client (the entity state's origin, at most a frame old: the gun's sweep moves him a little).
    bool found = false;
    if (const net::ClientSnapshot* snap = r.watcher.latest(); snap && snap->valid)
        for (const auto& rp : netgame::RemoteView::players(*snap, *snap, 1.0f, r.watcherNum))
            if (rp.client == netgame::RemoteView::worldSlot(c, r.watcherNum) && !rp.dead) {
                found = true;
                // Against the server's origin of the snapshot's own frame (the newest snapshot may be a frame old).
                // A snapshot carries the place of its frame or of the frame before (a gunner's place is set at the end of
                // the frame); between the server frames the client draws between the two.
                float dd = 1e9f;
                for (size_t k = 0; k < r.history[c].size(); ++k) {
                    const auto& [ms, so] = r.history[c][k];
                    if (ms < snap->serverTime - 100 || ms > snap->serverTime) continue;
                    dd = std::min(dd, std::max(flat(rp.origin, so), std::fabs(rp.origin[2] - so[2])));
                    if (k > 0) { // anywhere on the segment from the frame before
                        const Vec3& pa = r.history[c][k - 1].second;
                        const Vec3 ab{so[0] - pa[0], so[1] - pa[1], so[2] - pa[2]};
                        const float l2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
                        const float u = l2 > 0 ? std::clamp(((rp.origin[0] - pa[0]) * ab[0] + (rp.origin[1] - pa[1]) * ab[1] + (rp.origin[2] - pa[2]) * ab[2]) / l2, 0.0f, 1.0f) : 0.0f;
                        const Vec3 q{pa[0] + ab[0] * u, pa[1] + ab[1] * u, pa[2] + ab[2] * u};
                        dd = std::min(dd, std::max(flat(rp.origin, q), std::fabs(rp.origin[2] - q[2])));
                    }
                }
                ty.maxDrawn = std::max(ty.maxDrawn, dd);
                if (dd > 2.0f) ++ty.drawnOff;
                if (dd > 2.0f && std::getenv("IW2_GUNPLACE_TRACE") && ty.drawnOff < 3) {
                    std::cerr << "   drawn " << rp.origin[0] << " " << rp.origin[1] << " " << rp.origin[2] << " snap " << snap->serverTime << ":";
                    for (const auto& [ms, so] : r.history[c]) std::cerr << " [" << ms << " " << so[0] << " " << so[1] << " " << so[2] << "]";
                    std::cerr << "\n";
                }
            }
    if (!found) ++ty.drawnOff;
}

// Runs frames while the client is on the gun, checking each after the first two.
void hold(Rig& r, int c, int number, int frames, Tally& ty, const std::function<void(int)>& each = {}) {
    int on = 0;
    for (int i = 0; i < frames; ++i) {
        if (each) each(i);
        r.frame();
        Entity* t = r.turretEnt(number);
        if (!t || !r.host.mpClientOnTurret(c)) return;
        if (++on > 2) checkOn(r, c, *t, ty);
    }
}

// After getting off: on the floor, not inside the world or another player, the gun free.
void checkOff(Rig& r, int c, int number, Tally& ty, const std::string& why) {
    Entity* t = r.turretEnt(number);
    // A client that is still in the air (a jump of a bot, a fall from where he got on) lands first.
    for (int i = 0; i < 40 && r.playing(c) && r.boxAboveWorld(originOf(r.ent(c)), r.ent(c)->number) > 2.0f; ++i) r.frame();
    std::string bad;
    if (t && t->turret && t->turret->owner && r.ent(c) && t->turret->owner == r.ent(c)->obj) bad += " still the owner";
    if (r.host.mpClientOnTurret(c)) bad += " still on";
    if (r.playing(c)) {
        Entity* e = r.ent(c);
        const Vec3 o = originOf(e);
        if (const float up = r.boxAboveWorld(o, e->number); std::fabs(up) > 2.0f) bad += " " + std::to_string(up) + " above the floor";
        const float h = r.host.playerClipHeight(*e);
        if (r.host.collision().trace(o, o, {-15, -15, 0}, {15, 15, h}, kWorldClip, e->number).startSolid) bad += " in the world";
        if (r.host.collision().trace(o, o, {-15, -15, 0}, {15, 15, h}, kBody, e->number).startSolid) bad += " in a player";
    }
    if (!bad.empty() && std::getenv("IW2_GUNPLACE_TRACE") && r.ent(c)) {
        const auto& cl = r.host.mpState().clients[size_t(c)];
        const Vec3 o = originOf(r.ent(c));
        std::cerr << "   client " << c << " at " << o[0] << " " << o[1] << " " << o[2] << " vel " << r.ent(c)->velocity[2] << " mantling " << cl.view.mantling << " onGround "
                  << cl.view.onGround << " state " << r.ent(c)->obj->get("sessionstate").toString() << "\n";
        {
            for (uint32_t m : {0x2810011u, 0x281c011u, 0x810011u, 0xffffffffu}) {
                const game::TraceResult tr = r.host.collision().trace(Vec3{o[0], o[1], o[2] + 0.1f}, Vec3{o[0], o[1], o[2] - 0.5f}, {-15, -15, 0}, {15, 15, 70}, m, r.ent(c)->number);
                std::cerr << "     below mask " << std::hex << m << ": frac " << std::dec << tr.fraction << " ss " << tr.startSolid << " ent " << tr.entity << " contents " << std::hex << tr.contents << std::dec << "\n";
            }
        }
        for (int i = 0; i < 6; ++i) {
            r.frame();
            const Vec3 q = originOf(r.ent(c));
            std::cerr << "     then " << q[0] << " " << q[1] << " " << q[2] << " up " << r.aboveWorld(q, r.ent(c)->number) << " mantling " << r.host.mpState().clients[size_t(c)].view.mantling << "\n";
        }
    }
    if (!bad.empty()) {
        ++ty.offBad;
        std::cerr << "  off (" << why << "):" << bad << "\n";
    }
}

void sendBot(Rig& r, int c, const game::BotTurret& bt, int idx) {
    game::MpBot* mb = r.bot(c);
    if (!mb || mb->detour.kind == game::BotDetour::Turret) return;
    mb->detour = {};
    mb->detour.kind = game::BotDetour::Turret;
    mb->detour.entity = bt.entity;
    mb->detour.turret = idx;
    mb->detour.pos = bt.usePos;
    mb->detour.radius = 12.0f;
    mb->detour.use = true;
    mb->detour.sinceMs = r.host.debugTimeMs();
    mb->detour.untilMs = r.host.debugTimeMs() + 20000;
}

void put(Rig& r, int c, const Vec3& p, int stance = 0) {
    Entity* e = r.ent(c);
    if (!e) return;
    e->obj->set("origin", Value(p));
    e->velocity = {0, 0, 0};
    if (game::MpBot* mb = r.bot(c)) {
        mb->ps.origin = p;
        mb->ps.velocity = {0, 0, 0};
        mb->ps.stance = stance == 2 ? game::Stance::Prone : stance == 1 ? game::Stance::Crouch : game::Stance::Stand;
    }
}

// Somewhere far away from the gun for the clients not in the scenario.
Vec3 asidePlace(World& w, const game::BotTurret& bt, int k) {
    const game::NavGraph& nav = w.mpNav();
    const size_t n = nav.mainCount ? nav.mainCount : nav.size();
    int seen = 0;
    for (size_t i = 0; i < n; i += 97) {
        const auto& q = nav.nodes[i];
        const Vec3 p{q[0], q[1], q[2]};
        if (flat(p, bt.origin) > 900.0f && seen++ == k) return Vec3{p[0], p[1], p[2] + 1.0f};
    }
    return Vec3{bt.usePos[0], bt.usePos[1], bt.usePos[2]};
}

// Everybody alive, off the guns, out of the way.
void reset(Rig& r, const game::BotTurret& bt) {
    r.buttons = 0;
    for (int f = 0; f < 200; ++f) {
        bool all = true;
        for (int c : {r.humanNum, r.bots[0], r.bots[1]}) {
            if (r.host.mpClientOnTurret(c)) {
                all = false;
                if (c == r.humanNum) r.buttons = (f & 1) ? game::Button::Activate : 0;
                else if (game::MpBot* mb = r.bot(c)) mb->turretHoldMs = 0;
            }
            if (!r.playing(c)) {
                all = false;
                if (c == r.humanNum) r.buttons = (f & 1) ? game::Button::Attack : 0;
            }
        }
        if (all) break;
        r.frame();
    }
    r.buttons = 0;
    for (int k = 0; k < 3; ++k) {
        const int c = k == 0 ? r.humanNum : r.bots[size_t(k - 1)];
        if (game::MpBot* mb = r.bot(c)) mb->detour = {}, mb->turretHoldMs = 120000, mb->turretIgnoreUntilMs.clear(), mb->turretCooldownMs = 0;
        put(r, c, asidePlace(r.host, bt, k));
    }
    r.frames(3);
}

// The bot `c` gets on the gun from its place (stance 0 stand, 1 crouch, 2 prone); false when it did not.
bool botOn(Rig& r, int c, const game::BotTurret& bt, int idx, int stance, const std::function<void(int)>& each = {}) {
    put(r, c, bt.usePos, stance);
    r.frame();
    for (int f = 0; f < 20 * 15 && !r.host.mpClientOnTurret(c); ++f) {
        sendBot(r, c, bt, idx);
        if (each) each(f);
        r.frame();
    }
    if (game::MpBot* mb = r.bot(c)) mb->turretHoldMs = 120000;
    return r.host.mpClientOnTurret(c);
}

// The human looks at the gun from `from` and presses use (with extra buttons); false when he did not get on.
bool humanOn(Rig& r, const game::BotTurret& bt, const Vec3& from, uint32_t extra, int settle = 10, bool keepPlace = false) {
    Entity* e = r.ent(r.humanNum);
    if (!e) return false;
    const Vec3 to = bt.origin;
    for (int i = 0; i < settle; ++i) {
        put(r, r.humanNum, from);
        const Vec3 eye{from[0], from[1], from[2] + 60.0f};
        r.yaw = std::atan2(to[1] - eye[1], to[0] - eye[0]) * 180.0f / float(M_PI);
        r.pitch = -std::atan2(to[2] - eye[2], flat(to, eye)) * 180.0f / float(M_PI);
        r.frame();
    }
    if (keepPlace) put(r, r.humanNum, from);
    r.buttons = game::Button::Activate | extra;
    r.frame();
    r.buttons = 0;
    for (int i = 0; i < 4 && !r.host.mpClientOnTurret(r.humanNum); ++i) r.frame();
    if (!r.host.mpClientOnTurret(r.humanNum) && std::getenv("IW2_GUNPLACE_TRACE")) {
        const Vec3 o = originOf(e);
        std::cerr << "   human did not get on: at " << o[0] << " " << o[1] << " " << o[2] << " (from " << from[0] << " " << from[1] << " " << from[2] << ") use entity "
                  << r.host.mpState().clients[size_t(r.humanNum)].useEntity << " gun " << bt.entity << " playing " << r.playing(r.humanNum) << "\n";
    }
    return r.host.mpClientOnTurret(r.humanNum);
}

void humanOff(Rig& r) {
    r.buttons = game::Button::Activate;
    r.frame();
    r.buttons = 0;
    r.frames(3);
}

void report(const std::string& what, const Tally& ty) {
    const std::string line = std::string(ty.ok() ? "PASS " : "FAIL ") + what + ": " + ty.str();
    std::cout << line << "\n";
    results.push_back(line);
    if (!ty.ok()) ++failures;
}

void scenarios(Rig& r, size_t idx, bool full) {
    const game::BotTurret bt = r.host.mpBotTurrets()[idx];
    const int number = bt.entity;
    Entity* t0 = r.turretEnt(number);
    if (!t0) return;
    std::ostringstream nm;
    nm << r.map << " " << t0->turret->weapon << " at " << int(bt.origin[0]) << " " << int(bt.origin[1]) << " " << int(bt.origin[2]);
    const std::string gun = nm.str();
    const int A = r.bots[0], B = r.bots[1], H = r.humanNum;
    auto run = [&](const std::string& what, const std::function<void(Tally&)>& fn) {
        if (const char* only = std::getenv("IW2_GUNPLACE_ONLY"); only && what.find(only) == std::string::npos) return;
        reset(r, bt);
        Tally ty;
        fn(ty);
        report(gun + ": " + what, ty);
    };
    // 3. getting on: standing, crouched, prone (bots)
    for (int st = 0; st < (full ? 3 : 1); ++st)
        run(std::string("bot gets on ") + (st == 0 ? "standing" : st == 1 ? "crouched" : "prone"), [&](Tally& ty) {
            if (!botOn(r, A, bt, int(idx), st)) return void(++ty.notOn);
            hold(r, A, number, 60, ty);
            r.bot(A)->turretHoldMs = 0;
            r.frames(10);
            checkOff(r, A, number, ty, "bot left");
        });
    // the human: standing, crouched, prone, mid-jump, mid-fall; sweeps the gun to its limits; gets off
    const std::vector<std::pair<std::string, uint32_t>> humanWays = full
        ? std::vector<std::pair<std::string, uint32_t>>{{"standing", 0}, {"crouched", game::Button::Crouch}, {"prone", game::Button::Prone}, {"after a jump", game::Button::Jump}, {"falling", 0x80000000u}}
        : std::vector<std::pair<std::string, uint32_t>>{{"standing", 0}, {"after a jump", game::Button::Jump}};
    for (const auto& [way, bits] : humanWays)
        run("human gets on " + way + ", sweeps to the limits, gets off", [&](Tally& ty) {
            bool on = false;
            if (bits == 0x80000000u) {
                // Dropped 40 units above the place with use pressed and released over and over: the use needs the ground
                // (MP 0x810c358), so he gets on once he has landed, and on the floor.
                on = humanOn(r, bt, Vec3{bt.usePos[0], bt.usePos[1], bt.usePos[2] + 40.0f}, 0, 1, true);
                if (on) ++ty.other; // got on in the air
                for (int i = 0; i < 30 && !r.host.mpClientOnTurret(H); ++i) {
                    r.buttons = (i & 1) ? game::Button::Activate : 0;
                    r.frame();
                }
                r.buttons = 0;
                on = r.host.mpClientOnTurret(H);
            } else if (bits == game::Button::Crouch || bits == game::Button::Prone) {
                r.buttons = bits;
                r.frames(20);
                on = humanOn(r, bt, bt.usePos, bits, 10);
            } else if (bits == game::Button::Jump) {
                // Use and jump in one command: the use tests the gun after the move, off the ground: not on (lnxded 0x810c358).
                // Use once he has landed.
                if (humanOn(r, bt, bt.usePos, bits)) ++ty.other;
                for (int i = 0; i < 20; ++i) {
                    r.frame();
                    if (std::getenv("IW2_GUNPLACE_TRACE")) {
                        const Vec3 q = originOf(r.ent(H));
                        const auto& cl = r.host.mpState().clients[size_t(H)];
                        std::cerr << "   after the jump " << i << ": " << q[0] << " " << q[1] << " " << q[2] << " box up " << r.boxAboveWorld(q, r.ent(H)->number) << " ground " << cl.onGround
                                  << " mantling " << cl.view.mantling << "\n";
                    }
                }
                r.buttons = game::Button::Activate;
                r.frame();
                r.buttons = 0;
                r.frames(3);
                on = r.host.mpClientOnTurret(H);
            } else {
                on = humanOn(r, bt, bt.usePos, bits);
            }
            if (!on) return void(++ty.notOn);
            const float c0 = r.yaw;
            hold(r, H, number, 140, ty, [&](int i) {
                const float s = i < 20 ? 0.0f : std::sin(float(i - 20) * 0.08f);
                r.yaw = c0 + 100.0f * s;
                r.pitch = 15.0f * std::cos(float(i) * 0.1f);
            });
            humanOff(r);
            r.frames(6);
            checkOff(r, H, number, ty, "human got off");
        });
    // 3. another player stands in the gunner's place / walks through it
    run("another player in and through the gunner's place", [&](Tally& ty) {
        if (!botOn(r, A, bt, int(idx), 0)) return void(++ty.notOn);
        r.frames(5);
        const Vec3 g = originOf(r.ent(A));
        hold(r, A, number, 90, ty, [&](int i) {
            if (i < 30) put(r, B, Vec3{g[0] - 4.0f, g[1], g[2]});
            else if (i < 50) put(r, B, Vec3{g[0] - 4.0f, g[1], g[2] + 40.0f});
            else if (i < 70) put(r, B, Vec3{g[0] - 40.0f + 4.0f * float(i - 50), g[1] + 2.0f, g[2]});
            else put(r, B, asidePlace(r.host, bt, 1));
        });
    });
    // 4. two contest one gun in the same frame
    run("two bots press use at once", [&](Tally& ty) {
        put(r, A, bt.usePos);
        put(r, B, Vec3{bt.usePos[0] + 1.0f, bt.usePos[1], bt.usePos[2]});
        r.frame();
        int f = 0;
        for (; f < 300 && !r.host.mpClientOnTurret(A) && !r.host.mpClientOnTurret(B); ++f) {
            sendBot(r, A, bt, int(idx));
            sendBot(r, B, bt, int(idx));
            r.frame();
            if (std::getenv("IW2_GUNPLACE_TRACE") && f % 20 == 0) {
                const Vec3 a = originOf(r.ent(A)), b = originOf(r.ent(B));
                std::cerr << "   contest " << f << ": A " << a[0] << " " << a[1] << " " << a[2] << " use " << r.host.mpState().clients[size_t(A)].useEntity << " B " << b[0] << " "
                          << b[1] << " " << b[2] << " use " << r.host.mpState().clients[size_t(B)].useEntity << " gun " << bt.entity << " place " << bt.usePos[0] << " " << bt.usePos[1]
                          << " detour " << int(r.bot(A)->detour.kind) << " " << int(r.bot(B)->detour.kind) << "\n";
            }
        }
        const bool a = r.host.mpClientOnTurret(A), b = r.host.mpClientOnTurret(B);
        if (a && b) {
            std::cerr << "  both bots are on the gun\n";
            ++ty.other;
            hold(r, A, number, 20, ty);
            return;
        }
        if (!a && !b) return void(++ty.notOn);
        const int on = a ? A : B, off = a ? B : A;
        r.bot(on)->turretHoldMs = 120000;
        hold(r, on, number, 40, ty, [&](int) { sendBot(r, off, bt, int(idx)); });
        if (r.host.mpClientOnTurret(off)) ++ty.other;
    });
    // 4. vacated and used again at once; 2. the next user after a death
    run("human gets off, a bot gets on at once", [&](Tally& ty) {
        if (!humanOn(r, bt, bt.usePos, 0)) return void(++ty.notOn);
        hold(r, H, number, 20, ty);
        humanOff(r);
        checkOff(r, H, number, ty, "human got off");
        put(r, H, asidePlace(r.host, bt, 0));
        if (!botOn(r, A, bt, int(idx), 0)) return void(++ty.notOn);
        hold(r, A, number, 40, ty);
    });
    // 2. killed on the gun by a bullet, a grenade, a fall; respawn; the next user
    const std::vector<std::string> mods = full ? std::vector<std::string>{"MOD_RIFLE_BULLET", "MOD_GRENADE_SPLASH", "MOD_FALLING"} : std::vector<std::string>{"MOD_RIFLE_BULLET"};
    for (const std::string& mod : mods)
        for (const bool human : {false, true})
            run(std::string(human ? "human" : "bot") + " killed on the gun (" + mod + "), respawns, the next user", [&](Tally& ty) {
                const int c = human ? H : A;
                if (!(human ? humanOn(r, bt, bt.usePos, 0) : botOn(r, A, bt, int(idx), 0))) return void(++ty.notOn);
                hold(r, c, number, 10, ty);
                r.host.mpDebugDamage(c, -1, 1000, mod);
                for (int i = 0; i < 4 && std::getenv("IW2_GUNPLACE_TRACE"); ++i) {
                    r.frame();
                    std::cerr << "   after death " << i << ": on " << r.host.mpClientOnTurret(c) << " health " << r.ent(c)->obj->get("health").toString() << " state "
                              << r.ent(c)->obj->get("sessionstate").toString() << " ent " << r.ent(c)->number << "\n";
                }
                r.frames(2);
                checkOff(r, c, number, ty, "dead");
                for (int i = 0; i < 400 && !r.playing(c); ++i) {
                    r.buttons = human && (i & 1) ? game::Button::Attack : 0;
                    r.frame();
                    if (std::getenv("IW2_GUNPLACE_TRACE") && i % 50 == 0)
                        std::cerr << "   respawn " << i << ": " << r.ent(c)->obj->get("sessionstate").toString() << " health " << r.ent(c)->obj->get("health").toString() << "\n";
                }
                r.buttons = 0;
                r.frames(5);
                if (!r.playing(c)) ++ty.other;
                checkOff(r, c, number, ty, "respawned");
                put(r, c, asidePlace(r.host, bt, 0));
                if (!botOn(r, B, bt, int(idx), 0)) return void(++ty.notOn);
                hold(r, B, number, 30, ty);
            });
    if (!full) return;
    // 7. team switch, spectate, disconnect while on the gun
    for (const std::string& how : {std::string("axis"), std::string("allies"), std::string("spectator")})
        run("bot switches to " + how + " on the gun, the next user", [&](Tally& ty) {
            if (!botOn(r, A, bt, int(idx), 0)) return void(++ty.notOn);
            hold(r, A, number, 10, ty);
            r.host.mpMenuResponse(A, r.host.vm().game()->get("menu_team").toString(), how);
            r.frames(3);
            if (r.host.mpClientOnTurret(A) && how == "spectator") ++ty.other;
            if (r.host.mpClientOnTurret(A)) hold(r, A, number, 20, ty);
            else checkOff(r, A, number, ty, "team change");
            r.host.mpAutoJoin(A, "", "allies");
            for (int i = 0; i < 400 && !r.playing(A); ++i) r.frame();
            if (r.host.mpClientOnTurret(A)) {
                r.bot(A)->turretHoldMs = 0;
                r.frames(10);
            }
            put(r, A, asidePlace(r.host, bt, 1));
            if (!botOn(r, B, bt, int(idx), 0)) return void(++ty.notOn);
            hold(r, B, number, 30, ty);
        });
}

// 1. a fast restart (map_restart) and the end of the match with a gunner on the gun
void restarts(Rig& r, size_t idx) {
    const game::BotTurret bt = r.host.mpBotTurrets()[idx];
    const int A = r.bots[0], B = r.bots[1];
    {
        reset(r, bt);
        Tally ty;
        if (!botOn(r, A, bt, int(idx), 0)) ++ty.notOn;
        else {
            hold(r, A, bt.entity, 10, ty);
            const int restarts = r.host.mpRestarts();
            CHECK(r.host.mpQueueFastRestart());
            for (int i = 0; i < 40 && r.host.mpRestarts() == restarts; ++i) r.frame();
            if (r.host.mpRestarts() == restarts) ++ty.other;
            r.frames(40);
            for (int c : {A, B, r.humanNum})
                if (r.host.mpClientOnTurret(c)) ++ty.other;
            for (int c : {A, B, r.humanNum})
                if (r.playing(c)) checkOff(r, c, bt.entity, ty, "after the restart");
            for (int c : {A, B})
                if (game::MpBot* mb = r.bot(c)) mb->detour = {}, mb->turretIgnoreUntilMs.clear(), mb->turretCooldownMs = 0;
            reset(r, bt);
            if (!botOn(r, B, bt, int(idx), 0)) ++ty.notOn;
            else hold(r, B, bt.entity, 30, ty);
        }
        report(r.map + ": map_restart with a bot on the gun, the next user", ty);
    }
    {
        reset(r, bt);
        Tally ty;
        if (!botOn(r, A, bt, int(idx), 0)) ++ty.notOn;
        else {
            hold(r, A, bt.entity, 10, ty);
            r.host.cvars["scr_tdm_timelimit"] = "0.01";
            int f = 0;
            for (; f < 400 && r.playing(A); ++f) r.frame();
            if (r.playing(A)) ++ty.other; // the match did not end
            if (r.host.mpClientOnTurret(A)) ++ty.other;
            Entity* t = r.turretEnt(bt.entity);
            if (t && t->turret && t->turret->owner) ++ty.other;
        }
        report(r.map + ": the match ends with a bot on the gun", ty);
    }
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
    std::vector<std::string> maps{"mp_carentan", "mp_breakout", "mp_brecourt", "mp_burgundy", "mp_dawnville", "mp_decoy", "mp_downtown", "mp_farmhouse",
                                  "mp_harbor", "mp_leningrad", "mp_matmata", "mp_railyard", "mp_rhine", "mp_toujane", "mp_trainstation"};
    if (const char* only = std::getenv("IW2_GUNPLACE_MAPS")) {
        maps.clear();
        std::stringstream ss(only);
        for (std::string m; std::getline(ss, m, ',');) maps.push_back(m);
    }
    for (const std::string& map : maps) {
        Rig r(vfs, map);
        const size_t guns = r.host.mpBotTurrets().size();
        std::cout << map << ": " << guns << " guns\n";
        if (!guns) continue;
        if (!r.open()) {
            std::cerr << map << ": the clients did not join\n";
            ++failures;
            continue;
        }
        const bool carentan = map == "mp_carentan";
        size_t done = 0;
        for (size_t i = 0; i < guns && (carentan || done < 1); ++i) {
            if (r.host.mpBotTurrets()[i].node < 0) continue;
            scenarios(r, i, carentan);
            ++done;
        }
        if (carentan) restarts(r, 0);
    }
    std::cout << "\n";
    for (const std::string& l : results) std::cout << l << "\n";
    if (failures) std::cerr << failures << " failure(s)\n";
    return failures ? 1 : 0;
}
