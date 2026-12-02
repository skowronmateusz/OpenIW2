// Fuzz target: the .iwi image loader and decoders (docs/spec/iwi.md): header, mip levels, DXT and wavelet streams.
#include "assets/iwi.h"
#include "fuzz.h"

#include <stdexcept>

using namespace iw2::assets;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x400000) return 0;
    try {
        const IwiImage img = parseIwi(std::span<const uint8_t>(data, size));
        for (int level = 0; level < 3; ++level) decodeToRgba(img, level);
    } catch (const std::exception&) {
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    std::vector<std::string> seeds;
    // Header: magic, version 5, format, flags, width, height, depth, then the four file offsets (largest mip first).
    for (int format : {1, 2, 3, 4, 11, 12, 13}) {
        std::string s = "IWi";
        put8(s, 5);
        put8(s, format);
        put8(s, 0);
        put16(s, 4); put16(s, 4); put16(s, 1);
        const uint32_t end = 28 + 4 * 4 * 4;
        for (int i = 0; i < 4; ++i) put32(s, end);
        s += std::string(4 * 4 * 4, '\x7f');
        seeds.push_back(s);
    }
    return seeds;
}
