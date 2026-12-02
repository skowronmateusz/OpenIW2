// Fuzz target: the material file loader (docs/spec/material.md) and the lightmap block split.
#include "assets/material.h"
#include "fuzz.h"

#include <stdexcept>

using namespace iw2::assets;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x100000) return 0;
    try {
        const Material m = parseMaterial(std::span<const uint8_t>(data, size));
        isFlagTechniqueSet(m.techniqueSet);
    } catch (const std::exception&) {
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    // Header (0x40 bytes) with the name, reference image and technique set strings after it, one texture entry
    // (sampler name, flags, image name) and no constants.
    std::string s(0x40, '\0');
    auto at32 = [&](size_t o, uint32_t v) { for (int i = 0; i < 4; ++i) s[o + size_t(i)] = char((v >> (8 * i)) & 0xff); };
    at32(0x00, 0x60);
    at32(0x04, 0x70);
    s[0x34] = 1;
    at32(0x38, 0x80);
    at32(0x3c, 0x40);
    std::string tex;
    put32(tex, 0x90);
    put32(tex, 0);
    put32(tex, 0xa0);
    s += tex;
    s.resize(0x60, '\0');
    auto str = [&](size_t at, const char* t) { s.resize(at, '\0'); s += t; s.push_back(0); };
    str(0x60, "mtl_fuzz");
    str(0x70, "ref");
    str(0x80, "l_sm_lmap");
    str(0x90, "colorMap");
    str(0xa0, "fuzzimage");
    return {s, std::string(8, '\0')};
}
