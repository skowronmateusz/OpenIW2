// Aim step of a turret shot (0x51ada0, docs/spec/turrets.md "Turret shot"): which direction the bullet leaves the barrel in, and
// where the spread disc puts its end. Pure functions; World::shootTurret feeds them the turret state and the game's rand() draws.
#pragma once

#include "script/value.h"

#include <cmath>
#include <cstdint>
#include <utility>

namespace iw2::game::turretshot {

using V3 = script::Vec3;

inline V3 sub(const V3& a, const V3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
inline V3 madd(const V3& a, const V3& b, float s) { return {a[0] + b[0] * s, a[1] + b[1] * s, a[2] + b[2] * s}; }
inline float dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline V3 cross(const V3& a, const V3& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
inline V3 unit(V3 v) { // 0x4210d0: in place, a zero vector stays zero
    const float l = std::sqrt(dot(v, v));
    if (l > 0) v = {v[0] / l, v[1] / l, v[2] / l};
    return v;
}
// A rand() draw (state >> 17, 15 bits) as the exe scales it: / 32768 (0x591efc).
inline float unitDraw(int r) { return float(r) / 32768.0f; }

// Which point the shot aims at (0x51ae05..0x51aec4). Only with the aim flag (0x51b250: 0 for a client user, else turret flag 0x40)
// and only when the barrel, as it points now, meets the engaged entity (0x51acf0); otherwise along the barrel. Then the near miss
// (0x550740) while the yaw convergence time is still running (+0x54 + +0x24 - level time > 0) or the smoke visibility from the muzzle
// to the aim point (0x48b090) is below 0.2 (0x592020); otherwise the aimed point with the small offset (0x5501e0).
enum class AimStep { Barrel, Offset, NearMiss };
inline AimStep aimStep(bool aimFlag, bool barrelOnTarget, int64_t convergenceLeftMs, float visibility) {
    if (!aimFlag || !barrelOnTarget) return AimStep::Barrel;
    if (convergenceLeftMs > 0 || visibility < 0.2f) return AimStep::NearMiss;
    return AimStep::Offset;
}

// 0x5501e0: v = unit(aim - muzzle), c = unit(v x up) with up the muzzle frame's third axis; the point aim + (2 u1 - 1) * 8 * c +
// (2 u2 - 1) * 8 * up (8: 0x592010); returns the unit direction from the muzzle to it.
inline V3 offsetDir(const V3& aim, const V3& muzzle, const V3& up, float u1, float u2) {
    const V3 v = unit(sub(aim, muzzle));
    const V3 c = unit(cross(v, up));
    V3 p = madd(aim, c, (2.0f * u1 - 1.0f) * 8.0f);
    p = madd(p, up, (2.0f * u2 - 1.0f) * 8.0f);
    return unit(sub(p, muzzle));
}

// 0x550740: the point 16 units short of the aim point along the line of fire (-(15 + 1), 0x5a5be8 + 0x591e20), sqrt(1350) units
// to one side (0x592188 through 0x565e40, cached in 0x5a9924; the side is -1 when u1 <= 0.5, 0x592180) and (2 u2 - 1) * 3 units
// along up (0x592028); returns the unit direction from the muzzle to it.
inline V3 nearMissDir(const V3& aim, const V3& muzzle, const V3& up, float u1, float u2) {
    const V3 v = unit(sub(aim, muzzle));
    const V3 c = unit(cross(v, up));
    const float side = u1 <= 0.5f ? -1.0f : 1.0f;
    V3 p = madd(aim, c, side * std::sqrt(1350.0f));
    p = madd(p, v, -16.0f);
    p = madd(p, up, (2.0f * u2 - 1.0f) * 3.0f);
    return unit(sub(p, muzzle));
}

// The chosen direction replaces the barrel's only when the dot of the two is above 0.95 (0x59238c).
inline bool keepsCone(const V3& dir, const V3& barrel) { return dot(dir, barrel) > 0.95f; }

// 0x51acf0: the segment from the muzzle along the barrel, as long as the distance to the entity's origin, tested against the entity's
// box (0x44c5b0 with a zero box and every contents bit: an entity without contents never passes). Slab test of a segment and a box.
inline bool segmentHitsBox(const V3& start, const V3& end, const V3& absmin, const V3& absmax) {
    float t0 = 0.0f, t1 = 1.0f;
    for (int i = 0; i < 3; ++i) {
        const float d = end[size_t(i)] - start[size_t(i)];
        if (std::fabs(d) < 1e-9f) {
            if (start[size_t(i)] < absmin[size_t(i)] || start[size_t(i)] > absmax[size_t(i)]) return false;
            continue;
        }
        float a = (absmin[size_t(i)] - start[size_t(i)]) / d, b = (absmax[size_t(i)] - start[size_t(i)]) / d;
        if (a > b) std::swap(a, b);
        if (a > t0) t0 = a;
        if (b < t1) t1 = b;
        if (t0 > t1) return false;
    }
    return true;
}

// Bullet end (0x5312b0 -> 0x531210 with range 8192, 0x46000000): muzzle + 8192 * dir + the disc of 0x531170 scaled by
// tan(spread) * 8192 on the muzzle frame's right and up axes (the frame keeps its own right and up after the forward axis is replaced).
// Disc: angle r1 * 360 / 32768 degrees, radius r2 / 32768, drawn in that order.
inline V3 bulletEnd(const V3& muzzle, const V3& dir, const V3& right, const V3& up, float spreadDeg, int r1, int r2) {
    const float k = 0.01745329238474369f;
    const float ang = float(r1) * 0.010986328125f * k, rad = float(r2) * 3.0517578125e-05f;
    const float t = std::tan(spreadDeg * k) * 8192.0f;
    V3 e = madd(muzzle, dir, 8192.0f);
    e = madd(e, right, std::cos(ang) * rad * t);
    return madd(e, up, std::sin(ang) * rad * t);
}

} // namespace iw2::game::turretshot
