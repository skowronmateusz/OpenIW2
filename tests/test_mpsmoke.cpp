// The smoke cloud the bots see through or not (docs/spec/mp-bots.md "Smoke clouds"): shape, size and life by age, and the
// depth of a segment through it (starting inside, ending inside, passing through, missing). No game files needed.
#include <cmath>
#include <iostream>

#include "game/mpbots.h"

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)
using iw2::game::smokeCloudDepth;
using iw2::game::smokeCloudOpacity;
using iw2::game::smokeCloudRadius;
using V = iw2::script::Vec3;
constexpr int64_t kS = 1000;
constexpr float kBlock = iw2::game::kSmokeBlockDepth;
} // namespace

int main() {
    // Life: nothing before 3 s, grows and thickens, thins out, gone at 44 s.
    CHECK(smokeCloudRadius(0) == 0 && smokeCloudOpacity(0) == 0);
    CHECK(smokeCloudRadius(2999) == 0 && smokeCloudOpacity(2999) == 0);
    CHECK(smokeCloudRadius(3 * kS) >= 200 && smokeCloudRadius(3 * kS) <= 220);
    CHECK(smokeCloudOpacity(3 * kS) == 0 && std::fabs(smokeCloudOpacity(5500) - 0.5f) < 1e-4f);
    CHECK(smokeCloudOpacity(8 * kS) == 1 && smokeCloudOpacity(30 * kS) == 1 && smokeCloudOpacity(36 * kS) == 1);
    CHECK(smokeCloudRadius(20 * kS) > smokeCloudRadius(10 * kS) && smokeCloudRadius(36 * kS) <= 400);
    CHECK(smokeCloudOpacity(40 * kS) > 0 && smokeCloudOpacity(40 * kS) < 1);
    CHECK(smokeCloudRadius(44 * kS) == 0 && smokeCloudOpacity(44 * kS) == 0 && smokeCloudOpacity(60 * kS) == 0);

    const V o{1000, 2000, 0};
    const int64_t age = 20 * kS; // full opacity
    const float R = smokeCloudRadius(age);
    const float cz = iw2::game::kSmokeCentreZ;
    const V c{o[0], o[1], o[2] + cz};
    // Through the middle: the chord is the diameter.
    CHECK(std::fabs(smokeCloudDepth({c[0] - 2 * R, c[1], c[2]}, {c[0] + 2 * R, c[1], c[2]}, o, age) - 2 * R) < 0.5f);
    // Starting in the middle and ending outside: the radius.
    CHECK(std::fabs(smokeCloudDepth(c, {c[0] + 2 * R, c[1], c[2]}, o, age) - R) < 0.5f);
    // Both ends inside: the whole segment. Both ends outside, missing: 0.
    CHECK(std::fabs(smokeCloudDepth({c[0] - 50, c[1], c[2]}, {c[0] + 100, c[1], c[2]}, o, age) - 150.0f) < 0.5f);
    CHECK(smokeCloudDepth({c[0] - 2 * R, c[1] + R * 1.2f, c[2]}, {c[0] + 2 * R, c[1] + R * 1.2f, c[2]}, o, age) == 0.0f);
    // A segment that ends before the cloud: 0; that stops half way in: the part inside.
    CHECK(smokeCloudDepth({c[0] - 3 * R, c[1], c[2]}, {c[0] - 1.5f * R, c[1], c[2]}, o, age) == 0.0f);
    CHECK(std::fabs(smokeCloudDepth({c[0] - 3 * R, c[1], c[2]}, c, o, age) - R) < 0.5f);
    // The edge: a chord a little inside the surface is short and does not hide (continuous, no jump), the same chord through
    // the middle does. A grazing line at 0.999 R off the middle has a depth of about 2 R sqrt(1 - 0.998) = 0.09 R, below the limit.
    const float graze = smokeCloudDepth({c[0] - 2 * R, c[1] + 0.999f * R, c[2]}, {c[0] + 2 * R, c[1] + 0.999f * R, c[2]}, o, age);
    CHECK(graze > 0 && graze < kBlock);
    // A target just outside the surface, seen from the middle: no depth at all beyond the radius.
    CHECK(smokeCloudDepth({c[0] + R + 1, c[1], c[2]}, {c[0] + R + 300, c[1], c[2]}, o, age) == 0.0f);
    // The cloud is flatter than it is wide: straight up from the middle it reaches 0.7 R.
    CHECK(std::fabs(smokeCloudDepth(c, {c[0], c[1], c[2] + 2 * R}, o, age) - 0.7f * R) < 0.5f);
    // The depth is weighted by the opacity: half at 5.5 s, none before 3 s, none after 44 s.
    const float full = 2 * smokeCloudRadius(5500);
    CHECK(std::fabs(smokeCloudDepth({c[0] - 1000, c[1], c[2]}, {c[0] + 1000, c[1], c[2]}, o, 5500) - 0.5f * full) < 0.5f);
    CHECK(smokeCloudDepth({c[0] - 1000, c[1], c[2]}, {c[0] + 1000, c[1], c[2]}, o, 2500) == 0.0f);
    CHECK(smokeCloudDepth({c[0] - 1000, c[1], c[2]}, {c[0] + 1000, c[1], c[2]}, o, 44 * kS) == 0.0f);
    // A line through the middle stops hiding when the cloud has thinned (depth falls under the limit before 44 s, after 40 s).
    int64_t clearAt = 0;
    for (int64_t t = 36 * kS; t < 44 * kS; t += 50)
        if (smokeCloudDepth({c[0] - 1000, c[1], c[2]}, {c[0] + 1000, c[1], c[2]}, o, t) < kBlock) {
            clearAt = t;
            break;
        }
    CHECK(clearAt > 40 * kS && clearAt < 44 * kS);
    // A degenerate segment: no depth, no NaN.
    CHECK(smokeCloudDepth(c, c, o, age) == 0.0f);
    std::cout << (failures ? "mpsmoke: FAILED\n" : "mpsmoke: ok\n");
    return failures ? 1 : 0;
}
