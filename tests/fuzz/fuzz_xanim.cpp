// Fuzz target: the xanim loader (docs/spec/xanim.md) and sampling the parsed animation on a small skeleton.
#include "assets/xanim.h"
#include "assets/xmodel.h"
#include "fuzz.h"

#include <stdexcept>

using namespace iw2::assets;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x100000) return 0;
    try {
        const XAnim a = parseXAnim(std::span<const uint8_t>(data, size));
        XModelParts parts;
        parts.rootCount = 1;
        parts.bones.resize(2);
        parts.bones[0].name = "tag_origin";
        parts.bones[1].name = a.bones.empty() ? std::string("j_bone") : a.bones.front().name;
        parts.bones[1].parent = 0;
        for (float f : {0.0f, 0.5f, float(a.numFrames) * 0.75f, float(a.numFrames)}) animatePose(parts, a, f);
    } catch (const std::exception&) {
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    std::vector<std::string> seeds;
    for (int flags : {0, 1, 2, 3}) {
        std::string s;
        put16(s, 14);
        put16(s, 3);      // frames
        put16(s, 1);      // bones
        put8(s, flags);
        put16(s, 30);     // frame rate
        s += std::string(64, '\0');
        seeds.push_back(s);
    }
    return seeds;
}
