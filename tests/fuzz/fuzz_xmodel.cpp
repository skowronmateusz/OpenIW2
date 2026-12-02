// Fuzz target: the xmodel loaders (docs/spec/xmodel.md): xmodelparts (skeleton), xmodelsurfs (meshes against that
// skeleton) and the xmodel file (LODs, collision surfaces, bone boxes), and the poses built from them. The first byte
// picks how the rest is split between parts and surfs.
#include "assets/xmodel.h"
#include "fuzz.h"

#include <stdexcept>

using namespace iw2::assets;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 3 || size > 0x100000) return 0;
    const size_t split = std::min(size - 2, (size_t(data[1]) | (size_t(data[2]) << 8)));
    const std::span<const uint8_t> body(data + 3, size - 3);
    try {
        if (data[0] & 1) {
            parseXModel(body);
        } else {
            const XModelParts parts = parseXModelParts(body.first(std::min(split, body.size())));
            bindPose(parts);
            controlledPose(parts, {{0, Quat{0, 0, 0.7071f, 0.7071f}}});
            parseXModelSurfs(body.subspan(std::min(split, body.size())), parts);
        }
    } catch (const std::exception&) {
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    std::vector<std::string> seeds;
    // xmodel: version 20, flags, bounds, 4 LODs (distance, name), collision LOD, one collision surface with one triangle,
    // the LOD material lists, one bone box.
    std::string x;
    put8(x, 1); put16(x, 0);
    put16(x, 20);
    put8(x, 0);
    for (int i = 0; i < 6; ++i) put32(x, 0);
    for (int i = 0; i < 4; ++i) { put32(x, 0); x += i == 0 ? std::string("lod0") : std::string(); x.push_back(0); }
    put32(x, 0);
    put32(x, 1);
    put32(x, 1);
    for (int i = 0; i < 12 + 6; ++i) put32(x, 0x3f800000);
    put32(x, 0); put32(x, 1); put32(x, 0);
    put16(x, 1); x += "mtl_fuzz"; x.push_back(0);
    for (int i = 0; i < 6; ++i) put32(x, 0x3f800000);
    seeds.push_back(x);
    // xmodelparts: version, 1 child and 1 root bone, the child's parent / offset / rotation, names, hit classes; then
    // xmodelsurfs: version, no surfaces.
    std::string parts;
    put16(parts, 20);
    put16(parts, 1); put16(parts, 1);
    put8(parts, 0);
    for (int i = 0; i < 3; ++i) put32(parts, 0x3f800000);
    put16(parts, 0); put16(parts, 0); put16(parts, 0);
    parts += std::string("root\0child\0", 11);
    put8(parts, 0); put8(parts, 1);
    std::string surfs;
    put16(surfs, 20);
    put16(surfs, 0);
    std::string p;
    put8(p, 0);
    put16(p, static_cast<int>(parts.size()));
    seeds.push_back(p + parts + surfs);
    return seeds;
}
