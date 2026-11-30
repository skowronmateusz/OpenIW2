// The direction bytes of the entity events (src/game/bytedirs.h, docs/spec/net.md section 13).
#include "game/bytedirs.h"

#include <cmath>
#include <cstdio>

namespace {
int failures = 0;
#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            std::fprintf(stderr, "%s:%d: CHECK failed: " #cond "\n", __FILE__, __LINE__); \
            ++failures;                                              \
        }                                                            \
    } while (0)
} // namespace

int main() {
    using namespace iw2::game;
    CHECK(kNumByteDirs == 162);
    // Every table vector is a unit vector and encodes to itself.
    for (int i = 0; i < kNumByteDirs; ++i) {
        const auto v = byteToDir(i);
        CHECK(std::fabs(v[0] * v[0] + v[1] * v[1] + v[2] * v[2] - 1.0f) < 1e-3f);
        CHECK(dirToByte(v) == i);
    }
    // The first entries as the protocol has them (the surface-type directions of the grenade bounce use 0..22).
    CHECK(byteToDir(0) == (std::array<float, 3>{-0.525731f, 0.0f, 0.850651f}));
    CHECK(byteToDir(5) == (std::array<float, 3>{0.0f, 0.0f, 1.0f}));
    CHECK(byteToDir(-1) == (std::array<float, 3>{0, 0, 0}) && byteToDir(162) == (std::array<float, 3>{0, 0, 0}));
    // The nearest table vector of an axis direction.
    CHECK(byteToDir(dirToByte({0, 0, 1}))[2] > 0.99f);
    CHECK(byteToDir(dirToByte({0, 0, -1}))[2] < -0.99f);
    CHECK(dirToByte({0, 0, 0}) == 0);
    if (failures) return 1;
    std::printf("bytedirs tests passed\n");
    return 0;
}
