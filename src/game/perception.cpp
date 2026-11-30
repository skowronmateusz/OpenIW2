// AI perception after the executable's per-frame actor update 0x4fe890: one sight check (0x54d0a0 / 0x54ca60), then
// enemy selection by threat (0x54e230 / 0x54dea0). docs/spec/ai.md, "Perception".
#include "game/world.h"

#include "game/bulletdamage.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <strings.h>

namespace iw2::game {

using namespace script;

namespace {

Vec3 sub(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
float dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

float fieldFloat(const ObjectPtr& o, const char* key, float def) {
    const Value v = o->get(key);
    return v.isNumber() ? v.asFloat() : def;
}

// Team → the team it fights (table {0, 2, 1, 0, 0} in 0x54d0a0 / 0x54e230: axis ↔ allies, others none).
std::string enemyTeam(const std::string& team) {
    if (team == "axis") return "allies";
    if (team == "allies") return "axis";
    return {};
}

constexpr uint32_t kSightMask = 0x280d803; // 0x54c760

} // namespace

// An entity with a sentient (+0x104). An actor keeps it while it dies, until the conversion to a corpse (0x4fca60), so the scans still find it
// up to the release 800 ms after the death; team "dead" takes it out of their masks then. Health plays no part (0x54e2e1 and the others).
bool World::isSentient(const Entity& e) const {
    if (e.isPlayer) return isAlive(e);
    return e.isActor && !e.isSpawner && !e.obj->removed && !e.ai.corpse;
}

// Eye position and (horizontal, unit) look direction. Actors: tag_eye (0x500910; origin + 64 without the tag, with
// the facing as direction). Player: origin + view height (+ lean) (0x4e8b70, playerEye() through eyePosition(); the
// view height is the front end's pmove value, so a crouched or prone player can hide behind low cover).
// 0x54c7d0 / 0x54c760: a sight trace (mask 0x280d803) from `from` to `to` that ignores the actor and the target and
// must be clear, and the visibility through effects (0x48b090) must be at least 0.2 (0x592020). With a non-zero
// `maxDistSq` (maxsightdistsqrd, +0x1770) the 3D distance² must not exceed it, nor the fog limit 0x1c61038 (FLT_MAX at
// level start, 0x4d9c93; the fog command 0x4e96e0 sets it to ((far - near) * 0.828 + near)² for linear fog, density 1,
// and back to FLT_MAX otherwise); without a maxsightdistsqrd neither limit applies (0x54c7d0 jumps to 0x54c821).
bool World::actorSightClear(Entity& actor, Entity& target, const Vec3& from, const Vec3& to, float maxDistSq) {
    if (maxDistSq != 0.0f) {
        const float dx = to[0] - from[0], dy = to[1] - from[1], dz = to[2] - from[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > maxDistSq || d2 > fogSightSq_) return false;
    }
    if (collision_->sightBlocked(from, to, {0, 0, 0}, {0, 0, 0}, kSightMask, actor.number, target.number)) return false;
    return !(fxVisibility(from, to) < 0.2f);
}

Vec3 World::sightEye(Entity& e, Vec3* forward) {
    if (e.eyeFrameMs != timeMs_) {
        e.eyeFrameMs = timeMs_;
        const Vec3 o = e.obj->get("origin").asVector();
        const Value ang = e.obj->get("angles");
        const float yaw = ang.isVector() ? ang.asVector()[1] * float(M_PI) / 180.0f : 0.0f;
        e.eyeForward = {std::cos(yaw), std::sin(yaw), 0};
        e.eyePos = e.isActor ? Vec3{o[0], o[1], o[2] + 64.0f} : eyePosition(e);
        const Value model = e.obj->get("model");
        const assets::XModelParts* parts = e.isActor && model.isString() ? skeleton(model.asString()) : nullptr;
        int eyeBone = -1;
        if (parts)
            for (size_t b = 0; b < parts->bones.size(); ++b)
                if (strcasecmp(parts->bones[b].name.c_str(), "tag_eye") == 0) { eyeBone = int(b); break; }
        if (eyeBone >= 0) {
            const assets::XPose pose = e.anim ? e.anim->pose(*parts) : assets::bindPose(*parts);
            const assets::Quat er = anglesQuat(ang.isVector() ? ang.asVector() : Vec3{0, 0, 0}); // as entityBones
            const Vec3 p = assets::rotate(er, pose.position[size_t(eyeBone)]);
            e.eyePos = {o[0] + p[0], o[1] + p[1], o[2] + p[2]};
            Vec3 f = assets::rotate(assets::multiply(er, pose.rotation[size_t(eyeBone)]), {1, 0, 0});
            const float l = std::sqrt(f[0] * f[0] + f[1] * f[1]);
            if (l > 0) e.eyeForward = {f[0] / l, f[1] / l, 0};
        } else if (e.isActor && parts) {
            // 0x500910 looks tag_eye (scr const 0x1c7f156, string 0x589f94) up in the whole DObj (0x4d74b0), so a tag_eye
            // of an attached model (the head) counts; only without one it warns (0x589b84) and uses origin + 64 (0x56f6e0).
            const assets::Quat er = anglesQuat(ang.isVector() ? ang.asVector() : Vec3{0, 0, 0}); // as entityBones
            for (const HitBoxModel& m : entityModels(e)) {
                for (size_t b = 0; b < m.parts->bones.size(); ++b) {
                    if (strcasecmp(m.parts->bones[b].name.c_str(), "tag_eye") != 0) continue;
                    const Vec3 p = assets::rotate(er, m.position[b]);
                    e.eyePos = {o[0] + p[0], o[1] + p[1], o[2] + p[2]};
                    Vec3 f = assets::rotate(assets::multiply(er, m.rotation[b]), {1, 0, 0});
                    const float l = std::sqrt(f[0] * f[0] + f[1] * f[1]);
                    if (l > 0) e.eyeForward = {f[0] / l, f[1] / l, 0};
                    eyeBone = int(b);
                    break;
                }
                if (eyeBone >= 0) break;
            }
        }
    }
    if (forward) *forward = e.eyeForward;
    return e.eyePos;
}

// Distance and field-of-view test (0x54c840). maxDistSq 0 means unlimited; fovCos 0 means no cone.
// Like 0x54c7d0, the fog sight limit (0x1c61038, 0x4e96e0) applies only with a non-zero maxDistSq.
bool World::sightTest(Entity&, const Vec3& eye, const Vec3& forward, const Vec3& target, float fovCos, float maxDistSq) {
    const Vec3 d = sub(target, eye);
    const float distSq = dot(d, d);
    if (maxDistSq != 0.0f && (maxDistSq < distSq || distSq > fogSightSq_)) return false;
    if (fovCos != 0.0f) {
        const float f = dot(forward, d);
        if (f < 0.0f) return false;
        if (f * f < distSq * fovCos * fovCos) return false;
    }
    return true;
}

// 0x54ce10: the cached sight of a sentient (the actor's per-sentient record +0x1774: +0 visible, +4 check time) when
// it was checked and the check is at most `withinMs` old, else a new sight check (0x54ca60 with the actor's fovcosine
// +0x176c and maxsightdistsqrd +0x1770), whose result is the target's visibility (0x54cc5b).
bool World::seesWithin(Entity& actor, Entity& target, int64_t withinMs) {
    auto it = actor.sentientInfo.find(target.obj.get());
    if (it != actor.sentientInfo.end() && it->second.lastCheckMs != 0 && it->second.lastCheckMs + withinMs >= timeMs_)
        return it->second.visible;
    sightCheck(actor, target);
    it = actor.sentientInfo.find(target.obj.get());
    return it != actor.sentientInfo.end() && it->second.visible;
}

// Sight check of one sentient (0x54ca60) and the target's reciprocal knowledge when it is an actor. Returns
// whether a trace was made.
bool World::sightCheck(Entity& actor, Entity& target) {
    Vec3 fwd;
    const Vec3 eye = sightEye(actor, &fwd);
    Vec3 targetFwd;
    const Vec3 targetEye = sightEye(target, &targetFwd);
    const Value cur = actor.obj->get("enemy"), fav = actor.obj->get("favoriteenemy");
    const bool focus = (cur.isObject() && cur.asObject() == target.obj) || (fav.isObject() && fav.asObject() == target.obj);
    const float fov = focus ? 0.0f : fieldFloat(actor.obj, "fovcosine", 0.0f);
    const float maxd = fieldFloat(actor.obj, "maxsightdistsqrd", 0.0f);
    bool vis = false, traced = false;
    if (sightTest(actor, eye, fwd, targetEye, fov, maxd)) {
        traced = true;
        // 0x54c760 → 0x44c3c0: a sight trace that ignores the actor and the target, then visibility ≥ 0.2 (0x48b090).
        vis = actorSightClear(actor, target, eye, targetEye, 0.0f);
    }
    SentientInfo& info = actor.sentientInfo[target.obj.get()];
    info.visible = vis;
    info.lastCheckMs = timeMs_;
    if (!vis) return traced;
    const bool onTurret = actorOwnsTurret(actor); // 0x54afd0 (0x54cc42)
    info.lastSeenMs = timeMs_;
    if (!onTurret) info.ignoreUntilMs = 0;
    auto remember = [this](Entity& who, Entity& about, SentientInfo& in) { // 0x500c50
        in.lastKnownMs = timeMs_;
        in.lastKnownPos = about.obj->get("origin").asVector();
        in.lastKnownNode = about.cachedNode; // 0x500ca2
        in.ownPosThen = who.obj->get("origin").asVector();
    };
    remember(actor, target, info);
    // 0x54cd3e..0x54cd6b: the target's own sighting of the actor is skipped when either of them owns a turret.
    if (target.isActor && !onTurret && !actorOwnsTurret(target)) {
        const bool tvis = sightTest(target, targetEye, targetFwd, eye, fieldFloat(target.obj, "fovcosine", 0.0f),
                                    fieldFloat(target.obj, "maxsightdistsqrd", 0.0f));
        SentientInfo& back = target.sentientInfo[actor.obj.get()];
        back.visible = tvis;
        back.lastCheckMs = timeMs_;
        if (tvis) {
            back.lastSeenMs = timeMs_;
            back.ignoreUntilMs = 0;
            remember(target, actor, back);
        }
    }
    return traced;
}

int World::nearestNodeWithin(const Vec3& p, float radius) const {
    int best = -1;
    float bestD = radius * radius;
    for (size_t i = 0; i < paths_.size(); ++i) {
        const auto& q = paths_.position(i);
        const float d = (p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]);
        if (d <= bestD) { bestD = d; best = int(i); }
    }
    return best;
}

// 0x54afd0: the actor has a turret recorded (+0x2114) and that turret's owner (+0xf4) is the actor itself. A turret handed over with
// useturret is not owned until the actor's turret state takes it on its next think.
bool World::actorOwnsTurret(const Entity& actor) {
    if (!actor.usingTurret) return false;
    const Entity* t = entityOf(Value(actor.usingTurret));
    return t && t->turret && t->turret->owner == actor.obj;
}

// Accuracy of a sentient at a distance for the threat score (0x550da0). An actor's is its weapon's "AI vs AI" graph (not the
// graph of the kind of target, not the actor's accuracy field); the player's comes from the ai_player* dvars. The exe raises a
// drop error for an actor whose weapon has no such graph (0x550e29); here it counts 0.
float World::threatAccuracy(Entity& who, float dist) {
    if (!who.isActor) {
        auto dv = [this](const char* name, float def, float lo, float hi) { return std::clamp(cvarFloat(name, def), lo, hi); };
        const float big = std::numeric_limits<float>::max();
        return playerThreatAccuracy(dist, dv("ai_playerNearAccuracy", 0.5f, 0.0f, 1.0f), dv("ai_playerNearRange", 800.0f, 0.0f, big),
                                    dv("ai_playerFarAccuracy", 0.1f, 0.0f, 1.0f), dv("ai_playerFarRange", 2000.0f, 0.0f, big));
    }
    const Value w = who.obj->get("weapon");
    const AccuracyGraph* g = w.isString() ? accuracyGraph(w.asString(), false) : nullptr;
    return g ? evalAccuracyGraph(*g, dist) : 0.0f;
}

// Threat of a sentient for the actor (0x54dea0). INT_MIN: ignore it.
int World::threatOf(Entity& actor, Entity& target) {
    SentientInfo& info = actor.sentientInfo[target.obj.get()];
    if (actor.obj->get("pacifist").truthy()) {
        const int64_t wait = int64_t(fieldFloat(actor.obj, "pacifistwait", 0.0f) * 1000.0f);
        if (info.lastAttackedMs == 0 || wait <= timeMs_ - info.lastAttackedMs) return std::numeric_limits<int>::min();
    }
    const Vec3 a = actor.obj->get("origin").asVector(), b = target.obj->get("origin").asVector();
    // 0x54df08..0x54df55: the distance is from the actor to the position it last knew of the target (record +0x18), not to the
    // target's live origin; it feeds the accuracy term and the proximity term alike.
    const float dist = std::sqrt(dot(sub(a, info.lastKnownPos), sub(a, info.lastKnownPos)));
    const Value cur = actor.obj->get("enemy");
    const bool current = cur.isObject() && cur.asObject() == target.obj;
    const bool vis = info.visible;
    bool aware = vis, recent = false;
    if (!vis) {
        if (current) {
            const Vec3 d = sub(info.lastKnownPos, b);
            int64_t t = timeMs_ - info.lastKnownMs;
            if (dot(d, d) < 4096.0f) {
                // Both near path nodes that see each other (0x515040 within 192 units, 0x517e40 node visibility).
                const int na = nearestNodeWithin(a, 192.0f), nb = nearestNodeWithin(b, 192.0f);
                if (na >= 0 && nb >= 0) {
                    bool nodeVis = na == nb;
                    if (!nodeVis) {
                        const size_t n = paths_.size(), lo = size_t(std::min(na, nb)), hi = size_t(std::max(na, nb));
                        const size_t bit = n * lo + hi;
                        const auto& bits = paths_.visibilityBits();
                        nodeVis = bit / 8 < bits.size() && (bits[bit / 8] >> (bit % 8) & 1);
                    }
                    if (nodeVis) aware = true;
                }
            }
            if (!aware) recent = t < 10000;
        } else {
            aware = timeMs_ - info.lastKnownMs < 5000;
        }
    }
    int score = target.obj->get("threatbias").isNumber() ? target.obj->get("threatbias").asInt() : 0;
    score += vis ? 1000 : aware ? 500 : recent ? 250 : 0;
    // 0x54e023 / 0x54e0e5: the accuracy term only counts for a target that is seen, aware or recent (0x54e083, 0x54e0c1 force 0).
    if (vis || aware || recent) score += threatAccuracyTerm(threatAccuracy(actor, dist) - threatAccuracy(target, dist));
    score += dist >= 2000.0f ? 0 : int(std::lround((2000.0f - dist) * (2000.0f - dist) * 0.00125f)); // 0x54de40
    int count = target.attackers;
    if (current) --count;
    int attackersTerm = count * -100;
    if (attackersTerm + 400 < 0) attackersTerm = -400;
    score += attackersTerm;
    if (current) score += aware ? 1000 : recent ? 500 : 100;
    return score;
}

// Enemy change (0x515150): attacker counts follow, and the actor is notified "enemy".
void World::setEnemy(Entity& actor, Entity* enemy, bool notify) {
    Entity* old = entityOf(actor.obj->get("enemy"));
    // Sentient +0x20: 1000 ms after an enemy is set the sentient tells its own team about it (event 4, 0x535740). The
    // event goes out from a notifying call of the enemy setter, when it is due, or early, when the enemy changes.
    auto tellTeam = [&] {
        aiEventPoint(actor, 4, actor.obj->get("origin").asVector(), 0, aiOwnMask(actor));
        actor.enemyEventMs = 0;
    };
    if (notify && old && actor.enemyEventMs != 0 && timeMs_ >= actor.enemyEventMs) tellTeam();
    if (old == enemy) return;
    if (notify && old && actor.enemyEventMs != 0) tellTeam();
    if (old) --old->attackers;
    if (enemy) ++enemy->attackers;
    actor.enemyEventMs = enemy ? timeMs_ + 1000 : 0;
    actor.obj->set("enemy", enemy ? Value(enemy->obj) : Value());
    if (notify) vm_.notify(actor.obj, "enemy");
    // 0x5151ff..0x515217: an actor forgets its last enemy sight position (+0x2048 = 0; +0x1738 and +0x1764 are not
    // fields here) and takes the new enemy's eye at once when it is seen this frame.
    if (actor.isActor) {
        actor.obj->set("lastenemysightpos", Value());
        updateLastEnemySightPos(actor);
    }
}

// 0x4fe830 (after the sight check and enemy choice of every perception frame, 0x4fe8bf / 0x54d45b, and on an enemy
// change): when the current enemy's record is visible (+0) and was seen this frame (last seen +8 == level time), the
// actor field `lastenemysightpos` (+0x203c, defined flag +0x2048; getter 0x536940 returns undefined while the flag is
// 0) becomes the enemy's eye (0x514f70: an actor's tag_eye 0x500910, the player's 0x4e8b70). It is not cleared when
// the enemy goes out of sight, so the animscripts' suppression (utility.gsc hasSuppressableEnemy /
// foundGoodSuppressSpot) fires at the place the enemy was last seen.
void World::updateLastEnemySightPos(Entity& actor) {
    Entity* enemy = entityOf(actor.obj->get("enemy"));
    if (!enemy) return;
    auto it = actor.sentientInfo.find(enemy->obj.get());
    if (it == actor.sentientInfo.end() || !it->second.visible || it->second.lastSeenMs != timeMs_) return;
    actor.obj->set("lastenemysightpos", Value(enemy->isActor ? sightEye(*enemy, nullptr) : eyePosition(*enemy)));
}

// Best enemy by threat (0x54e230).
void World::selectEnemy(Entity& actor) {
    const std::string other = enemyTeam(actor.obj->get("team").toString());
    if (other.empty()) return;
    const bool onTurret = actorOwnsTurret(actor); // the inline copy of 0x54afd0 at 0x54e2a0
    const Value fav = actor.obj->get("favoriteenemy");
    int bestScore = std::numeric_limits<int>::min() + 1;
    Entity* best = nullptr;
    bool bestAware = onTurret;
    for (const auto& ep : entities_) {
        Entity& t = *ep;
        if (!isSentient(t) || t.obj->get("team").toString() != other || t.obj->get("ignoreme").truthy() || t.obj->get("$notarget").truthy()) continue; // 0x54e326: notarget (flags & 4) / sentient ignoreme
        auto it = actor.sentientInfo.find(t.obj.get());
        if (it == actor.sentientInfo.end() || it->second.lastKnownMs <= 0) continue;
        const SentientInfo& info = it->second;
        const bool aware = (onTurret || (info.lastSeenMs != 0 && timeMs_ - info.lastSeenMs < 5000)) && info.ignoreUntilMs <= timeMs_;
        if (!aware && bestAware) continue;
        const int threat = threatOf(actor, t);
        if (threat == std::numeric_limits<int>::min()) continue;
        const bool favorite = fav.isObject() && fav.asObject() == t.obj;
        if (bestScore < threat || (!bestAware && aware) || favorite) {
            best = &t;
            bestAware = aware;
            bestScore = favorite ? 0x7ffffffe : threat;
        }
    }
    setEnemy(actor, best, true);
}

// Per-frame perception of one actor (0x4fe890 → 0x54d0a0, 0x54e230).
void World::updatePerception(Entity& e) {
    if (!isAlive(e)) return;
    // A dead or removed enemy is dropped with an "enemy" notify (sentient release 0x4fe170).
    if (Entity* cur = entityOf(e.obj->get("enemy")); cur && !isSentient(*cur)) setEnemy(e, nullptr, true);
    const std::string other = enemyTeam(e.obj->get("team").toString());
    if (other.empty()) return;
    // Candidates by priority (1 / distance) · max(now − last check − 100 ms, 0), highest first; the first one due
    // for a check that passes the distance/field-of-view test gets the one sight trace of this frame.
    const Vec3 o = e.obj->get("origin").asVector();
    std::vector<std::pair<float, Entity*>> cands;
    for (const auto& ep : entities_) {
        Entity& t = *ep;
        if (&t == &e || !isSentient(t) || t.obj->get("team").toString() != other) continue;
        const Vec3 d = sub(t.obj->get("origin").asVector(), o);
        const float distSq = dot(d, d);
        if (distSq == 0.0f) continue;
        const SentientInfo& info = e.sentientInfo[t.obj.get()];
        const int64_t since = std::max<int64_t>(timeMs_ - info.lastCheckMs - 100, 0);
        cands.push_back({float(since) / std::sqrt(distSq), &t});
    }
    std::stable_sort(cands.begin(), cands.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
    for (const auto& [prio, t] : cands) {
        const SentientInfo& info = e.sentientInfo[t->obj.get()];
        if (info.lastCheckMs != 0 && info.lastCheckMs >= timeMs_) continue;
        if (sightCheck(e, *t)) break; // one sight trace per frame (trace counter actor +0xd4)
    }
    selectEnemy(e);
    updateLastEnemySightPos(e); // 0x4fe8bf
}

} // namespace iw2::game
