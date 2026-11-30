// Alpha test and sampler state decoded from a material (assets/materialstate.h, docs/spec/material.md).
#include "assets/materialstate.h"
#include <cstdio>

using namespace iw2::assets;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAILED line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main() {
    // Alpha function from state word 0: disable bit, then function bits.
    CHECK(decodeAlphaFunc(0x0802) == AlphaFunc::None);
    CHECK(decodeAlphaFunc(0x3802) == AlphaFunc::None);
    CHECK(decodeAlphaFunc(0x2812b012) == AlphaFunc::GreaterEqual128); // egypt_rug3
    CHECK(decodeAlphaFunc(0x28125012) == AlphaFunc::GreaterThan0);    // toujane_decal_rug1
    CHECK(decodeAlphaFunc(0x2000) == AlphaFunc::Less128);
    CHECK(decodeAlphaFunc(0x0000) == AlphaFunc::GreaterEqual128); // the fall-through case

    CHECK(!alphaRejected(AlphaFunc::GreaterEqual128, 128));
    CHECK(alphaRejected(AlphaFunc::GreaterEqual128, 127));
    CHECK(alphaRejected(AlphaFunc::GreaterThan0, 0));
    CHECK(!alphaRejected(AlphaFunc::GreaterThan0, 1));
    CHECK(alphaRejected(AlphaFunc::Less128, 128));
    CHECK(!alphaRejected(AlphaFunc::Less128, 127));
    CHECK(!alphaRejected(AlphaFunc::None, 0));

    // Defaults: a state with no filter bits takes r_textureMode; bilinear is mip point, no anisotropy.
    CHECK(parseTextureMode("bilinear") == TextureMode::Bilinear);
    CHECK(parseTextureMode("4") == TextureMode::Anisotropic);
    CHECK(parseTextureMode("bogus") == TextureMode::Bilinear);
    // The forced filter (deliberate deviation): anisotropic at the maximum, whatever a profile says.
    CHECK(kForcedTextureMode == TextureMode::Anisotropic && clampAnisotropy(kForcedAnisotropy) == 16);
    CHECK(decodeSamplerState(0, kForcedTextureMode).anisotropic);
    SamplerDesc d = decodeSamplerState(0x00, TextureMode::Bilinear);
    CHECK(d.linear && !d.anisotropic && d.mip == MipFilter::Nearest && !d.clampU && !d.clampV);
    d = decodeSamplerState(0x00, TextureMode::Trilinear);
    CHECK(d.linear && !d.anisotropic && d.mip == MipFilter::Linear);
    d = decodeSamplerState(0x00, TextureMode::Anisotropic);
    CHECK(d.linear && d.anisotropic && d.mip == MipFilter::Linear);
    d = decodeSamplerState(0x00, TextureMode::Nearest);
    CHECK(!d.linear && !d.anisotropic && d.mip == MipFilter::None);

    // The clamp bits do not count as filter bits: egypt_rug1 (0x30) still follows r_textureMode.
    d = decodeSamplerState(0x30, TextureMode::Bilinear);
    CHECK(d.clampU && d.clampV && !d.clampW && d.linear && d.mip == MipFilter::Nearest);

    // A material's own filter bits win over r_textureMode.
    d = decodeSamplerState(0x02, TextureMode::Anisotropic); // font atlas: level 0 only
    CHECK(d.linear && !d.anisotropic && d.mip == MipFilter::None);
    d = decodeSamplerState(0x37, TextureMode::Bilinear); // anisotropic, point mip, clamped
    CHECK(d.linear && d.anisotropic && d.mip == MipFilter::Nearest && d.clampU && d.clampV);
    d = decodeSamplerState(0x31, TextureMode::Bilinear); // floatZ code sampler
    CHECK(!d.linear && !d.anisotropic && d.mip == MipFilter::None && d.clampU && d.clampV);

    CHECK(clampAnisotropy(1) == kMinAnisotropy);
    CHECK(clampAnisotropy(99) == kMaxAnisotropy);
    CHECK(clampAnisotropy(kDefaultAnisotropy) == 8);

    CHECK(parseAaSamples("") == 4); // not set: the openiw2 default
    CHECK(parseAaSamples("1") == 1);
    CHECK(parseAaSamples("2") == 2);
    CHECK(parseAaSamples("4") == 4);
    CHECK(parseAaSamples("3") == 2);
    CHECK(parseAaSamples("16") == 8);
    CHECK(alphaShaderParam(AlphaFunc::GreaterEqual128, false, false) == 1.0f);
    CHECK(alphaShaderParam(AlphaFunc::GreaterEqual128, false, true) == 9.0f);
    CHECK(alphaShaderParam(AlphaFunc::Less128, false, true) == 11.0f);
    CHECK(alphaShaderParam(AlphaFunc::None, true, false) == -1.0f);
    CHECK(alphaShaderParam(AlphaFunc::None, true, true) == 7.0f);

    // The scene pass resumed after the post-sun copy keeps its colour samples and depth; an uninterrupted one resolves / drops them.
    CHECK(scenePassStores(4, true).color == StoreOp::ResolveAndStore && scenePassStores(4, true).depth == StoreOp::Store);
    CHECK(scenePassStores(2, false).color == StoreOp::Resolve && scenePassStores(2, false).depth == StoreOp::DontCare);
    CHECK(scenePassStores(1, true).color == StoreOp::Store && scenePassStores(1, true).depth == StoreOp::Store);
    CHECK(scenePassStores(1, false).color == StoreOp::Store && scenePassStores(1, false).depth == StoreOp::DontCare);

    // The decoytown bench blanket (egypt_rug3, GE128): the colour map's alpha averages 181; the vertex alpha fades from 255 at the top
    // of the hanging face to 41 at its lower edge, so the product passes at the top and fails below the point where it reaches ~180.
    CHECK(shaderOutputAlpha(255, 255) == 255);
    CHECK(shaderOutputAlpha(181, 255) == 181);
    CHECK(!alphaRejected(AlphaFunc::GreaterEqual128, shaderOutputAlpha(181, 255)));
    CHECK(!alphaRejected(AlphaFunc::GreaterEqual128, shaderOutputAlpha(181, 181)));
    CHECK(alphaRejected(AlphaFunc::GreaterEqual128, shaderOutputAlpha(181, 140)));
    CHECK(alphaRejected(AlphaFunc::GreaterEqual128, shaderOutputAlpha(181, 41)));
    CHECK(alphaRejected(AlphaFunc::GreaterEqual128, shaderOutputAlpha(124, 255))); // the darkest level-0 texel fails even under opaque vertices

    CHECK(decodeMaterialBlend(0x28124812) == MaterialBlend::None);
    CHECK(decodeMaterialBlend(0x28129165) == MaterialBlend::Alpha);
    CHECK(decodeMaterialBlend(0x28125122) == MaterialBlend::Additive);
    CHECK(decodeMaterialBlend(0x28128931) == MaterialBlend::Multiply);
    CHECK(surfaceDrawsBefore({8, 5, 0, 0}, {11, 1, 0, 0}));
    CHECK(surfaceDrawsBefore({10, 1, 0, 0}, {10, 2, 0, 0}));
    CHECK(surfaceDrawsBefore({10, 1, 2, 0}, {10, 1, 31, 0}));
    CHECK(surfaceDrawsBefore({10, 1, 31, 3}, {10, 1, 31, kStaticModelEntity}));
    CHECK(surfaceDrawsBefore({10, 1, 31, kStaticModelEntity}, {10, 1, 31, kWorldEntity}));
    CHECK(!surfaceDrawsBefore({10, 1, 2, 3}, {10, 1, 2, 3}));
    CHECK(materialOrder(1, 500) > materialOrder(0, 60000));
    CHECK(receivesDynamicLight(true, false));
    CHECK(!receivesDynamicLight(false, false));
    CHECK(!receivesDynamicLight(true, true));
    CHECK(layerTieBias(true) == 0.0f);
    CHECK(layerTieBias(false) < 0.0f && layerTieBias(false) > -1.0f / 65536.0f);

    // Technique slot selection (docs/spec/material.md "Model lighting techniques", 0x1002f730).
    CHECK(litTechniqueSlot(kTechLightmap, 3, kWorldEntity, 0) == kTechLightmap);           // lightmapped world keeps the lightmap slot
    CHECK(litTechniqueSlot(kTechLightmap, 31, kWorldEntity + 5, 0) == kTechLightProbe);    // world surface without a lightmap
    CHECK(litTechniqueSlot(kTechLightmap, 31, 0x7fe, 0) == kTechLightProbe);
    CHECK(litTechniqueSlot(kTechLightmap, 31, kStaticModelEntity, 0) == kTechLightProbeSModelCached);
    CHECK(litTechniqueSlot(kTechLightmap, 31, 12, 2) == kTechLightProbeSModel);            // static model as a type-2 scene record
    CHECK(litTechniqueSlot(kTechLightmap, 31, 12, 0) == kTechLightProbe);                  // xmodel entity
    CHECK(litTechniqueSlot(kTechLightmap, 31, 12, 3) == kTechLightProbe);
    CHECK(litTechniqueSlot(kTechBuildFloatz, 31, 12, 0, 0x100) == kTechBuildFloatz);      // other walks keep their type
    // r_depthPrepassModels 0: build floatz / depth prepass skip static models and model records without flag 0x100
    CHECK(litTechniqueSlot(kTechBuildFloatz, 31, kStaticModelEntity, 0) == -1);
    CHECK(litTechniqueSlot(kTechBuildFloatz, 31, 12, 2) == -1 && litTechniqueSlot(kTechDepthPrepass, 31, 12, 0) == -1);
    CHECK(litTechniqueSlot(kTechBuildFloatz, 31, 12, 4) == kTechBuildFloatz);             // sprites and other record types
    CHECK(litTechniqueSlot(kTechBuildFloatz, 5, kWorldEntity, 0) == kTechBuildFloatz);     // world surfaces stay
    CHECK(litTechniqueSlot(kTechBuildFloatz, 31, kStaticModelEntity, 0, 0, true) == kTechBuildFloatz);
    CHECK(litTechniqueSlot(kTechLightmap, 31, kStaticModelEntity, 0) == kTechLightProbeSModelCached); // the lit walk is unaffected
    CHECK(litTechniqueSlot(1, 31, 12, 0) == 1);
    CHECK(foggedTechniqueSlot(kTechLightProbe, true, 2) == 11 && foggedTechniqueSlot(kTechLightProbe, false, 2) == kTechLightProbe);
    CHECK(foggedTechniqueSlot(kTechBuildFloatz, true, 1) == kTechBuildFloatz && foggedTechniqueSlot(26, true, 1) == 27);

    // The depth test of state word 1 (statemap value list of the 1.3 MP renderer): the shipped values 4 (blended effect, no depth
    // write), 5 (opaque), 2 (no test), 8 and 0xc.
    CHECK(decodeDepthTest(4) == DepthFunc::LessEqual && !decodeDepthWrite(4));
    CHECK(decodeDepthTest(5) == DepthFunc::LessEqual && decodeDepthWrite(5));
    CHECK(decodeDepthTest(2) == DepthFunc::Disable && decodeDepthTest(3) == DepthFunc::Disable);
    CHECK(decodeDepthTest(8) == DepthFunc::Equal && decodeDepthTest(0xc) == DepthFunc::Always && decodeDepthTest(0) == DepthFunc::Unknown);

    if (failures) return 1;
    std::printf("materialstate tests passed\n");
    return 0;
}
