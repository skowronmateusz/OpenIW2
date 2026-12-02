// Target choice of an AI turret gunner (docs/spec/turrets.md "Gunner target choice"), on the decoytrenches MG42 gunners. Needs the
// game data (IW2_MAIN=<game main dir>); skipped without it.
// 1. An engaged sentient out of sight: the gun keeps firing at its last known position while it is younger than the suppression time.
// 2. Past that time the record loses its last known time and the gun lets go.
// 3. Manual turret, script target: without startfiring the gun aims but stays in state 0; with it the state moves on.
// 4. A threat the arcs cannot reach, in front of the gun: the gun levels first, then the gunner gives the turret up.
// 5. A hit gunner (flag 0x10) with such a threat gives the turret up at once.
// 6. Taking a free turret (canuseturret, 0x51d6d0 / 0x51d3c0 / 0x51d640): the enemy rules of docs/spec/turrets.md "Gunner methods".
#include "fs/vfs.h"
#include "game/world.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

using namespace iw2::game;
using iw2::script::Value;
using iw2::script::Vec3;

namespace {

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

struct Mount {
    Entity* gunner;
    Entity* gun;
};

std::vector<Mount> mounts(World& w) {
    std::vector<Mount> m;
    for (const auto& up : w.entities()) {
        Entity& e = *up;
        if (!e.isActor || e.obj->removed || e.ai.stack[0] != AiTurret || !e.usingTurret) continue;
        for (const auto& o : w.entities())
            if (o->obj == e.usingTurret && o->turret && (o->turret->flags & 0x20u)) m.push_back({&e, o.get()});
    }
    return m;
}

Vec3 ahead(Entity& gun, float yawOffset, float dist, float z) {
    const Vec3 o = gun.obj->get("origin").asVector();
    const float y = (gun.obj->get("angles").asVector()[1] + yawOffset) * float(M_PI) / 180.0f;
    return {o[0] + std::cos(y) * dist, o[1] + std::sin(y) * dist, z};
}

void test(iw2::fs::Vfs& vfs, bool hitCase) {
    World w(vfs, "decoytrenches");
    w.start();
    w.spawnAllActors();
    for (int f = 0; f < 480; ++f) w.frame();
    auto all = mounts(w);
    std::cout << "gunners " << all.size() << "\n";
    CHECK(!all.empty());
    if (all.empty()) return;
    Entity& gunner = *all[0].gunner;
    Entity& gun = *all[0].gun;
    TurretState& ts = *gun.turret;
    Entity* threat = nullptr;
    const std::string own = gunner.obj->get("team").toString();
    for (const auto& up : w.entities())
        if (up->isActor && !up->obj->removed && up->obj->get("team").toString() != own && up->obj->get("team").toString() != "neutral" && up->ai.stack[0] != AiTurret && up->obj->get("health").asInt() > 0) threat = up.get();
    CHECK(threat);
    if (!threat) return;
    threat->obj->set("health", Value(int32_t(100000))); // the map keeps fighting around the staged threat; a dead one would not be a threat
    threat->obj->set("ignoreme", Value(int32_t(0)));
    // Nobody may target the gunner's side: the map keeps fighting and the animscripts' fire notetracks fire real bullets.
    // The threat, staged next to the gun, keeps its own enemy (CoD2 has no ignoreall: neither the exe nor any shipped script has it) and its shots at
    // that enemy hit the gunner in between. A dead gunner leaves the turret (0x4fdc69), which then turns to the drop
    // pitch on its own (0x51d2e2), and case 4 would test nothing.
    for (const auto& up : w.entities())
        if (up->isActor && up->obj->get("team").toString() == own) up->obj->set("ignoreme", Value(int32_t(1)));
    const float groundZ = gunner.obj->get("origin").asVector()[2];
    ts.target.reset();
    ts.hitBy.reset();
    ts.flags &= ~0x10u;
    ts.flags |= 2u;
    ts.suppressionTime = 3.0f;

    auto stage = [&](Entity& g, Entity& t, float yawOffset) {
        const Vec3 p = ahead(t, yawOffset, 150.0f, yawOffset == 0.0f ? t.obj->get("origin").asVector()[2] : groundZ); // far enough not to bump the gunner, which detaches him
        threat->obj->set("origin", Value(p));
        threat->obj->set("ignoreme", Value(int32_t(0))); // the level script sets it
        g.obj->set("enemy", Value(threat->obj));
        SentientInfo& i = g.sentientInfo[threat->obj.get()];
        i.lastKnownMs = w.timeMs();
        i.lastKnownPos = p;
    };
    if (hitCase) { // 5. A hit gunner: at once, without a turn.
        ts.rightArc = -5.0f;
        ts.leftArc = 5.0f;
        ts.flags |= 0x10u;
        ts.hitBy = threat->obj;
        ts.yaw = 3.0f;
        // Far outside the arc (more than 25 degrees off the gun's yaw), at a spot the gunner sees: the rule gives the turret up only with a clear sight line
        // to the threat (0x51c260). Which spot that is depends on the gunner's pose after the warm-up battle, so look for one.
        bool seen = false;
        for (float off = 30.0f; off <= 330.0f && !seen; off += 10.0f) {
            stage(gunner, gun, off);
            seen = w.debugGunnerSightClear(gunner, *threat);
        }
        CHECK(seen);
        w.frame();
        CHECK(!(ts.inUse && ts.owner == gunner.obj));
        CHECK(ts.yaw == 3.0f);
        return;
    }

    // 1. Suppression.
    gunner.obj->set("enemy", Value());
    ts.engaged = threat->obj;
    ts.flags &= ~0x40u;
    SentientInfo& info = gunner.sentientInfo[threat->obj.get()];
    const Vec3 known = ahead(gun, 0.0f, 400.0f, gun.obj->get("origin").asVector()[2]);
    info.visible = false;
    info.lastKnownMs = w.timeMs() - 100;
    info.lastKnownPos = known;
    w.frame();
    CHECK(ts.engaged == threat->obj);
    CHECK(ts.flags & 0x40u);
    CHECK(std::fabs(ts.aimPoint[0] - known[0]) < 0.01f && std::fabs(ts.aimPoint[1] - known[1]) < 0.01f);
    CHECK(std::fabs(ts.aimPoint[2] - (known[2] + 32.0f)) < 0.01f); // no previous aim point: last known z + 32

    // 2. Stale.
    info.visible = false;
    info.lastKnownMs = w.timeMs() - 3000;
    gunner.obj->set("enemy", Value());
    w.frame();
    CHECK(info.lastKnownMs == 0);
    CHECK(!ts.engaged);
    CHECK(ts.wantAngles[0] == 0.0f && ts.wantAngles[1] == 0.0f);

    // 3. Manual: flag 4 decides the firing state.
    // A fresh script_origin: a map one may be freed (no fields left) or moved by the level script.
    Entity* mark = &w.debugSpawn("script_origin");
    CHECK(mark);
    if (!mark) return;
    const Value markOrigin = mark->obj->get("origin");
    const Value markSpot(ahead(gun, 0.0f, 300.0f, gun.obj->get("origin").asVector()[2]));
    ts.flags &= ~(2u | 4u);
    ts.target = mark->obj;
    ts.pitch = ts.yaw = 0.0f;
    for (int f = 0; f < 10; ++f) {
        gunner.obj->set("enemy", Value());
        mark->obj->set("origin", markSpot); // it may be falling
        w.frame();
        CHECK(ts.state == 0);
    }
    CHECK(ts.flags & 0x40u);
    ts.flags |= 4u;
    ts.yawConvergenceTime = 0.0f;
    for (int f = 0; f < 10; ++f) {
        gunner.obj->set("enemy", Value());
        mark->obj->set("origin", markSpot);
        w.frame();
    }
    CHECK(ts.state != 0);
    ts.flags &= ~4u;
    ts.flags |= 2u;
    ts.target.reset();
    mark->obj->set("origin", markOrigin);

    // 4. Threat outside the arcs, in front: level, then leave.
    ts.rightArc = 20.0f; // straight ahead is clear ground and outside these arcs
    ts.leftArc = 30.0f;
    ts.pitch = 4.0f;
    ts.yaw = 4.0f;
    ts.hitBy = threat->obj;
    ts.yawConvergenceTime = ts.pitchConvergenceTime = 2.0f; // slow tracking turn
    ts.engageStartMs = w.timeMs();
    gunner.obj->set("favoriteenemy", Value(threat->obj));
    int frames = 0;
    bool levelling = false;
    while (ts.owner == gunner.obj && ts.inUse && frames < 60) {
        stage(gunner, gun, 0.0f);
        w.frame();
        ++frames;
        if (ts.inUse && ts.wantAngles[0] == 0.0f && ts.wantAngles[1] == 0.0f) levelling = true;
    }
    std::cout << "left the gun after " << frames << " frames, pitch " << ts.pitch << " yaw " << ts.yaw << " levelling " << levelling << " owner " << (ts.owner == gunner.obj) << " inUse " << ts.inUse << "\n";
    CHECK(frames < 60);
    CHECK(frames >= 2 || levelling);
    CHECK(std::fabs(ts.pitch) < 0.01f && std::fabs(ts.yaw) < 0.01f);
}


// 6. World::turretUsableBy on a freed gun with a staged enemy. No frame runs between the staging and the asks.
void testUse(iw2::fs::Vfs& vfs) {
    World w(vfs, "decoytrenches");
    w.start();
    w.spawnAllActors();
    for (int f = 0; f < 480; ++f) w.frame();
    auto all = mounts(w);
    CHECK(!all.empty());
    if (all.empty()) return;
    Entity& gunner = *all[0].gunner;
    Entity& gun = *all[0].gun;
    TurretState& ts = *gun.turret;
    Entity* threat = nullptr;
    const std::string own = gunner.obj->get("team").toString();
    for (const auto& up : w.entities())
        if (up->isActor && !up->obj->removed && up->obj->get("team").toString() != own && up->obj->get("team").toString() != "neutral" && up->ai.stack[0] != AiTurret) threat = up.get();
    CHECK(threat);
    if (!threat) return;
    ts.inUse = false;
    ts.owner.reset();
    gunner.usingTurret.reset();
    ts.flags |= 2u; // automatic
    ts.suppressionTime = 3.0f;
    ts.maxRangeSq = 1.0e6f;
    ts.leftArc = 60.0f;
    ts.rightArc = -60.0f;
    ts.bottomArc = 30.0f;
    ts.topArc = -30.0f;
    const float z = gun.obj->get("origin").asVector()[2];
    const Value baseAngles = gun.obj->get("angles");
    float wantLeft = 60.0f, wantRight = -60.0f; // the frames of a staging reset the arcs and the mode
    bool wantAuto = true;
    auto stage = [&](float yawOffset, float dist, bool visible, int64_t ageMs) {
        const Vec3 p = ahead(gun, yawOffset, dist, z);
        threat->obj->set("origin", Value(p));
        threat->obj->set("health", Value(int32_t(100000)));
        threat->obj->set("ignoreme", Value(int32_t(1)));
        gunner.obj->set("ignoreme", Value(int32_t(1)));
        for (int f = 0; f < 12; ++f) { threat->obj->set("origin", Value(p)); w.frame(); } // the eye follows the pose, which a frame updates
        threat->obj->set("origin", Value(p));
        gun.obj->set("angles", baseAngles); // the frames turn the gun
        ts.yaw = ts.pitch = 0.0f;
        ts.leftArc = wantLeft;
        ts.rightArc = wantRight;
        if (wantAuto) ts.flags |= 2u; else ts.flags &= ~2u;
        ts.inUse = false;
        ts.owner.reset();
        gunner.usingTurret.reset();
        gunner.obj->set("enemy", Value(threat->obj));
        SentientInfo& i = gunner.sentientInfo[threat->obj.get()];
        i.visible = visible;
        i.lastKnownMs = w.timeMs() - ageMs;
        i.lastKnownPos = p;
    };
    // No enemy: usable. In use by somebody else: not.
    gunner.obj->set("enemy", Value());
    CHECK(w.turretUsableBy(gunner, gun));
    ts.inUse = true;
    ts.owner = threat->obj;
    CHECK(!w.turretUsableBy(gunner, gun));
    ts.inUse = false;
    ts.owner.reset();
    // A fresh, visible enemy the gun can aim at: usable.
    stage(0.0f, 150.0f, true, 100);
    CHECK(w.turretUsableBy(gunner, gun));
    // Narrow arcs: the gun cannot aim at the visible enemy straight ahead and the line is clear: not usable.
    wantRight = 20.0f;
    wantLeft = 30.0f;
    stage(0.0f, 150.0f, true, 100);
    CHECK(!w.turretUsableBy(gunner, gun));
    // The same enemy not visible, in the front half space: usable.
    stage(0.0f, 150.0f, false, 100);
    CHECK(w.turretUsableBy(gunner, gun));
    // A record past the suppression time, or an enemy out of range: usable.
    stage(0.0f, 150.0f, true, 3500);
    CHECK(w.turretUsableBy(gunner, gun));
    stage(0.0f, 150.0f, true, 100);
    ts.maxRangeSq = 100.0f;
    CHECK(w.turretUsableBy(gunner, gun));
    ts.maxRangeSq = 1.0e6f;
    CHECK(!w.turretUsableBy(gunner, gun));
    // The enemy moved 64 or more units since the record: usable.
    gunner.sentientInfo[threat->obj.get()].lastKnownPos = ahead(gun, 0.0f, 250.0f, z);
    CHECK(w.turretUsableBy(gunner, gun));
    // A manual turret asks the enemy rules only for an enemy within 256 units of the actor.
    wantAuto = false;
    stage(0.0f, 150.0f, true, 100);
    const Vec3 actorPos = gunner.obj->get("origin").asVector();
    const Vec3 enemyPos = threat->obj->get("origin").asVector();
    const float dx = enemyPos[0] - actorPos[0], dy = enemyPos[1] - actorPos[1], dz = enemyPos[2] - actorPos[2];
    const bool near = dx * dx + dy * dy + dz * dz < 65536.0f;
    std::cout << "manual: enemy near the actor " << near << "\n";
    CHECK(w.turretUsableBy(gunner, gun) == !near);
    // Farther than 256 units from the actor: the manual turret is usable whatever the enemy does.
    stage(0.0f, 400.0f, true, 100);
    CHECK(w.turretUsableBy(gunner, gun));
    // Automatic again, the enemy outside the arcs and in view: not usable; the same enemy where the map blocks the line from
    // the barrel (far behind the gun): usable.
    wantAuto = true;
    ts.maxRangeSq = 1.0e9f;
    stage(180.0f, 120.0f, true, 100);
    CHECK(!w.turretUsableBy(gunner, gun));
    stage(180.0f, 1500.0f, true, 100);
    CHECK(w.turretUsableBy(gunner, gun));
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "gunner target test skipped (IW2_MAIN not set)\n";
        return 0;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    test(vfs, false);
    test(vfs, true);
    testUse(vfs);
    if (failures) return 1;
    std::cout << "gunner target tests passed\n";
    return 0;
}
