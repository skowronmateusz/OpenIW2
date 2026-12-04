// Turret think (0x51d250 and helpers, docs/spec/turrets.md "Turret think"): target choice, convergence, firing
// state and turning for automatic turrets and AI gunners, and shootturret.
#include "game/world.h"
#include "game/turretshot.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace iw2::game {

using namespace script;

namespace {

Vec3 sub(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec3 add(const Vec3& a, const Vec3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec3 scale(const Vec3& a, float s) { return {a[0] * s, a[1] * s, a[2] * s}; }
float dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec3 normalized(Vec3 v) {
    const float l = std::sqrt(dot(v, v));
    return l > 0 ? scale(v, 1.0f / l) : v;
}

// Wrapped difference a − b in [−180, 180] (0x423f50).
float angleDelta(float a, float b) {
    float d = a - b;
    while (d > 180.0f) d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return d;
}

// Pitch/yaw of a direction (0x421c90 / vectoangles).
Vec3 toAngles(const Vec3& v) {
    if (v[0] == 0.0f && v[1] == 0.0f) return {v[2] > 0.0f ? 270.0f : 90.0f, 0.0f, 0.0f};
    float yaw = std::atan2(v[1], v[0]) * 180.0f / float(M_PI);
    if (yaw < 0) yaw += 360.0f;
    float pitch = std::atan2(v[2], std::sqrt(v[0] * v[0] + v[1] * v[1])) * -180.0f / float(M_PI);
    if (pitch < 0) pitch += 360.0f;
    return {pitch, yaw, 0.0f};
}

Vec3 forwardOf(const Vec3& a) {
    const float p = a[0] * float(M_PI) / 180.0f, y = a[1] * float(M_PI) / 180.0f;
    return {std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), -std::sin(p)};
}

float weaponNumber(const std::map<std::string, std::string>* w, const char* key) {
    if (!w) return 0.0f;
    auto it = w->find(key);
    return it == w->end() ? 0.0f : float(std::atof(it->second.c_str()));
}

// The gunner has arrived: flag 0x20 and the slide offsets at 0 (0x51c644.., 0x51cc9e..).
bool gunnerArrived(const TurretState& ts) {
    return (ts.flags & 0x20u) && ts.gunnerOriginOffset[0] == 0.0f && ts.gunnerOriginOffset[1] == 0.0f && ts.gunnerOriginOffset[2] == 0.0f;
}

} // namespace

// World position of a model tag on the turret: the pose includes the turret bone controls (pitch, yaw and drop, World::turretBoneControls)
// through the entity angles (World::entityBones).
bool World::turretTag(Entity& t, const char* tag, Vec3& pos) {
    const auto bones = entityBones(t);
    auto it = bones.find(tag);
    if (it == bones.end()) return false;
    pos = it->second.position;
    return true;
}

// Relative pitch/yaw from tag_flash to a point, inside the arcs (0x51b940).
bool World::turretAnglesTo(Entity& t, const Vec3& point, Vec3& angles) {
    Vec3 pivot;
    if (!turretTag(t, "tag_flash", pivot)) return false;
    const TurretState& ts = *t.turret;
    const Vec3 a = toAngles(sub(point, pivot)), base = t.obj->get("angles").asVector();
    angles = {angleDelta(a[0], base[0]), angleDelta(a[1], base[1]), 0};
    return angles[0] <= ts.bottomArc && angles[0] >= ts.topArc && angles[1] <= ts.leftArc && angles[1] >= ts.rightArc;
}

// Aim at a sentient (0x51ba20): its eye when inside the arcs, else its origin + 2 (while firing first, else the
// other way round), else the eye with the pitch clamped (pitch 0 and the pivot height).
bool World::turretAimSentient(Entity& t, Entity& target, Vec3& point, Vec3& angles) {
    const Vec3 eye = sightEye(target, nullptr);
    Vec3 pivot;
    if (!turretTag(t, "tag_flash", pivot)) return false;
    const TurretState& ts = *t.turret;
    const Vec3 base = t.obj->get("angles").asVector();
    const Vec3 ea = toAngles(sub(eye, pivot));
    angles[1] = angleDelta(ea[1], base[1]);
    angles[2] = 0;
    if (angles[1] > ts.leftArc || angles[1] < ts.rightArc) return false;
    const Vec3 o = target.obj->get("origin").asVector();
    const Vec3 feet{o[0], o[1], o[2] + 2.0f};
    const float eyePitch = angleDelta(ea[0], base[0]);
    const float feetPitch = angleDelta(toAngles(sub(feet, pivot))[0], base[0]);
    auto inPitch = [&](float p) { return p <= ts.bottomArc && p >= ts.topArc; };
    if (ts.state == 1) {
        if (inPitch(eyePitch)) { point = eye; angles[0] = eyePitch; return true; }
        if (inPitch(feetPitch)) { point = feet; angles[0] = feetPitch; return true; }
    } else {
        if (inPitch(feetPitch)) { point = feet; angles[0] = feetPitch; return true; }
        if (inPitch(eyePitch)) { point = eye; angles[0] = eyePitch; return true; }
    }
    point = {eye[0], eye[1], pivot[2]};
    angles[0] = 0.0f;
    return true;
}

// A sentient the turret can engage (0x51c2c0): within maxRange², aimable and in clear sight from the barrel.
bool World::turretTargetValid(Entity& t, Entity& target, float* distSq) {
    const Vec3 d = sub(target.obj->get("origin").asVector(), t.obj->get("origin").asVector());
    const float dsq = dot(d, d);
    if (dsq >= t.turret->maxRangeSq) return false;
    Vec3 point, angles;
    if (!turretAimSentient(t, target, point, angles)) return false;
    Vec3 pivot;
    if (!turretTag(t, "tag_flash", pivot)) return false;
    if (collision_->sightBlocked(pivot, point, {0, 0, 0}, {0, 0, 0}, 0x801803, t.number, target.number) ||
        fxVisibility(pivot, point) < 0.2f) return false; // 0x51c260
    if (distSq) *distSq = dsq;
    return true;
}

// 0x51d6d0: the actor already owns the turret, else not while it is in use, else the enemy rules (automatic turrets
// always, manual ones only with an enemy closer than 256 units, 0x51d640).
bool World::turretUsableBy(Entity& actor, Entity& turret) {
    TurretState& ts = *turret.turret;
    if (actor.usingTurret == turret.obj && ts.owner == actor.obj && ts.inUse) return true;
    if (ts.inUse) return false;
    if (!(ts.flags & 2u)) {
        Entity* enemy = entityOf(actor.obj->get("enemy"));
        if (enemy && isSentient(*enemy)) {
            const Vec3 d = sub(enemy->obj->get("origin").asVector(), actor.obj->get("origin").asVector());
            if (!(dot(d, d) < 65536.0f)) return true;
        } else {
            return true;
        }
    }
    return turretEnemyAllows(actor, turret);
}

// 0x51d3c0: whether the actor's enemy leaves the turret worth taking.
bool World::turretEnemyAllows(Entity& actor, Entity& t) {
    const TurretState& ts = *t.turret;
    const Vec3 actorPos = actor.obj->get("origin").asVector(), turretPos = t.obj->get("origin").asVector();
    Entity* held = actor.usingTurret ? entityOf(Value(actor.usingTurret)) : nullptr;
    if (held && held != &t && held->turret && held->turret->owner == actor.obj) { // 0x51d330: planar distance, the held one must be closer
        const Vec3 a = sub(turretPos, actorPos), b = sub(held->obj->get("origin").asVector(), actorPos);
        if (!(b[0] * b[0] + b[1] * b[1] < a[0] * a[0] + a[1] * a[1])) return false;
    }
    Entity* enemy = entityOf(actor.obj->get("enemy"));
    if (!enemy || !isSentient(*enemy)) return true;
    const auto rec = actor.sentientInfo.find(enemy->obj.get());
    const SentientInfo info = rec != actor.sentientInfo.end() ? rec->second : SentientInfo{};
    const Vec3 enemyPos = enemy->obj->get("origin").asVector();
    const Vec3 toEnemy = sub(enemyPos, turretPos);
    if (timeMs_ - info.lastKnownMs >= int64_t(ts.suppressionTime * 1000.0f)) return true;
    if (!(dot(toEnemy, toEnemy) < ts.maxRangeSq)) return true;
    const Vec3 moved = sub(enemyPos, info.lastKnownPos);
    if (!(moved[0] * moved[0] + moved[1] * moved[1] < 4096.0f)) return true;
    if (info.visible) {
        Vec3 point, angles;
        if (turretAimSentient(t, *enemy, point, angles)) return true;
    } else {
        const Vec3 ang = t.obj->get("angles").asVector();
        const float p = ang[0] * float(M_PI) / 180.0f, y = ang[1] * float(M_PI) / 180.0f;
        const Vec3 forward{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), -std::sin(p)};
        if (!(dot(forward, toEnemy) < 0.0f)) return true;
    }
    Vec3 weapon, aim;
    if (!turretTag(t, "tag_weapon", weapon) || !turretTag(t, "tag_aim", aim)) return false;
    const Vec3 dir = normalized(Vec3{weapon[0] - aim[0], weapon[1] - aim[1], 0});
    const Vec3 start{weapon[0] + dir[0] * 30.0f, weapon[1] + dir[1] * 30.0f, aim[2]};
    const Vec3 eye = sightEye(*enemy, nullptr);
    return collision_->sightBlocked(start, eye, {0, 0, 0}, {0, 0, 0}, 0x801803, actor.number, enemy->number) || fxVisibility(start, eye) < 0.2f;
}

void World::turretSetState(Entity& t, int state) {
    TurretState& ts = *t.turret;
    if (ts.state == state) return;
    ts.state = state;
    vm_.notify(t.obj, "turretstatechange");
}

// Aiming state machine (0x51bd40): idle → aiming (2) when the barrel is within 5° of the wanted angles or 250 ms
// after engagement started; aiming → firing (1) once the yaw convergence time has passed.
void World::turretUpdateState(Entity& t, bool aiming, const Vec3& point, const Vec3& angles) {
    TurretState& ts = *t.turret;
    if (!aiming) {
        turretSetState(t, 0);
    } else if (ts.state == 0) {
        const bool early = timeMs_ < ts.engageStartMs + 250;
        const bool off = std::fabs(angleDelta(ts.pitch, angles[0])) >= 5.0f || std::fabs(angleDelta(ts.yaw, angles[1])) >= 5.0f;
        if (!(early && off)) {
            turretSetState(t, 2);
            if (ts.engageStartMs + int64_t(ts.yawConvergenceTime * 1000.0f) - timeMs_ < 0) turretSetState(t, 1);
        }
    } else if (ts.state == 2) {
        if (ts.engageStartMs + int64_t(ts.yawConvergenceTime * 1000.0f) - timeMs_ < 0) turretSetState(t, 1);
    }
    ts.flags |= 0x40u;
    ts.aimPoint = point;
    ts.wantAngles = angles;
}

// Engage a point or non-sentient entity (0x51c1e0 / 0x51be80).
bool World::turretEngagePoint(Entity& t, Entity* target, const Vec3& point, bool fire) {
    TurretState& ts = *t.turret;
    if (target && ts.engaged != target->obj) {
        ts.engaged = target->obj;
        ts.engageStartMs = timeMs_;
        ts.flags &= ~8u;
    }
    Vec3 angles;
    if (!turretAnglesTo(t, point, angles)) {
        ts.flags &= ~0x40u;
        return false;
    }
    turretUpdateState(t, fire, point, angles);
    return true;
}

// Engage a sentient with the convergence miss (0x51bef0): until the convergence time has passed, aim beside the
// target (63 units off the line of fire, on the side the target faces), closing in linearly, then at it.
// convergenceMs is the time base of the closing fraction, -1 for the turret's own; the gate reads the turret's.
bool World::turretEngageSentient(Entity& t, Entity& target, bool fire, int convergenceMs) {
    TurretState& ts = *t.turret;
    if (ts.engaged != target.obj) {
        ts.engaged = target.obj;
        ts.engageStartMs = timeMs_;
        ts.flags &= ~8u;
    }
    Vec3 point, angles;
    if (!turretAimSentient(t, target, point, angles)) return false;
    const int conv = int(ts.yawConvergenceTime * 1000.0f);
    const int base = convergenceMs < 0 ? conv : convergenceMs;
    if (0 < conv - timeMs_ + ts.engageStartMs) {
        Vec3 pivot;
        if (!turretTag(t, "tag_flash", pivot)) return false;
        const Vec3 o = target.obj->get("origin").asVector();
        if (!(ts.flags & 8u)) {
            ts.flags |= 8u;
            Vec3 side = normalized(Vec3{point[1] - pivot[1], pivot[0] - point[0], 0}); // perpendicular in xy
            side = scale(side, 63.0f);
            const Value ang = target.obj->get("angles");
            const float yaw = ang.isVector() ? ang.asVector()[1] * float(M_PI) / 180.0f : 0.0f;
            const Vec3 facing{std::cos(yaw), std::sin(yaw), 0};
            Vec3 off = dot(facing, side) < 0.0f ? scale(side, -1.0f) : side;
            for (float z : {o[2], point[2]}) {
                const Vec3 p{point[0] + off[0], point[1] + off[1], z};
                if (turretEngagePoint(t, nullptr, p, fire)) {
                    ts.aimOffset = normalized(sub(p, point));
                    if (z == point[2]) ts.aimOffset[2] = 0;
                    return true;
                }
            }
            ts.aimOffset = {0, 0, 0};
        } else if (base > 0) {
            const float f = (float(ts.engageStartMs - timeMs_ + base) / float(base)) * 30.0f;
            const Vec3 p = add(point, add(scale(ts.aimOffset, 33.0f), scale(ts.aimOffset, f)));
            if (turretEngagePoint(t, nullptr, p, fire)) return true;
        }
    }
    turretUpdateState(t, fire, point, angles);
    return true;
}

// No target: drop the engaged target and stop (0x51b850).
void World::turretIdle(Entity& t) {
    TurretState& ts = *t.turret;
    ts.engaged.reset();
    ts.flags &= ~0x48u;
    turretSetState(t, 0);
}

// Turning towards the wanted angles (0x51b610 / 0x51b4e0): with a target, at the rate that reaches them by the end of
// the convergence time (pitch: pitch convergence, yaw: yaw convergence), clamped to the weapon's min/max
// vert/hor turn speeds; without one at 200°/s.
bool World::turretTurn(Entity& t, bool tracking) {
    TurretState& ts = *t.turret;
    const float dPitch = angleDelta(ts.wantAngles[0], ts.pitch), dYaw = angleDelta(ts.wantAngles[1], ts.yaw);
    float rate[2] = {200.0f, 200.0f};
    if (tracking) {
        const float frameMs = 50.0f;
        rate[0] = std::fabs(dPitch) * 1000.0f / frameMs;
        rate[1] = std::fabs(dYaw) * 1000.0f / frameMs;
        const int64_t pitchLeft = ts.engageStartMs + int64_t(ts.pitchConvergenceTime * 1000.0f) - timeMs_;
        const int64_t yawLeft = ts.engageStartMs + int64_t(ts.yawConvergenceTime * 1000.0f) - timeMs_;
        if (yawLeft > 0 && frameMs < float(yawLeft)) rate[1] *= frameMs / float(yawLeft);
        if (pitchLeft > 0 && frameMs < float(pitchLeft)) rate[0] *= frameMs / float(pitchLeft);
        const auto* w = weapon(ts.weapon);
        rate[0] = std::clamp(rate[0], weaponNumber(w, "minvertturnspeed"), std::max(weaponNumber(w, "minvertturnspeed"), weaponNumber(w, "maxvertturnspeed")));
        rate[1] = std::clamp(rate[1], weaponNumber(w, "minhorturnspeed"), std::max(weaponNumber(w, "minhorturnspeed"), weaponNumber(w, "maxhorturnspeed")));
    }
    // 0x51b6e8: while the gunner's pitch bound is active (0x200) and the drop pitch is in use (0x100), pitch turns at 360°/s.
    if ((ts.flags & 0x200u) && (ts.flags & 0x100u)) rate[0] = 360.0f;
    const float d[2] = {dPitch, dYaw};
    float* cur[2] = {&ts.pitch, &ts.yaw};
    bool reached = true; // 0x51b763
    for (int i = 0; i < 2; ++i) {
        const float step = rate[i] * 0.05f;
        if (std::fabs(d[i]) > step) reached = false;
        *cur[i] += std::clamp(d[i], -step, step);
    }
    // 0x51b779..0x51b7c5: the AI gunner's pitch bound (+0xa8, set by the pose step 0x549ba0). Beyond it (above with 0x400,
    // below without) the excess becomes the bone-control drop e+0x78 (0x51b7a3); within it the drop-pitch flag 0x100 is
    // cleared.
    if (ts.flags & 0x200u) {
        const bool beyond = (ts.flags & 0x400u) ? ts.pitch < ts.pitchLimit : ts.pitch > ts.pitchLimit;
        if (beyond) ts.drop = ts.pitch - ts.pitchLimit;
        else ts.flags &= ~0x100u;
    }
    t.obj->set("$turretangles", Value(Vec3{ts.pitch, ts.yaw, 0}));
    return reached;
}

int World::debugFireTurrets() {
    int n = 0;
    for (const auto& e : entities_)
        if (e->turret && !e->obj->removed) {
            shootTurret(*e);
            const Vec3 o = e->obj->get("origin").isVector() ? e->obj->get("origin").asVector() : Vec3{0, 0, 0};
            print("debug turret " + e->obj->get("model").toString() + " at " + std::to_string(o[0]) + "," + std::to_string(o[1]) + "," + std::to_string(o[2]) + " yaw " + std::to_string(e->turret->yaw));
            ++n;
        }
    return n;
}

// One shot (0x51b250 → 0x51ada0): countdown = fireTime · 3; a bullet from tag_flash along the barrel, or, with the aim flag and
// the barrel on the engaged entity, towards the aim point (offset 0x5501e0, or the near miss 0x550740 while converging or in smoke);
// the end point gets the spread disc (0x531210) of aiSpread (AI or no gunner) or playerSpread, range 8192.
// docs/spec/turrets.md "Turret shot".
// The own flag of the turret fire event (0x4b7892..0x4b78af; the patch 1.3 MP executable 0x4d7143..0x4d7197): the shown
// player state has a turret bit of eFlags 0x300 and its view lock entity is the firing turret. The shown player state
// is the own one, or the followed client's for a spectator (the server copies it, docs/spec/mp-spectate.md).
bool World::turretShownAsOwn(const Entity& t, const Entity* user) const {
    if (mpRemote_) return (playerOnTurret() && playerTurret_ == &t) || remoteFollowTurret_ == &t;
    if (!user || !user->isPlayer) return false;
    if (!mp_) return true;
    if (mp_->localClient < 0 || size_t(mp_->localClient) >= mp_->clients.size()) return false;
    const int gunner = mpClientOf(*user);
    if (gunner < 0) return false;
    return gunner == mp_->localClient || mpFollowing(mp_->localClient) == gunner;
}

void World::shootTurret(Entity& t, bool bullet) {
    namespace ts_ = turretshot;
    TurretState& ts = *t.turret;
    const auto* w = weapon(ts.weapon);
    ts.fireCountdownMs = int(weaponNumber(w, "firetime") * 1000.0f) * 3;
    ++ts.fireCount;
    Vec3 muzzle;
    if (!turretTag(t, "tag_flash", muzzle)) {
        print("turret " + t.obj->get("model").toString() + " has no tag_flash");
        return;
    }
    const Vec3 base = t.obj->get("angles").asVector();
    // The muzzle frame (0x51ab60): forward along the barrel, right and up of the same angles (no roll).
    const Axis frame = anglesAxis({base[0] + ts.pitch, base[1] + ts.yaw, 0});
    const Vec3 right{-frame[1][0], -frame[1][1], -frame[1][2]}, up = frame[2];
    Vec3 dir = frame[0];
    Entity* target = ts.engaged ? entityOf(Value(ts.engaged)) : nullptr;
    if (target && target->obj->removed) target = nullptr;
    // 0x51b250 passes the aim flag only for a user that is not a client (+0xfc): for the player it is 0, so the player's
    // shots always go along the barrel, even when an AI gunner or a script left an engaged target and flag 0x40 behind.
    Entity* owner = ts.inUse && ts.owner ? entityOf(Value(ts.owner)) : nullptr;
    // A network client's world knows the user of its own turret only; every turret that fires on the stock MP maps has a
    // client on it, so its locally traced impacts take the client's start and spread too.
    const bool clientUser = (owner && owner->isPlayer) || mpRemote_;
    // A client's shot leaves the view line, not the barrel (0x51ab60 with a client user; the 1.3 Linux dedicated server
    // 0x810a880): the frame's axes are those of the user's view angles, which the view clamp keeps at the turret's angles
    // plus its aim, and the start is the view origin (the turret's tag_player, 0x4e8b70 / 0x80f8916) moved along the view
    // by the distance from there to tag_flash. So the bullets go where the reticle is, not below it by the height of
    // the eye over the barrel (docs/spec/turrets.md "Turret shot").
    const Vec3 flashAt = muzzle; // the effects stay on the model's tag_flash
    if (clientUser) {
        Vec3 eye;
        if (turretTag(t, "tag_player", eye)) muzzle = ts_::madd(eye, dir, std::sqrt(ts_::dot(ts_::sub(muzzle, eye), ts_::sub(muzzle, eye))));
    }
    if ((ts.flags & 0x40u) && !clientUser) {
        // 0x51ae0b..0x51ae5b: flag 0x80 is set when the aim point is not in front of the muzzle (dot <= 0). No reader of it
        // was found in the turret code.
        if (ts_::dot(ts_::sub(ts.aimPoint, muzzle), dir) > 0.0f) ts.flags &= ~0x80u;
        else ts.flags |= 0x80u;
        const float vis = fxVisibility(muzzle, ts.aimPoint); // 0x48b090 from the muzzle to the aim point
        const int64_t left = ts.engageStartMs + int64_t(ts.yawConvergenceTime * 1000.0f) - timeMs_; // +0x24 + +0x54 - level time
        bool onTarget = false;
        if (target) { // 0x51acf0
            const Vec3 o = target->obj->get("origin").asVector();
            const Vec3 d = ts_::sub(o, muzzle);
            const Vec3 end = ts_::madd(muzzle, dir, std::sqrt(ts_::dot(d, d)));
            // Sentients are linked with the box (-15, -15, 0)..(15, 15, height) (World::syncEntityClips); an entity without
            // contents (a script_origin, a dead actor) is never met. TODO(spec): the clip model trace of other entities
            // (0x44b260 / 0x4191a0, brush models and models with contents) is not modelled; they count as not met.
            if (isSentient(*target) && isAlive(*target) && entityContents(*target) != 0) {
                const float h = target->isActor ? 72.0f : playerClipHeight(*target);
                onTarget = ts_::segmentHitsBox(muzzle, end, {o[0] - 15.0f, o[1] - 15.0f, o[2]}, {o[0] + 15.0f, o[1] + 15.0f, o[2] + h});
            }
        }
        const ts_::AimStep step = ts_::aimStep(true, onTarget, left, vis);
        if (step != ts_::AimStep::Barrel) {
            const float u1 = ts_::unitDraw(nextRand()), u2 = ts_::unitDraw(nextRand());
            const Vec3 nd = step == ts_::AimStep::NearMiss ? ts_::nearMissDir(ts.aimPoint, muzzle, up, u1, u2)
                                                           : ts_::offsetDir(ts.aimPoint, muzzle, up, u1, u2);
            if (ts_::keepsCone(nd, dir)) dir = nd;
        }
    }
    // Bullet end (0x5312b0 → 0x531210): spread playerSpread (+0x88) for a client user, else aiSpread (+0x84).
    const float spread = clientUser ? ts.playerSpread : ts.aiSpread;
    const int r1 = nextRand(), r2 = nextRand();
    const Vec3 shotEnd = ts_::bulletEnd(muzzle, dir, right, up, spread, r1, r2);
    // The damage attacker is the turret's user, or the world without one (0x51ada0 → 0x5312b0).
    Entity* user = ts.inUse && ts.owner ? entityOf(Value(ts.owner)) : nullptr;
    lastTurretShot_ = {t.number, muzzle, shotEnd};
    if (bullet) fireBullet(t, muzzle, shotEnd, weaponDamage(ts.weapon), user, ts.weapon);
    // A client's turret fire is heard by the bots as its own shots are (docs/spec/mp-bots.md "Hearing").
    if (mp_ && user && user->isPlayer)
        if (const int cl = mpClientOf(*user); cl >= 0) {
            mp_->clients[size_t(cl)].lastShotMs = timeMs_;
            mp_->clients[size_t(cl)].lastShotPos = muzzle;
        }
    // EV_FIRE_WEAPON_MG42 (0xaf, sent at 0x51afc1) → cgame 0x4b7800: for an entity that is not the local client
    // the muzzle flash 0x4b6660 plays the weapon's worldFlashEffect (0xf48e48) at the model's tag_flash; fireSound
    // (empty for the MG42s) plays too. The event also shakes the view (0x4bf5e0 with scale 0.05, 100 ms, radius 100 at the entity origin, ViewShake). The effect is bolted on tag_flash of the turret entity.
    // In the killcam of the local client the live shot is not shown: its flash, fire sound and shake are an event of the archived frame,
    // replayed with it (docs/spec/mp-hud.md "Turrets in the killcam"); a network client plays the events of the snapshots it gets.
    const bool hide = mp_ && !mpRemote_ && mpLocalInKillcam();
    if (!hide) shakeEvents_.push_back({t.obj->get("origin").asVector(), 0.05f, 100, 100.0f, timeMs_});
    // The same event (0x4bb069..0x4bb0b6) pings the compass for the entity at es +0xa4 (the turret user) when it is an actor (type 9):
    // 50 ms at the turret's origin (centity +0x148) through 0x4c0e20. The centity byte +0x140 it tests is "present in the
    // current snapshot": 0x4a4336 clears it on every entity of the old snapshot and sets it for the new snapshot's entities and the
    // own player. The ping is skipped when the entity number in the event's entity state (+0xa8) equals the snapshot word +0x570. The
    // snapshot's player state starts 8 bytes in (the fire handler 0x4b789e tests the eFlags ps+0x7c at snapshot +0x84), so +0x570 is ps
    // +0x568, the turret the local player is on (written by the turret use, 0x51db8d). The ping needs an actor user, and a turret the
    // player is on has the player as its user, so the skip never decides anything and is not modelled.
    // TODO(spec): the snapshot membership of the user (the server's PVS / broadcast test; every actor counts as in it).
    if (user && !user->isPlayer && user->obj->kind == "actor")
        compassPing(*user, t.obj->get("origin").asVector(), 50);
    // The flash 0x4b6660 takes the weapon's viewFlashEffect (0xf48e44) for the turret the shown player state is on (eFlags
    // 0x300 and the view lock entity is this turret, 0x4b7892..0x4b78af; the patch 1.3 MP executable 0x4d7143..0x4d7197 ->
    // 0x4d5c50, weapon info +0xc0, not in third person) and worldFlashEffect (0xf48e48; +0xc4) for every other turret.
    // The shown player state is the own one, or the followed client's in a killcam or a spectator's follow view.
    const std::string worldFlash = weaponField(ts.weapon, "worldFlashEffect"), viewFlash = weaponField(ts.weapon, "viewFlashEffect");
    const std::string& flash = turretShownAsOwn(t, user) ? viewFlash : worldFlash;
    if (!flash.empty() && !hide) fxEvents_.push_back({flash, flashAt, dir, t.number, "tag_flash"});
    // Shell eject: the same handler 0x4b7800 calls CG_EjectWeaponBrass (0x4b7730, 0x4b79dc) unless boltAction (+0x328) is set:
    // shellEjectEffect bolted on tag_brass. No shipped turret weapon (mg42_bipod_*, mg42_tank_*) defines shellEjectEffect, so
    // nothing ejects in the shipped data. The turret fire event is always 0xaf (0x51afc1), never the last-shot event 0xa0, and no shipped
    // weapon file of a turret (mg42_*) has a lastShotEjectEffect key (checked in all weapons/sp/mg42_*), so lastShotEjectEffect is moot.
    const std::string brass = weaponField(ts.weapon, "shellEjectEffect");
    Vec3 brassAt;
    if (!brass.empty() && brass != "none" && std::atoi(weaponField(ts.weapon, "boltAction").c_str()) == 0 && turretTag(t, "tag_brass", brassAt))
        if (!hide) fxEvents_.push_back({brass, brassAt, dir, t.number, "tag_brass"});
    const std::string fireSnd = weaponField(ts.weapon, "fireSound");
    if (!fireSnd.empty() && !hide) startSound(fireSnd, &flashAt);
    if (mp_ && !mpRemote_) { // archived with the frame for the killcam
        ArchivedEvent ev;
        ev.kind = ArchivedEvent::TurretShot;
        ev.name = worldFlash;
        ev.viewName = viewFlash;
        ev.playerName = fireSnd;
        ev.a = flashAt;
        ev.b = dir;
        ev.owner = t.number;
        ev.shooter = user && user->isPlayer ? mpClientOf(*user) : -1;
        mpArchiveEvent(std::move(ev));
    }
}

// Fire sounds (0x51b320): the entity's loop sound is cleared; while the fire countdown (+0x6c, set to fireTime · 3 by
// a shot) runs it is loopFireSoundPlayer (info +0xae) when a client owns the turret and that is set, else
// loopFireSound (+0xac). The countdown drops by 50; when it ends and stopFireSound (+0xb0) is set the loop stops and
// stopFireSoundPlayer (+0xb2, client owner, 0x4d8360) or stopFireSound (event 0xb3) plays. Sound fields are set
// from the weapon at turret setup (0x51df70…0x51e04c).
// Every shipped turret weapon (mg42_bipod_*, mg42_tank_*) defines stopFireSound, so the case of a loop ending without a stop sound does not
// occur in the shipped data.
void World::turretFireSound(Entity& t, bool playerOwner) {
    TurretState& ts = *t.turret;
    std::string loop;
    if (ts.fireCountdownMs > 0) {
        const std::string playerLoop = weaponField(ts.weapon, "loopFireSoundPlayer");
        loop = playerOwner && !playerLoop.empty() ? playerLoop : weaponField(ts.weapon, "loopFireSound");
        ts.fireCountdownMs -= 50;
        const std::string stop = weaponField(ts.weapon, "stopFireSound");
        if (ts.fireCountdownMs < 1 && !stop.empty()) {
            loop.clear();
            const std::string playerStop = weaponField(ts.weapon, "stopFireSoundPlayer");
            const Vec3 at = t.obj->get("origin").asVector();
            const std::string& alias = playerOwner && !playerStop.empty() ? playerStop : stop;
            if (!(mp_ && !mpRemote_ && mpLocalInKillcam())) startSound(alias, &at);
            if (mp_ && !mpRemote_) { // the killcam replays the stop sound with its frame
                ArchivedEvent ev;
                ev.name = alias;
                ev.a = at;
                ev.owner = t.number;
                mpArchiveEvent(std::move(ev));
            }
            ++ts.stopSounds;
        }
    }
    setTurretLoop(t, loop);
}

void World::setTurretLoop(Entity& t, const std::string& loop) {
    TurretState& ts = *t.turret;
    // While the local client is in the killcam the live loop is silent (the replayed frame's loop plays instead, mpKillcamTurretLoops):
    // the loop state goes on, and starts to sound again when the killcam ends.
    const bool silent = mp_ && !mpRemote_ && mpLocalInKillcam();
    if (loop == ts.loopSound && !(ts.loopMuted && !silent && !loop.empty()) && !(silent && ts.loopHandle > 0)) return;
    if (ts.loopHandle > 0) stopSound(ts.loopHandle);
    ts.loopHandle = -1;
    ts.loopSound = loop;
    ts.loopMuted = false;
    if (loop.empty()) return;
    if (silent) {
        ts.loopMuted = true;
        return;
    }
    const Vec3 at = t.obj->get("origin").asVector();
    ts.loopHandle = startSound(loop, &at);
}

// 0x51cf10 (first think 0x51ced0 and restoredefaultdroppitch): raises the stock point tag_butt about tag_aim in 3
// degree steps (pitch -3·i, i = 0..30, the muzzle going up) and at the first step where a point trace (mask 0x800811,
// the turret passed) from the tag_aim pivot to the stock hits something stores -3·i + the turret's pitch as the drop
// pitch (info +0x4c). No hit in 31 steps leaves the drop pitch as it was. Done in the turret's yaw frame.
// The tag poses are the dobj's (model space, including the bone controls of the turret's current pitch and yaw, which
// entityBones poses through entityModels); the frame carrying the points to the world is AnglesToAxis of the full entity
// angles (e+0xe8: pitch, yaw and roll) at the entity origin (e+0xdc, 0x423430), not the yaw alone.
void World::restoreDefaultDropPitch(Entity& t) {
    TurretState& ts = *t.turret;
    const auto bones = entityBones(t);
    const auto ia = bones.find("tag_aim"), ib = bones.find("tag_butt");
    if (ia == bones.end() || ib == bones.end()) return;
    const Value ov = t.obj->get("origin"), av = t.obj->get("angles");
    if (!ov.isVector()) return;
    const Vec3 origin = ov.asVector();
    const Vec3 angles = av.isVector() ? av.asVector() : Vec3{0, 0, 0};
    // entityBones places the model by the yaw alone: back to model space (x forward, y left, z up).
    const Axis yawFrame = yawAxis(angles[1]);
    auto toModel = [&](const Vec3& w) {
        const Vec3 r = sub(w, origin);
        return Vec3{dot(r, yawFrame[0]), dot(r, yawFrame[1]), dot(r, yawFrame[2])};
    };
    const Vec3 pivot = toModel(ia->second.position), butt = toModel(ib->second.position);
    const Axis frame = anglesAxis(angles);
    const Vec3 start = axisApply(origin, frame, pivot);
    const float d0 = butt[0] - pivot[0], d1 = butt[1] - pivot[1], d2 = butt[2] - pivot[2];
    for (int i = 0; i <= 30; ++i) {
        const float p = float(i) * -3.0f * 3.14159265f / 180.0f, cp = std::cos(p), sp = std::sin(p);
        // d0 · forward − d1 · right + d2 · up of AngleVectors(pitch p) (right = (0,-1,0)).
        const float l0 = d0 * cp + d2 * sp, l1 = d1, l2 = -d0 * sp + d2 * cp;
        const Vec3 end = axisApply(origin, frame, {pivot[0] + l0, pivot[1] + l1, pivot[2] + l2});
        const TraceResult tr = collision_->trace(start, end, {0, 0, 0}, {0, 0, 0}, 0x800811, t.number);
        if (tr.fraction < 1.0f) {
            ts.dropPitch = float(i) * -3.0f + ts.pitch;
            return;
        }
    }
}

// The gun at the drop pitch, yaw 0, plain rate, state 0 (0x51b8a0 with 0, 0x51cc24, 0x51ce2b).
void World::turretHoldDrop(Entity& t) {
    TurretState& ts = *t.turret;
    turretSetState(t, 0);
    ts.wantAngles = {ts.dropPitch, 0, 0};
    turretTurn(t, false);
}

// The gun to (0, 0) at the tracking rates, state 0 (0x51b8a0 with 1); true when it got there in this step.
bool World::turretLevel(Entity& t) {
    turretSetState(t, 0);
    t.turret->wantAngles = {0, 0, 0};
    return turretTurn(t, true);
}

// 0x51c1a0: aim at a sentient and turn.
bool World::turretAimAndTurn(Entity& t, Entity& target, bool fire, int convergenceMs) {
    if (!turretEngageSentient(t, target, fire, convergenceMs)) return false;
    turretTurn(t, true);
    return true;
}

// 0x51c1e0: aim at a non-sentient entity's origin and turn.
bool World::turretAimEntityAndTurn(Entity& t, Entity& target, bool fire) {
    if (!turretEngagePoint(t, &target, target.obj->get("origin").asVector(), fire)) return false;
    turretTurn(t, true);
    return true;
}

// 0x54e3f0: enemy selection may take every sentient of the gunner's enemy team again.
void World::gunnerForgetIgnores(Entity& gunner) {
    const std::string own = gunner.obj->get("team").toString();
    const std::string other = own == "axis" ? "allies" : own == "allies" ? "axis" : "";
    if (other.empty()) return;
    for (const auto& ep : entities_) {
        if (!isSentient(*ep) || ep->obj->get("team").toString() != other) continue;
        auto it = gunner.sentientInfo.find(ep->obj.get());
        if (it != gunner.sentientInfo.end()) it->second.ignoreUntilMs = 0;
    }
}

// Target choice of an automatic gunner (docs/spec/turrets.md "Gunner target choice"); false: he gives the turret up.
bool World::turretGunnerThink(Entity& t, Entity& gunner) {
    TurretState& ts = *t.turret;
    if (!gunnerArrived(ts)) {
        turretHoldDrop(t);
        return true;
    }
    const Vec3 turretOrigin = t.obj->get("origin").asVector();
    const int convergenceMs = int(ts.yawConvergenceTime * 1000.0f);
    const int64_t suppressionMs = int64_t(ts.suppressionTime * 1000.0f);
    auto record = [&](Entity& x) -> SentientInfo& { return gunner.sentientInfo[x.obj.get()]; };
    auto ignored = [](Entity& x) { return x.obj->get("ignoreme").truthy(); };
    auto fresh = [&](Entity& x) {
        const SentientInfo& i = record(x);
        if (timeMs_ - i.lastKnownMs >= suppressionMs) return false;
        const Vec3 d = sub(x.obj->get("origin").asVector(), i.lastKnownPos);
        return d[0] * d[0] + d[1] * d[1] < 4096.0f;
    };
    auto clear = [&](Entity& x) { // 0x51c260
        const Vec3 from = sightEye(gunner, nullptr), to = sightEye(x, nullptr);
        return !collision_->sightBlocked(from, to, {0, 0, 0}, {0, 0, 0}, 0x801803, gunner.number, x.number) && !(fxVisibility(from, to) < 0.2f);
    };

    Entity* threat = ts.hitBy ? entityOf(Value(ts.hitBy)) : nullptr;
    if (!threat) ts.hitBy.reset();
    Entity* enemy = entityOf(gunner.obj->get("enemy"));
    if (enemy && !isSentient(*enemy)) enemy = nullptr;
    if ((ts.flags & 0x10u) && threat) enemy = threat;
    Entity* script = ts.target ? entityOf(Value(ts.target)) : nullptr;
    SentientInfo* info = nullptr;

    if (!enemy) {
        if (threat && record(*threat).ignoreUntilMs <= timeMs_) ts.hitBy.reset();
        gunnerForgetIgnores(gunner);
    } else {
        info = &record(*enemy);
        info->ignoreUntilMs = timeMs_ + 2000;
        const Vec3 toEnemy = sub(enemy->obj->get("origin").asVector(), turretOrigin);
        const float distSq = dot(toEnemy, toEnemy);
        if (ignored(*enemy) || !(distSq < ts.maxRangeSq)) {
            info = nullptr;
        } else {
            if (info->visible && turretAimAndTurn(t, *enemy, true, convergenceMs)) {
                ts.flags &= ~0x10u;
                info->ignoreUntilMs = 0;
                return true;
            }
            if (timeMs_ - gunner.ai.baseStateMs >= 1000) {
                const bool inFront = !(dot(forwardOf(t.obj->get("angles").asVector()), toEnemy) < 0.0f);
                const bool near = distSq < 65536.0f;
                const bool keepThreat = threat && ts.hitBy && (threat == enemy || record(*threat).ignoreUntilMs > timeMs_);
                if (!keepThreat && (info->visible || !inFront) && fresh(*enemy) && clear(*enemy)) {
                    ts.hitBy = enemy->obj;
                    if (near) info->ignoreUntilMs = 0;
                } else if (ts.hitBy) {
                    if (!fresh(*threat) || !clear(*threat)) {
                        ts.hitBy.reset();
                    } else if (threat == enemy) {
                        if (!(ts.flags & 0x10u) && inFront && !turretLevel(t)) { // 0x51ca98
                            if (near) info->ignoreUntilMs = 0;
                            return true;
                        }
                        info->ignoreUntilMs = 0;
                        return false;
                    }
                }
            }
        }
        if (script == enemy) script = nullptr;
    }

    // Suppression: the last known position of the sentient being engaged.
    Entity* engaged = ts.engaged ? entityOf(Value(ts.engaged)) : nullptr;
    if (engaged && isSentient(*engaged)) {
        info = &record(*engaged);
        if (!ignored(*engaged) && timeMs_ - info->lastKnownMs < suppressionMs) {
            const Vec3 known = info->lastKnownPos;
            const Vec3 point{known[0], known[1], (ts.flags & 0x40u) ? ts.aimPoint[2] : known[2] + 32.0f};
            if (turretEngagePoint(t, nullptr, point, true)) {
                turretTurn(t, true);
                info->ignoreUntilMs = 0;
                if (ts.hitBy == engaged->obj) ts.hitBy.reset();
                return true;
            }
        } else {
            info->lastKnownMs = 0;
        }
    } else if (info) {
        info->lastKnownMs = 0;
    }

    if (script) {
        const Vec3 d = sub(script->obj->get("origin").asVector(), turretOrigin);
        if (dot(d, d) < ts.maxRangeSq) {
            if (!isSentient(*script)) {
                if (turretAimEntityAndTurn(t, *script, true)) return true;
            } else if (record(*script).visible && turretAimAndTurn(t, *script, true, convergenceMs)) {
                return true;
            }
        }
    }
    if (!info || !info->visible) turretIdle(t);
    turretLevel(t);
    return true;
}

// Manual turret, with or without a gunner (0x51cc80); false: he gives the turret up.
bool World::turretManualThink(Entity& t, Entity* gunner) {
    TurretState& ts = *t.turret;
    if (gunner) {
        if (!gunnerArrived(ts)) {
            turretHoldDrop(t);
            return true;
        }
        if (ts.hitBy && !entityOf(Value(ts.hitBy))) ts.hitBy.reset();
        Entity* enemy = entityOf(gunner->obj->get("enemy"));
        if (enemy && !isSentient(*enemy)) enemy = nullptr;
        bool close = false;
        if (enemy) {
            const Vec3 o = enemy->obj->get("origin").asVector();
            const Vec3 toTurret = sub(o, t.obj->get("origin").asVector()), toGunner = sub(o, gunner->obj->get("origin").asVector());
            close = dot(toTurret, toTurret) < ts.maxRangeSq && dot(toGunner, toGunner) < 65536.0f; // 0x51cd03, 0x51cd20
        }
        if (ts.hitBy || close) return turretGunnerThink(t, *gunner);
        ts.flags &= ~0x10u;
        if (enemy) gunner->sentientInfo[enemy->obj.get()].ignoreUntilMs = timeMs_ + 2000;
        else gunnerForgetIgnores(*gunner);
    }
    const bool fire = ts.flags & 4u;
    Entity* script = ts.target ? entityOf(Value(ts.target)) : nullptr;
    // A freed target has no position any more (its script object lost its fields at the frame end, 0x467150 -> 0x464660).
    // G_FreeEntity does not clear other turrets' targets: its only turret pass (0x4d7e60 -> 0x51da40) frees the freed entity's own
    // turret info, so the turret keeps the pointer to the free slot. TODO(spec): what the think then reads from that slot; here the
    // target is ignored.
    if (script && script->obj->removed) script = nullptr;
    if (script) {
        const Vec3 d = sub(script->obj->get("origin").asVector(), t.obj->get("origin").asVector());
        if (dot(d, d) < ts.maxRangeSq) {
            if (!isSentient(*script)) {
                turretAimEntityAndTurn(t, *script, fire);
                return true;
            }
            if (turretAimAndTurn(t, *script, fire, 0)) return true;
        }
    }
    if (gunner && script) turretLevel(t);
    else turretIdle(t);
    return true;
}

// Turret think for one turret (0x51d250).
void World::thinkTurret(Entity& t) {
    // A network client's copy of a turret is aimed by the server's entity state (angles2, docs/spec/turrets.md
    // "Multiplayer"); it thinks nothing of its own. (Its think took a gun another client is on for an unmanned one and
    // turned it towards the drop pitch between the snapshots.)
    if (mpRemote_) return;
    TurretState& ts = *t.turret;
    ts.drop = 0.0f; // 0x51d279: e+0x78, set again by the turn (0x51b7a3)
    if (!ts.dropPitchDone) { // the first think (0x51ced0) computes the drop pitch
        ts.dropPitchDone = true;
        restoreDefaultDropPitch(t);
    }
    Entity* owner = ts.inUse && ts.owner ? entityOf(Value(ts.owner)) : nullptr;
    if (owner && owner->isActor && !isAlive(*owner)) { // a dead gunner leaves the turret (state finish 0x549b20)
        owner->usingTurret.reset();
        releaseTurret(t);
        owner = nullptr;
    }
    if (owner && owner->isPlayer) return; // the player aims
    ts.firing = false; // multiplayer: a gun without a client user has eFlags 0x40 off (0x810bee5)
    // A network client's turret sounds follow the server's entity state and events (mpSetRemoteTurretSound).
    if (!mpRemote_) turretFireSound(t, false);
    const bool ai = ts.flags & 1u, automatic = ts.flags & 2u;
    // Enemy team of the turret team (table {0, 2, 1, 0, 0} in 0x51c400): axis ↔ allies, others none.
    const std::string enemyTeam = ts.team == 1 ? "allies" : ts.team == 2 ? "axis" : "";
    Entity* scriptTarget = ts.target ? entityOf(Value(ts.target)) : nullptr;
    if (scriptTarget && scriptTarget->obj->removed) scriptTarget = nullptr; // freed: see turretManualThink
    auto inRange = [&](Entity& e) {
        const Vec3 d = sub(e.obj->get("origin").asVector(), t.obj->get("origin").asVector());
        return dot(d, d) < ts.maxRangeSq;
    };
    auto engageScript = [&]() -> bool {
        if (!scriptTarget || !inRange(*scriptTarget)) return false;
        if (isSentient(*scriptTarget)) return turretEngageSentient(t, *scriptTarget);
        return turretEngagePoint(t, scriptTarget, scriptTarget->obj->get("origin").asVector());
    };
    bool tracking = false;
    if (automatic && !ai) {
        // Automatic without AI (0x51c540 / 0x51c400): keep the engaged sentient for 4 s or while valid; scan one
        // more enemy sentient per frame and switch when it is valid and closer.
        Entity* cur = ts.engaged ? entityOf(Value(ts.engaged)) : nullptr;
        Entity* pick = nullptr;
        float curD = 0;
        if (cur && (ts.flags & 0x40u) && isSentient(*cur)) {
            if (timeMs_ <= ts.engageStartMs + 4000) pick = cur;
            else if (!cur->obj->get("ignoreme").truthy() && turretTargetValid(t, *cur, &curD)) pick = cur;
        }
        if (!(pick == cur && cur && timeMs_ <= ts.engageStartMs + 4000)) {
            std::vector<Entity*> enemies;
            for (const auto& ep : entities_)
                if (isSentient(*ep) && !enemyTeam.empty() && ep->obj->get("team").toString() == enemyTeam) enemies.push_back(ep.get());
            if (enemies.empty()) {
                ts.scanIndex = -1;
            } else {
                ts.scanIndex = (ts.scanIndex + 1) % int(enemies.size());
                Entity* c = enemies[size_t(ts.scanIndex)];
                float d = 0;
                if (!c->obj->get("ignoreme").truthy() && turretTargetValid(t, *c, &d) && (!pick || d < curD)) pick = c;
            }
        }
        if (pick && turretEngageSentient(t, *pick)) tracking = true;
        else if (engageScript()) tracking = true;
        else turretIdle(t);
        turretTurn(t, tracking);
        return;
    }
    // 0x51d2ca: a gunner only while the bottom state of his stack is the turret state (actor +0x8).
    Entity* gunner = owner && owner->isActor && owner->ai.stack[0] == AiTurret ? owner : nullptr;
    if (!gunner && ai) { // 0x51d2e2 -> 0x51b8a0 with ebx = 0: the unmanned turret turns to (drop pitch, yaw 0).
        turretHoldDrop(t);
        return;
    }
    const bool keep = gunner && automatic ? turretGunnerThink(t, *gunner) : turretManualThink(t, gunner);
    if (!keep && gunner) turretStateFinish(*gunner); // 0x54b020
}


} // namespace iw2::game
