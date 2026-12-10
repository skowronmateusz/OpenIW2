// The followed view between two records (docs/spec/mp-hud.md "Interpolation of the followed view"): a killcam
// playback sampled at 16 ms render steps over 50 ms records gives a view-weapon animation time that rises with every
// rendered frame (no 20 Hz steps), continuous across record boundaries and animation changes; the bob cycle wraps,
// the aim fraction, velocity, view height and lean are interpolated, the discrete fields are the shown record's.
#include <array>
#include <cmath>
#include <iostream>
#include <vector>

#include "game/mpkillcam.h"
#include "game/pmove.h"
#include "game/viewweapon.h"

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)
using iw2::game::MpViewState;
using iw2::game::lerpMpViewState;
} // namespace

int main() {
    // Records every 50 ms: the fire animation from 0 ms, then at record 6 a reload starts (its time 20 ms at that record).
    std::vector<MpViewState> rec;
    for (int n = 0; n < 14; ++n) {
        MpViewState v;
        v.weapon = v.viewWeapon = "kar98k_mp";
        v.animKey = n < 6 ? "fireAnim" : "reloadAnim";
        v.animMs = n < 6 ? n * 50 : 20 + (n - 6) * 50;
        v.adsFrac = std::min(1.0f, float(n) * 0.1f);
        v.bobCycle = (200 + n * 20) & 0xff;
        rec.push_back(v);
    }
    int prevAnim = -1;
    std::string prevKey;
    int steps = 0, stalls = 0;
    float prevAds = -1;
    for (int t = 50; t <= 13 * 50; t += 16) { // render time; record n shown over (50(n-1), 50n]
        const int n = (t + 49) / 50;
        const float frac = float(t - 50 * (n - 1)) / 50.0f;
        const MpViewState v = lerpMpViewState(rec[size_t(n - 1)], rec[size_t(n)], frac, 50);
        CHECK(v.animKey == rec[size_t(n)].animKey);
        if (v.animKey == prevKey) {
            const int d = v.animMs - prevAnim;
            CHECK(d >= 0);              // monotonic
            if (d == 0 && v.animMs > 0) ++stalls; // a held frame (not the wait before a start) is a 20 Hz step
            if (d > 17) ++steps;        // a jump larger than the render step
        }
        CHECK(v.adsFrac >= prevAds);
        prevAds = v.adsFrac;
        prevAnim = v.animMs;
        prevKey = v.animKey;
    }
    CHECK(stalls == 0);
    CHECK(steps == 0);
    // The reload's start: within its first interval the time is counted back from the record, not below 0.
    CHECK(lerpMpViewState(rec[5], rec[6], 0.2f, 50).animMs == 0);
    CHECK(lerpMpViewState(rec[5], rec[6], 0.8f, 50).animMs == 10);
    CHECK(lerpMpViewState(rec[5], rec[6], 1.0f, 50).animMs == 20);
    // The shown record at frac 1, the previous at frac 0 (same animation).
    CHECK(lerpMpViewState(rec[2], rec[3], 1.0f, 50) == rec[3]);
    CHECK(lerpMpViewState(rec[2], rec[3], 0.0f, 50).animMs == rec[2].animMs);
    // The bob cycle wraps at 256: 240 -> 4 (+20) at half way is 250.
    MpViewState a, b;
    a.bobCycle = 240;
    b.bobCycle = 4;
    a.viewHeight = 60;
    b.viewHeight = 40;
    a.velocity = {0, 0, 0};
    b.velocity = {100, 0, 0};
    a.lean = 0;
    b.lean = 0.5f;
    b.weaponState = 3;
    const MpViewState h = lerpMpViewState(a, b, 0.5f, 50);
    CHECK(h.bobCycle == 250);
    CHECK(std::fabs(h.viewHeight - 50) < 1e-4f);
    CHECK(std::fabs(h.velocity[0] - 50) < 1e-4f);
    CHECK(std::fabs(h.lean - 0.25f) < 1e-4f);
    CHECK(h.weaponState == 3);
    CHECK(lerpMpViewState(a, b, 1.0f, 50).bobCycle == 4);
    // The cycle's step is truncated (0x4de846): 240 + 20 * 0.99 is 259.8 -> 259 -> 3, not 4.
    CHECK(lerpMpViewState(a, b, 0.99f, 50).bobCycle == 3);
    // The aim spread scale (ps+0x5d4) is interpolated too.
    a.aimSpread = 0;
    b.aimSpread = 200;
    CHECK(std::fabs(lerpMpViewState(a, b, 0.25f, 50).aimSpread - 50) < 1e-4f);
    // The followed view's lean offset and eye floor (MP 0x4cf13d..0x4cf187), after the bob.
    {
        using iw2::game::followViewLean;
        const std::array<float, 3> eye{100, 200, 60};
        const auto none = followViewLean(eye, 30.0f, 0.0f, 0.0f);
        CHECK(none == eye);
        const auto lo = iw2::game::leanOffset(30.0f, 0.5f);
        const auto leaned = followViewLean(eye, 30.0f, 0.5f, 0.0f);
        for (int k = 0; k < 3; ++k) CHECK(std::fabs(leaned[size_t(k)] - (eye[size_t(k)] + lo[size_t(k)])) < 1e-4f);
        CHECK(std::fabs(lo[0]) + std::fabs(lo[1]) > 1.0f); // a lean moves the eye sideways
        CHECK(followViewLean({0, 0, 5}, 0.0f, 0.0f, 0.0f)[2] == 8.0f); // not lower than 8 above the origin
    }
    // The step and landing offsets of a followed state's events (MP 0x4cec30, 0x4cf0eb, CG_EntityEvent 0x4e0c16 / 0x4e0e28).
    {
        iw2::game::FollowViewImpulses f;
        std::array<int, 4> ev{}, parm{};
        f.update(3, 1, 10, ev, parm, 1000, 256, 480); // the first ring seen: only its sequence
        CHECK(f.zOffset(1000) == 0.0f);
        ev[10 & 3] = 0x8f;
        parm[10 & 3] = 0x80 + 18; // a step up of 18
        f.update(3, 1, 11, ev, parm, 1000, 256, 480);
        CHECK(std::fabs(f.zOffset(1000) + 18.0f) < 1e-3f); // the view starts 18 below and rises over 100 ms
        CHECK(std::fabs(f.zOffset(1050) + 9.0f) < 1e-3f);
        CHECK(f.zOffset(1100) == 0.0f);
        ev[11 & 3] = 0x5d + 1; // a heavy landing: dipped by its parameter, the full dip at 150 ms
        parm[11 & 3] = 8;
        f.update(3, 1, 12, ev, parm, 2000, 256, 480);
        CHECK(std::fabs(f.zOffset(2150) + 8.0f) < 1e-3f);
        CHECK(std::fabs(f.zOffset(2075) + 4.0f) < 1e-3f);
        ev[12 & 3] = 0x74 + 1; // fall damage 50 %: the fall height between 256 and 480 -> dip 24 (capped)
        parm[12 & 3] = 50;
        f.update(3, 1, 13, ev, parm, 3000, 256, 480);
        CHECK(std::fabs(f.zOffset(3150) + 24.0f) < 1e-3f);
        ev[13 & 3] = 0x8f; // another followed client: its ring is taken as seen, the offsets start afresh
        parm[13 & 3] = 0x80 + 18;
        f.update(4, 1, 14, ev, parm, 3150, 256, 480);
        CHECK(f.zOffset(3150) == 0.0f);
        // The same client in a new life (spawn count, stats[5]): a change of identity too (docs/spec/mp-hud.md "Change of
        // identity"); the old life's heavy landings in the ring are not a dip of the new one.
        ev.fill(0x5d + 1);
        parm.fill(12);
        f.update(4, 1, 15, ev, parm, 4000, 256, 480); // one new landing of the old life plays
        CHECK(std::fabs(f.zOffset(4150) + 12.0f) < 1e-3f);
        f.update(4, 2, 19, ev, parm, 5000, 256, 480); // respawned: the ring's four are not played, the dip ends
        CHECK(f.zOffset(5150) == 0.0f);
    }
    if (failures) std::cerr << failures << " failure(s)\n";
    else std::cout << "mpkillcam_lerp ok\n";
    return failures ? 1 : 0;
}
