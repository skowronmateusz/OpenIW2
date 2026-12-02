// Aim step of a turret shot (docs/spec/turrets.md "Turret shot", 0x51ada0): when the aim point is used, the near miss while
// converging or in smoke, the small offset otherwise, the 0.95 cone, the barrel line test and the spread disc.
#include "game/turretshot.h"

#include <cmath>
#include <iostream>

using namespace iw2::game::turretshot;

static int failures = 0;
#define CHECK(c)                                                                     \
    do {                                                                             \
        if (!(c)) {                                                                  \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #c "\n"; \
            ++failures;                                                              \
        }                                                                            \
    } while (0)

static bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) < eps; }

int main() {
    // Step choice.
    CHECK(aimStep(false, true, 0, 1.0f) == AimStep::Barrel);   // a client user / no flag 0x40: along the barrel
    CHECK(aimStep(true, false, 0, 1.0f) == AimStep::Barrel);   // the barrel does not meet the engaged entity
    CHECK(aimStep(true, true, 1, 1.0f) == AimStep::NearMiss);  // still converging
    CHECK(aimStep(true, true, 0, 1.0f) == AimStep::Offset);    // converged (0 left is no longer converging)
    CHECK(aimStep(true, true, -500, 1.0f) == AimStep::Offset);
    CHECK(aimStep(true, true, -500, 0.19f) == AimStep::NearMiss); // smoke between muzzle and aim point
    CHECK(aimStep(true, true, -500, 0.2f) == AimStep::Offset);

    const V3 muzzle{0, 0, 0}, up{0, 0, 1};
    // Near miss: 16 short of the aim point, sqrt(1350) to the side (u1 <= 0.5 one side, above the other), (2 u2 - 1) * 3 up.
    {
        const V3 aim{1000, 0, 0};
        // v = +x, c = v x up = (0, -1, 0).
        const V3 a = nearMissDir(aim, muzzle, up, 0.25f, 1.0f), b = nearMissDir(aim, muzzle, up, 0.75f, 0.0f);
        const float s = std::sqrt(1350.0f);
        const V3 pa = unit(V3{984.0f, s, 3.0f}), pb = unit(V3{984.0f, -s, -3.0f});
        CHECK(near(a[0], pa[0]) && near(a[1], pa[1]) && near(a[2], pa[2]));
        CHECK(near(b[0], pb[0]) && near(b[1], pb[1]) && near(b[2], pb[2]));
        CHECK(nearMissDir(aim, muzzle, up, 0.5f, 0.5f)[1] > 0.0f); // exactly 0.5 is the -1 side (c is -y)
        CHECK(keepsCone(a, V3{1, 0, 0}));                         // at 1000 units the miss stays in the cone
    }
    // At close range the near miss leaves the 0.95 cone and the barrel direction stays.
    {
        const V3 aim{40, 0, 0};
        CHECK(!keepsCone(nearMissDir(aim, muzzle, up, 0.9f, 0.5f), V3{1, 0, 0}));
    }
    // Offset: within 8 units across and up of the aim point.
    {
        const V3 aim{500, 0, 0};
        const V3 d = offsetDir(aim, muzzle, up, 1.0f, 0.0f); // +8 along c = -y, -8 up
        const V3 p = unit(V3{500, -8, -8});
        CHECK(near(d[0], p[0]) && near(d[1], p[1]) && near(d[2], p[2]));
        const V3 m = offsetDir(aim, muzzle, up, 0.5f, 0.5f);
        CHECK(near(m[0], 1.0f) && near(m[1], 0.0f) && near(m[2], 0.0f));
    }
    // Barrel line test against a box.
    {
        const V3 mn{90, -15, -40}, mx{120, 15, 32};
        CHECK(segmentHitsBox(muzzle, V3{105, 0, 0}, mn, mx));
        CHECK(!segmentHitsBox(muzzle, V3{105, 30, 0}, mn, mx)); // aimed beside it
        CHECK(!segmentHitsBox(muzzle, V3{80, 0, 0}, mn, mx));   // too short
    }
    // Bullet end: 8192 along the direction plus the disc; radius r2 / 32768 of tan(spread) * 8192, angle r1 * 360 / 32768.
    {
        const V3 dir{1, 0, 0}, right{0, -1, 0};
        const V3 e0 = bulletEnd(muzzle, dir, right, up, 2.0f, 0, 0);
        CHECK(near(e0[0], 8192.0f) && near(e0[1], 0.0f) && near(e0[2], 0.0f));
        const float r = std::tan(2.0f * 0.01745329238474369f) * 8192.0f;
        const V3 e1 = bulletEnd(muzzle, dir, right, up, 2.0f, 0, 16384); // angle 0, half radius: along right
        CHECK(near(e1[1], -0.5f * r, 0.01f) && near(e1[2], 0.0f, 0.01f));
        const V3 e2 = bulletEnd(muzzle, dir, right, up, 2.0f, 8192, 32767); // 90 degrees: along up
        CHECK(near(e2[1], 0.0f, 0.05f) && near(e2[2], r * 32767.0f / 32768.0f, 0.05f));
    }
    std::cout << (failures ? "FAILED\n" : "turret shot test OK\n");
    return failures ? 1 : 0;
}
