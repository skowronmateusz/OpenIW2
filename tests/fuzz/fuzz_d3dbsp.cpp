// Fuzz target: .d3dbsp map loading (docs/spec/d3dbsp.md, docs/spec/collision.md): the lump table and render lumps, the
// entity string, the collision world built from the map, a few traces through it, and the lightmap triangles.
#include "assets/d3dbsp.h"
#include "fuzz.h"
#include "game/collision.h"
#include "game/rebake.h"

#include <stdexcept>

using namespace iw2;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x400000) return 0;
    try {
        const assets::D3dBsp bsp(std::span<const uint8_t>(data, size));
        bsp.entities();
        for (int m = 0; m < 4; ++m) bsp.modelSoups(m);
        game::rebake::collectLightmapTriangles(bsp);
        const game::CollisionWorld world(bsp);
        const game::Vec zero{0, 0, 0}, box{15, 15, 70}, nbox{-15, -15, 0};
        world.trace({-100, -100, 50}, {100, 100, -50}, zero, zero, ~0u);
        world.trace({0, 0, 100}, {0, 0, -100}, nbox, box, ~0u);
        world.sightBlocked({-64, 0, 32}, {64, 0, 32}, zero, zero, ~0u);
        for (int m = 1; m < 3; ++m) {
            world.modelContents(m);
            world.traceModel(m, {8, 8, 8}, {0, 90, 0}, {-50, 0, 0}, {50, 0, 0}, zero, zero, ~0u);
        }
    } catch (const std::exception&) {
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    std::vector<std::string> lumps(39);
    auto f32 = [](std::string& s, float v) { uint32_t u; std::memcpy(&u, &v, 4); put32(s, u); };
    // One material (name, surface flags, contents 1 = solid).
    lumps[0] = std::string("fuzz/material");
    lumps[0].resize(64, '\0');
    put32(lumps[0], 0);
    put32(lumps[0], 1);
    // One plane (z = 0), one brush: a 64-unit box with its 6 axial sides and one extra plane side.
    f32(lumps[4], 0); f32(lumps[4], 0); f32(lumps[4], 1); f32(lumps[4], 0);
    for (float v : {-32.f, 32.f, -32.f, 32.f, -32.f, 32.f}) { f32(lumps[5], v); put32(lumps[5], 0); }
    put32(lumps[5], 0); put32(lumps[5], 0);
    put16(lumps[6], 7); put16(lumps[6], 0);
    // Render triangles: three vertices, three indices, one soup.
    for (int i = 0; i < 3; ++i) {
        std::string v(68, '\0');
        const float pos[3] = {float(i * 10), float(i * 20), 0};
        std::memcpy(v.data(), pos, 12);
        lumps[8] += v;
    }
    for (int i : {0, 1, 2}) put16(lumps[9], i);
    put16(lumps[7], 0); put16(lumps[7], 31); put32(lumps[7], 0); put16(lumps[7], 3); put16(lumps[7], 3); put32(lumps[7], 0);
    // BSP tree: one node on the plane whose children are leaf 0 (empty) and leaf 1 (the brush).
    put32(lumps[25], 0); put32(lumps[25], static_cast<uint32_t>(-1)); put32(lumps[25], static_cast<uint32_t>(-2));
    lumps[25].resize(36, '\0');
    lumps[26] = std::string(36, '\0');
    std::string leaf(36, '\0');
    leaf[20] = 1;  // leafBrushCount 1, firstLeafBrush 0
    lumps[26] += leaf;
    put32(lumps[27], 0);
    // Model 0 covers the soup and the brush.
    std::string model(48, '\0');
    lumps[35] = model;
    lumps[37] = std::string("{\n\"classname\" \"worldspawn\"\n}\n{\n\"classname\" \"script_brushmodel\"\n\"model\" \"*1\"\n}\n");
    lumps[37].push_back('\0');

    std::string out = "IBSP";
    put32(out, 4);
    uint32_t offset = 8 + 39 * 8;
    for (const auto& l : lumps) {
        put32(out, static_cast<uint32_t>(l.size()));
        put32(out, offset);
        offset += static_cast<uint32_t>((l.size() + 3) & ~size_t(3));
    }
    for (const auto& l : lumps) {
        out += l;
        out.resize((out.size() + 3) & ~size_t(3), '\0');
    }
    return {out};
}
