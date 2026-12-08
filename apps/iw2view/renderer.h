// iw2view's renderer: the per-frame draw items, the Renderer (SDL GPU pipelines, the passes, the enhanced mode setup) and the capture
// helpers. Definitions: renderer.cpp (setup, targets, captures), renderer_draw.cpp (the frame), renderer_runtime.cpp (dynamic
// resolution, GPU errors, the ray tracing scene) and renderer_enhanced.cpp (the enhanced mode's passes).
#pragma once
#include "scene.h"

namespace iw2view {
using namespace iw2;



// ---------------------------------------------------------------------------------------------
// Renderer

// r_dlightLimit (default 4): of the submitted lights the DLL keeps the ones with the smallest distSq / radius^2 to the view
// origin (quick-select with comparator 0x100150a0 in 0x10015180, called from 0x10015210); order inside the kept set is not defined.
std::vector<std::array<float, 7>> selectDlights(const std::vector<game::FxLight>& in, const Vec3& eye, size_t limit = 4,
                                               const std::vector<std::array<float, 4>>& planes = {});

// r_gamma (float 0.5..3, default 1, archived; gfx 0x1000ab8a). r_ignorehwgamma (bool, default 0) switches the hardware ramp off (gfx 0x10033f65);
// TODO(spec): [off by default, needs a texture reload path] its software path (gamma baked into texture bytes at load, 0x100120a0) is not implemented, the ramp is simply skipped.
inline float gammaFrom(const std::map<std::string, std::string>& cvars) {
    const auto ig = cvars.find("r_ignorehwgamma");
    if (ig != cvars.end() && std::atoi(ig->second.c_str()) != 0) return game::kGammaDefault;
    const auto it = cvars.find("r_gamma");
    return it == cvars.end() ? game::kGammaDefault : game::clampGamma(float(std::atof(it->second.c_str())));
}

// r_zFeather (bool, default 1; the graphics menu's "soft smoke edges" sets it on close from ui_zfeather): the menu cvar store.
inline bool zFeatherFrom(const std::map<std::string, std::string>& cvars) {
    for (const char* k : {"r_zFeather", "r_zfeather"})
        if (const auto it = cvars.find(k); it != cvars.end()) return std::atoi(it->second.c_str()) != 0;
    return true;
}

// r_lodScale (float 1..4, default 1) and r_lodBias (float -1000..0, default 0), registered at dll 0x1000acf9 / 0x1000ad1a: the menu cvar
// store, else the defaults (docs/spec/render-hints.md "Model LOD").
inline void lodDvarsFrom(const std::map<std::string, std::string>& cvars, float& scale, float& bias) {
    scale = 1.0f, bias = 0.0f;
    for (const char* k : {"r_lodScale", "r_lodscale"})
        if (const auto it = cvars.find(k); it != cvars.end()) scale = std::clamp(float(std::atof(it->second.c_str())), 1.0f, 4.0f);
    for (const char* k : {"r_lodBias", "r_lodbias"})
        if (const auto it = cvars.find(k); it != cvars.end()) bias = std::clamp(float(std::atof(it->second.c_str())), -1000.0f, 0.0f);
}

// r_dlightLimit dvar (int 0..32, registered at DLL 0x1000b318 with default 4): the menu cvar store, else the registered default.
inline size_t dlightLimitFrom(const std::map<std::string, std::string>& cvars) {
    for (const char* k : {"r_dlightLimit", "r_dlightlimit"}) {
        const auto it = cvars.find(k);
        if (it != cvars.end()) return size_t(std::clamp(std::atoi(it->second.c_str()), 0, 32));
    }
    return size_t(std::clamp(std::atoi(ui::registeredDefault("r_dlightLimit").c_str()), 0, 32));
}

struct FragmentUniforms {
    float sunDirection[4];
    float sunColor[4];
    float lmWeights[4];
    float params[4];
    float ambient[4];
    float scroll[4]{}; // x: V offset subtracted from the texture coordinate (tread scroll)
    float fogParams[4]{}; // x: 1 = on, y: scale, z: shift, w: exponent (!= 0: exponential fog)
    float fogColor[4]{};
    float probe[6][4]{}; // light-grid coefficients R0,R1,G0,G1,B0,B1 (lightprobe.hlsl lightGridColors); used when sunDirection.w == 1
};

// An entity model to draw this frame.
struct DrawItem {
    const GpuModel* model = nullptr;
    // Brush model (Scene::brushBatches): batches into the world buffers, drawn by the world passes with `transform`;
    // `model` is null then.
    const std::vector<Batch>* worldBatches = nullptr;
    Mat4 transform{};
    // Depth-hack items (the view model) only: the same transform with the eye subtracted from its translation (game/viewspace.h).
    // They are drawn in camera-relative space (applyViewModelSpace) so the clip position is not rounded at map-coordinate size.
    Mat4 relTransform{};
    float ambient[3] = {0.5f, 0.5f, 0.5f};
    float sunVisibility = 1.0f;
    bool hasProbe = false;
    float probe[6][4] = {}; // light-grid coefficients for per-pixel ProbeLighting(N)
    float scrollV = 0.0f; // vehicle tread scroll
    // Viewport depth range maximum (the minimum is 0): the renderer draws groups with the 0x8 class in 0 .. 0.2 and the 0x10
    // class in 0 .. 0.5 of the depth buffer (D3D SetViewport MinZ/MaxZ via 0x1003ec50, called at 0x1002fafc..0x1002fc85;
    // class = group flags & 0x18, table at 0x1002fcd8), so the view weapon never goes through walls.
    float depthMax = 1.0f;
    // Near plane of the depth-hack projection: the dvar r_znear_depthhack (default 0.1, registered at 0x1000ad62 / 0x10192e24)
    // replaces r_znear (default 4) for these groups (game/viewprojection.h).
    float zNear = 4.0f;
    // Effect sprites / clouds (the fx sprite model). The DLL sorts type-2 (sprite) draw records after every other record of the
    // emissive list (docs/spec/effects.md "Draw order of effect sprites"), so the blended / additive / multiplied parts of these
    // items are drawn after the same passes of the world and the other models.
    bool effects = false, fxOrdered = false; // fxOrdered: the sprite model, whose batches are drawn one by one in order (fxsort.h)
    // setshadowhint "receiver" on the entity (refEntity render flag 0x100): the build floatz walk takes the model (docs/spec/material.md).
    bool shadowReceiver = false;
    // Stage 5: outside the view but near enough for the ray tracing (reflections, shadows); never drawn (Renderer::rtExtraItems).
    bool rtOnly = false;
};

// Packs the light-grid coefficients as the lightprobe.hlsl lightGridColors{R,G,B}{0,1} constants (corner order 0..3, 4..7).
inline void storeProbe(DrawItem& it, const assets::LightGridCoeffs& c) {
    it.hasProbe = !std::getenv("IW2_NO_PROBE");
    for (int ch = 0; ch < 3; ++ch)
        for (int h = 0; h < 2; ++h)
            for (int k = 0; k < 4; ++k) it.probe[ch * 2 + h][k] = c[size_t(ch)][size_t(h * 4 + k)];
}

const Mat4 kIdentity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

inline Mat4 entityTransform(const Vec3& origin, const Vec3& angles, float scale = 1.0f) {
    const float d2r = float(M_PI) / 180;
    const float sp = std::sin(angles.x * d2r), cp = std::cos(angles.x * d2r);
    const float sy = std::sin(angles.y * d2r), cy = std::cos(angles.y * d2r);
    const float sr = std::sin(angles.z * d2r), cr = std::cos(angles.z * d2r);
    const Vec3 f{cp * cy, cp * sy, -sp};
    const Vec3 l{sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp};
    const Vec3 u{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp};
    return {f.x * scale, f.y * scale, f.z * scale, 0, l.x * scale, l.y * scale, l.z * scale, 0,
            u.x * scale, u.y * scale, u.z * scale, 0, origin.x, origin.y, origin.z, 1};
}

// Depth-hack items are drawn in camera-relative space: model = relTransform, view matrix with the eye at the origin, eye uniform 0.
// Every pass of the item (light, fog, decal, l_point) must use it, since they rely on bit-identical depth (world_clip).
template <class V>
inline void applyViewModelSpace(V& mu, const Camera& cam, const DrawItem& it, float aspect) {
    Camera rel = cam;
    rel.pos = {0.0f, 0.0f, 0.0f};
    mu.vp = rel.viewProj(aspect, it.zNear, true);
    mu.model = it.relTransform;
    mu.eye[0] = mu.eye[1] = mu.eye[2] = 0.0f;
}

// A screen-space textured quad in pixels of the render target (HUD).
struct Quad2D {
    float x0, y0, x1, y1;
    float s0 = 0, t0 = 0, s1 = 1, t1 = 1;
    uint8_t rgba[4] = {255, 255, 255, 255};
    int texture = 0; // index into Scene::textures
    int rot = 0;     // quarter turns of the image, clockwise on screen (0x4b0310 with 90 · rot degrees)
    float rotDeg = 0;  // free rotation about the quad centre, degrees clockwise on screen (0x4b0310); 0 = none
    bool free = false; // corners qx/qy (screen pixels) in vertex order instead of the x0..y1 box
    float qx[4] = {}, qy[4] = {};
};

// Debug IW2_ENH_PREV_CAM=dx,dy,dz,dyaw (--shot): the previous-frame camera of the motion vectors is this camera moved by (dx, dy, dz)
// and turned by dyaw degrees, so a single shot shows camera motion (the motion-vector view, motion blur, TAA reprojection).
inline Mat4 debugPrevCamViewProj(const Camera& cam, const char* spec, float aspect) {
    Camera pc = cam;
    float d[4] = {0, 0, 0, 0};
    std::sscanf(spec, "%f,%f,%f,%f", &d[0], &d[1], &d[2], &d[3]);
    pc.pos = pc.pos + Vec3{d[0], d[1], d[2]};
    pc.yaw += d[3];
    return pc.viewProj(aspect);
}

// Motion vectors (NDC motion in rg) and the view-model mask (b = 1 on view-model pixels, docs/render-enhanced.md "Motion blur").
constexpr SDL_GPUTextureFormat kVelocityFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

struct Renderer {
    // Per-frame submission counters (IW2_BENCH, docs/debug-flags.md): indexed draws and their triangles.
    struct Stats { uint64_t draws = 0, triangles = 0, phaseTriangles[4] = {0, 0, 0, 0}; int phase = 0; } stats; // phase: 0 other, 1 floatz, 2 lit + emissive walks, 3 dynamic lights
    void drawIndexed(SDL_GPURenderPass* p, uint32_t indexCount, uint32_t instances, uint32_t firstIndex, int32_t vertexOffset, uint32_t firstInstance) {
        ++stats.draws;
        stats.triangles += uint64_t(indexCount / 3) * instances;
        stats.phaseTriangles[stats.phase] += uint64_t(indexCount / 3) * instances;
        SDL_DrawGPUIndexedPrimitives(p, indexCount, instances, firstIndex, vertexOffset, firstInstance);
    }
    SDL_GPUDevice* dev = nullptr;
    SDL_GPUBuffer* overlayVerts = nullptr;
    SDL_GPUBuffer* overlayIndices = nullptr;
    static constexpr uint32_t kMaxQuads = 8192;
    SDL_GPUGraphicsPipeline* pipelines[5] = {}; // Opaque, AlphaTest, Blend, Additive, Multiply
    SDL_GPUGraphicsPipeline* statePipelines[5][3][3] = {}; // [pass][polygon offset 0..2][cull none / back / front]
    SDL_GPUGraphicsPipeline* specPipelines[3][3][3] = {}; // lmap_s: [Opaque, AlphaTest, Blend][polygon offset][cull]
    SDL_GPUGraphicsPipeline* probePipelines[5][3][3] = {}; // lprobe* (entity models of phong_* sets): [pass][polygon offset][cull]
    SDL_GPUGraphicsPipeline* smodelPipelines[5][3][3] = {}; // lprobe_sm* (static models of phong_* sets)
    SDL_GPUGraphicsPipeline* skyPipeline = nullptr;
    SDL_GPUGraphicsPipeline* objectivePipelines[3] = {}; // objective.sm: [polygon offset level]; cull back
    float gameTimeSeconds = 0.0f; // provisional gameTime.z of the objective technique (see the objective pass in draw)
    int64_t renderTimeMs = 0;     // client render time of the frame: gameTime code constant (assets::gameTimeConst) of the flag wave
    SDL_GPUGraphicsPipeline* dlightPipelines[3][3] = {}; // l_point: [polygon offset][cull]
    struct DLight { float pos[3]; float radius; float rgb[3]; };
    std::vector<DLight> dlights; // lights of this frame (already limited to r_dlightLimit)
    SDL_GPUGraphicsPipeline* waterPipelines[2][3] = {}; // [blend][cull none / back / front]
    SDL_GPUSampler* repeatSampler = nullptr;
    SDL_GPUSampler* clampSampler = nullptr;
    SDL_GPUSampler* pointClampSampler = nullptr; // $floatz reads: code sampler 0x15 has state 0x31 (point min/mag, no mip, clamp U/V; lookup 0x10039030)
    // Post-sun scene copy (resolvedPostSun, render command 0x100310a0) and $floatz (R32F clip z, build pass 0x10024ee0).
    SDL_GPUTexture* postSunTex = nullptr;
    SDL_GPUTexture* floatzTex = nullptr;
    SDL_GPUGraphicsPipeline* floatzPipes[3][3] = {}; // "build floatz" technique (build_floatz(_atest).tech), [polygon offset][cull none / back / front]
    SDL_GPUTexture* outdoorTex = nullptr;          // "$outdoor" (L8 512 x 512) for zfeather_outdoor
    const game::OutdoorMap* outdoorFor = nullptr;
    SDL_GPUGraphicsPipeline* distortionPipe = nullptr;
    SDL_GPUGraphicsPipeline* featherPipes[2] = {}; // Blend (zfeather.tech), Additive (zfeather_add.tech)
    SDL_GPUSampler* waterMapSampler = nullptr;
    SDL_GPUDevice* samplerDev = nullptr;
    SDL_GPUSampler* matSamplers[128] = {};
    assets::TextureMode textureMode = assets::TextureMode::Bilinear; // r_textureMode
    int anisotropy = assets::kDefaultAnisotropy;                     // r_anisotropy
    // r_textureMode / r_anisotropy decide the sampler of every texture without filter bits of its own: rebuilt when they change.
    void setTextureFilter(assets::TextureMode mode, int aniso);
    // Per-material sampler state (MaterialTexture::samplerState), docs/spec/material.md "Texture sampler state".
    SDL_GPUSampler* matSampler(uint8_t state);
    SDL_GPUTexture* depth = nullptr;
    uint32_t depthW = 0, depthH = 0;
    // Blur post effect: full-size scene copy, w/2 step and the w/4 x h/4 "$blurred_screen".
    SDL_GPUTextureFormat colorFormat = SDL_GPU_TEXTUREFORMAT_INVALID; // the frame: composite, HUD, the target
    SDL_GPUTextureFormat sceneFormat = SDL_GPU_TEXTUREFORMAT_INVALID; // the scene pass and its post images (colorFormat unless enhanced)
    SDL_GPUTexture* sceneTex = nullptr;
    int sceneSamples = 1; // fixed at init, like the latched r_aaSamples
    SDL_GPUTexture* msaaColor = nullptr; // scene pass targets when sceneSamples > 1; resolved into sceneTex
    SDL_GPUTexture* msaaDepth = nullptr;
    SDL_GPUGraphicsPipeline* overlayPipe = nullptr; // the 2D / composite pass is single-sampled; the Blend state with one sample
    // Shell shock screen blend (cmd 0xa capture + cmd 0x1d blend, gfx 0x10031120/0x10031160): ping-pong of composed frames.
    SDL_GPUTexture* ghostTex[2] = {nullptr, nullptr};
    int ghostCur = 0;
    bool ghostValid = false;   // a previous composed frame has been captured
    bool ghostActive = false;  // set by the caller each frame: shell shock blend running
    float ghostBlendMs = 0.0f, ghostElapsedMs = 0.0f; // blend window and time since the capture
    SDL_GPUTexture* quarterTex = nullptr;
    SDL_GPUBuffer* blurVerts = nullptr;
    // Glow / bloom post chain (materials/shaders/glow_*.hlsl, filter_symmetric_N): quarter-resolution $glow_0 / $glow_1.
    SDL_GPUTexture* pingpongTex[2] = {nullptr, nullptr}; // $pingpong_0 / _1
    SDL_GPUTexture* glowTex = nullptr; // $glow_0; $glow_1 is created by the DLL but never written
    SDL_GPUGraphicsPipeline* copyPipe = nullptr;
    SDL_GPUGraphicsPipeline* gammaPipe = nullptr; // final r_gamma pass (fs_gamma)
    SDL_GPUTexture* gammaTex = nullptr;           // the whole frame (scene, menus, HUD) when r_gamma != 1
    uint32_t gammaW = 0, gammaH = 0;
    float gamma = 1.0f;                           // r_gamma, set by the caller each frame (game/gammaramp.h)
    bool zFeather = true;                         // r_zFeather (gfx 0x101ce694, default 1), set by the caller each frame
    SDL_GPUGraphicsPipeline* glowSetupPipe = nullptr;
    SDL_GPUGraphicsPipeline* glowBlurPipe = nullptr;
    SDL_GPUGraphicsPipeline* glowApplyPipe = nullptr;
    SDL_GPUGraphicsPipeline* glowBloomPipe = nullptr;
    SDL_GPUGraphicsPipeline* feedbackBlendPipe = nullptr;
    uint32_t blurW = 0, blurH = 0;
    float lmScale = 1.0f;
    // Weights for a flat normal map from the $lightmapweights rule (docs/spec/material.md): all weight on
    // stored byte 0, which a B8G8R8A8 texture returns in .b.
    float lmWeights[4] = {0.0f, 0.0f, 1.0f, 0.0f};
    bool fullbright = false;
    game::FogConsts fog; // set by the caller each frame (client fog state)
    void applyFog(FragmentUniforms& fu) const {
        fu.fogParams[0] = fog.active ? 1.0f : 0.0f, fu.fogParams[1] = fog.scale, fu.fogParams[2] = fog.shift, fu.fogParams[3] = fog.exponential ? fog.exponent : 0.0f;
        std::memcpy(fu.fogColor, fog.color, sizeof fog.color);
    }
    // Pass-aware fog: a destination blend of One (Pass::Additive) takes the black fixed-function fog colour (game::fogColorIsBlack, gfx 0x10035050).
    void applyFog(FragmentUniforms& fu, Pass p) const {
        applyFog(fu);
        if (p == Pass::Additive) fu.fogColor[0] = fu.fogColor[1] = fu.fogColor[2] = 0.0f;
    }

    // params.x of the world / model fragment shaders: the mtlAlphaTest function, -1 for a USE_ALPHA 0 technique. The multiply
    // techniques write a constant alpha of 1, which the material's GT0 / GE128 always passes.
    float alphaParam(const Batch& b, Pass p) const {
        if (p == Pass::Multiply) return 0.0f;
        return assets::alphaShaderParam(b.alphaFunc, b.alphaOne, sceneSamples > 1 && p == Pass::AlphaTest);
    }

    // The scene passes render with r_aaSamples samples (docs/spec/material.md "Multisampling"); alpha-tested passes turn alpha into coverage.
    void multisampleScene(SDL_GPUGraphicsPipelineCreateInfo& pi, bool coverage) const {
        pi.multisample_state.sample_count = sampleCountEnum();
        pi.multisample_state.enable_alpha_to_coverage = coverage && sceneSamples > 1;
    }
    SDL_GPUSampleCount sampleCountEnum() const {
        return sceneSamples == 8 ? SDL_GPU_SAMPLECOUNT_8 : sceneSamples == 4 ? SDL_GPU_SAMPLECOUNT_4 : sceneSamples == 2 ? SDL_GPU_SAMPLECOUNT_2 : SDL_GPU_SAMPLECOUNT_1;
    }
    static SDL_GPUStoreOp sdlStoreOp(assets::StoreOp op) {
        switch (op) {
            case assets::StoreOp::Store: return SDL_GPU_STOREOP_STORE;
            case assets::StoreOp::Resolve: return SDL_GPU_STOREOP_RESOLVE;
            case assets::StoreOp::ResolveAndStore: return SDL_GPU_STOREOP_RESOLVE_AND_STORE;
            case assets::StoreOp::DontCare: break;
        }
        return SDL_GPU_STOREOP_DONT_CARE;
    }

    // ---- enhanced mode (docs/render-enhanced.md, src/game/renderenhanced.h): an openiw2 addition, off by default ----
    game::EnhancedSettings enh;   // set before init; latched for the renderer's life (like r_aaSamples)
    std::string enhancedLibrary;  // kEnhancedPrefix + kShaderSource + kEnhancedPost
    // Stage 5: the same with ray queries (IW2_ENH_RT), only for the pipelines of the draws that reflect (reflective-class world
    // surfaces, water): compiled into every scene shader the ray query code cost 11 ms per frame even unused.
    std::string enhancedLibraryRT;
    SDL_GPUShader* fmainRT = nullptr;
    SDL_GPUGraphicsPipeline* statePipelinesRT[5][3][3] = {};
    SDL_GPUGraphicsPipeline* waterPipelinesRT[2][3] = {};
    bool edrOut = false;          // the window swapchain is extended linear (RGBA16F); the frame is presented by fs_enh_present
    float edrWhite = 1.0f;        // tone curve white (display encoding) for the current EDR headroom; 1 for SDR
    bool captureMode = false;     // captureRgba: an 8-bit SDR image even when the window is EDR
    struct EnhFragUC {
        float shadowVP[2][16]; float shadowParams[4]; float shadowSphere[2][4]; float eye[4]; float shadowBias[4];
        float worldVP[3][16]; float worldSphere[3][4]; float worldParams[4]; float worldBias[4];
        float aoParams[4];
        float viewProj[16]; float prevViewProj[16]; float ssrParams[4]; float specParams[4];
        float mlPos[8][4]; float mlColor[8][4]; float mlDir[8][4]; float mlParams[4];
        float bsPos[2][4]; float bsColor[2][4]; float bsParams[4];
        float probeGrid[2][4]; // reflection probes: xyz grid origin, w 1 / cell size; xyz cells per axis, w 1 = probes present
        float mipBias[4];      // x: log2 of the render scale (stage 5)
        float rtParams[4];     // stage 5 ray queries: x 1 = ray-traced reflections, y roughness cutoff (GGX alpha), z range
        float giParams[4];     // ray-traced global illumination: x strength (set once the frame's image exists)
        float waterParams[4];  // water: x source of its moving-object sun shadow (game::WaterSunShadow), y frame, z darkening
    };
    std::vector<const game::MapLight*> bakedShadowLights; // this frame's baked lights with moving-caster shadows (atlas rows 4, 5)
    // Materials (stage 3): the sky cube with a mip chain for rough reflections, and this frame's history / depth for reflections.
    SDL_GPUTexture* envCube = nullptr;
    const SDL_GPUTexture* envFor = nullptr;
    int envLevels = 1;
    SDL_GPUTexture* envDummy = nullptr;    // black 1 x 1, six layers (one cube)
    // Reflection probes (docs/render-enhanced.md "Reflection probes"): envCube is a 2D array of cube faces (six layers per cube, the
    // shader picks the face), cube 0 the sky, cube k the probe k - 1;
    // the probe index grid is a byte per cell in a storage buffer (fragment storage slot 2).
    uint64_t probesFor = 0;               // the scene serial the probes were made for
    int probeCount = 0;
    game::ProbeGridInfo probeGrid;
    SDL_GPUBuffer* probeIdxBuf = nullptr;
    SDL_GPUBuffer* probeIdxDummy = nullptr; // four zero bytes: the sky everywhere
    bool capturingProbes = false;
    uint64_t drawnSerial = 0;
    void captureProbes(SDL_GPUCommandBuffer* cmd, const Scene& scene);
    void dumpProbes(const char* path);
    SDL_GPUTexture* shadowDummyArray = nullptr;
    SDL_GPUTexture* worldShadowArray = nullptr; // the world cascades, one layer each
    SDL_GPUTexture* frameHist = nullptr;   // the previous frame's resolved scene while reflections are on, else null
    SDL_GPUTexture* frameDepth = nullptr;  // $floatz once built this frame, else null
    void ensureEnvCube(SDL_GPUCommandBuffer* cmd, const Scene& scene);
    // The menu's enhanced settings while running (docs/render-enhanced.md "Menu"): everything but r_enhanced itself and EDR (both
    // need the next start) applies at once; the shadow maps are made again at their new size.
    void applyEnhancedLive(const game::EnhancedSettings& s);
    // Atmosphere and grading (stage 4): sun shafts at half size, motion blur.
    SDL_GPUGraphicsPipeline *enhVolumePipe = nullptr, *enhVolumeApplyPipe = nullptr, *enhMotionBlurPipe = nullptr, *enhDofPipe = nullptr, *enhDofFocusPipe = nullptr;
    SDL_GPUTexture* dofFocusTex = nullptr; // 1x1 R32F: the focus depth of the aiming depth of field (enhDof)
    float adsFrac = 0.0f; // set by the caller each frame: the player's aim-down-sights fraction (depth of field)
    void enhDof(SDL_GPUCommandBuffer* cmd, uint32_t w, uint32_t h, const Camera& cam);
    SDL_GPUTexture* volTex = nullptr;
    uint32_t volW = 0, volH = 0;
    void enhVolume(SDL_GPUCommandBuffer* cmd, uint32_t w, uint32_t h, const Scene& scene, const Camera& cam);
    void enhMotionBlur(SDL_GPUCommandBuffer* cmd, uint32_t w, uint32_t h);
    // Shadowed dynamic lights (docs/render-enhanced.md "Shadowed effect lights"): 6 faces of 256^2 per light, up to 4 lights.
    static constexpr int kLightShadowSize = 256, kLightShadowMax = 4, kLightShadowRows = 6; // rows 4, 5: baked lights
    SDL_GPUTexture* lightShadowAtlas = nullptr;
    int lightShadowsNow = 0;
    float lightShadowNear = 2.0f;
    void renderLightShadows(SDL_GPUCommandBuffer* cmd, const Scene& scene, const std::vector<DrawItem>& items);
    // The light pass's shadow resources, and its shadow parameters into ls (DLightU::ls, the light's own uniform block).
    void enhBindLight(SDL_GPURenderPass* pass, size_t li, float ls[8]);
    SDL_GPUGraphicsPipeline *enhAoPipe = nullptr, *enhAoBlurPipe = nullptr, *enhAoViewPipe = nullptr;
    // TAA: motion vectors from the $floatz pass, the history, the previous frame's skinned vertices and item transforms.
    SDL_GPUGraphicsPipeline* enhFloatzVelPipes[3][3] = {};
    SDL_GPUGraphicsPipeline* enhTaaPipe = nullptr;
    SDL_GPUTexture* taaHist[2] = {nullptr, nullptr};
    uint32_t taaW = 0, taaH = 0;
    int taaCur = 0;
    bool taaHistValid = false;
    uint64_t taaScene = 0;
    uint32_t taaFrame = 0;
    Mat4 taaPrevVP{};
    bool taaPrevVPValid = false;
    bool velocityFromFloatz = false; // this frame's velocityTex came from the $floatz pass
    struct PrevItem { Mat4 transform{}; uint32_t arenaOffset = 0, arenaBytes = 0; bool arena = false; };
    std::unordered_map<uint64_t, PrevItem> prevItems, curItems;
    std::vector<uint64_t> itemKeys;
    SDL_GPUBuffer* prevArena = nullptr;
    uint32_t prevArenaCap = 0;
    bool prevArenaValid = false;
    void ensureVelocity(uint32_t w, uint32_t h);
    void enhTaaResolve(SDL_GPUCommandBuffer* cmd, uint32_t rw, uint32_t rh, uint32_t w, uint32_t h, const Scene& scene, const Camera& cam);
    // Render scale (stage 5): the scene passes' targets at the render size, swapped in for the frame's scene part.
    SDL_GPUTexture* sceneLo = nullptr;
    SDL_GPUTexture* postSunLo = nullptr;
    SDL_GPUTexture* floatzLo = nullptr;
    SDL_GPUTexture* sceneHi = nullptr;
    SDL_GPUTexture* postSunHi = nullptr;
    SDL_GPUTexture* floatzHi = nullptr;
    uint32_t loW = 0, loH = 0;
    uint32_t outW = 0, outH = 0; // this frame's output size (the TAA history's)
    uint64_t frameCounter = 0;   // drawFrame calls (probe captures included)
    const std::vector<DrawItem>* frameItems = nullptr; // this frame's items (the AO pass prepares the ray tracing scene with them)
    float renderScaleNow = 1.0f;
    // The frame's projection aspect: the output size's, also for passes at the render size (whose own ratio differs by rounding;
    // a different aspect from the previous frame's matrix would read as motion).
    float frameAspect() const { return outH > 0 ? float(outW) / float(outH) : 1.0f; }
    SDL_GPUTexture* outDepth = nullptr; // the composite's depth at the output size while the scene is scaled
    uint32_t outDepthW = 0, outDepthH = 0;
    bool scaledActive = false; // sceneTex is the render-size one (until the resolve)
    bool scaledAux = false;    // postSunTex / floatzTex are (until the end of the frame; they are read by UV after the resolve too)
    void ensureScaledTargets(uint32_t rw, uint32_t rh);
    void restoreScaledScene() {
        if (scaledActive) sceneTex = sceneHi, scaledActive = false;
    }
    void restoreScaledTargets() {
        restoreScaledScene();
        if (scaledAux) postSunTex = postSunHi, floatzTex = floatzHi, scaledAux = false;
    }
    // Stage 5 (docs/render-enhanced.md): MetalFX temporal scaling in place of our TAA resolve where the GPU and SDL allow it.
    metal::Caps metalCaps;
    metal::TemporalScaler metalFx;
    SDL_GPUGraphicsPipeline* enhMfxMotionPipe = nullptr;
    SDL_GPUGraphicsPipeline* enhMfxReactivePipe = nullptr; // MetalFX's reactive mask: the moving objects' shadow change
    SDL_GPUTexture* mfxReactive = nullptr;
    SDL_GPUTexture* mfxColor = nullptr; // the scene with non-finite values removed (fs_enh_finite_copy), MetalFX's colour input
    SDL_GPUGraphicsPipeline* enhFiniteCopyPipe = nullptr;
    // The non-finite guard (docs/render-enhanced.md "Non-finite values"): the resolved image's non-finite pixels counted on the GPU
    // into kNanTiles x kNanTiles tiles each frame (a few dozen pixels per fragment, so the count runs wide on the GPU), the tiles
    // summed into a kNanGrid x kNanGrid image, read back kNanLag frames later (no wait); a count resets the TAA / MetalFX history.
    static constexpr uint32_t kNanSlots = 4, kNanLag = 3, kNanGrid = 32, kNanTiles = 256;
    SDL_GPUGraphicsPipeline* enhNanCountPipe = nullptr;
    SDL_GPUGraphicsPipeline* enhNanSumPipe = nullptr;
    SDL_GPUGraphicsPipeline* enhNanInjectPipe = nullptr;
    SDL_GPUTexture* nanTex = nullptr;
    SDL_GPUTexture* nanTiles = nullptr;
    SDL_GPUTransferBuffer* nanTb[kNanSlots] = {};
    uint64_t nanSeq = 0;
    uint64_t nanResets = 0;
    float nanLastCount = 0; // the latest count read back
    bool nanInputMode = false; // IW2_ENH_NANCHECK=2: the guard counts the resolve's input and only reports
    void enhNanGuard(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* img, uint32_t w, uint32_t h);
    float enhNanSlot(uint32_t slot);
    uint32_t mfxColorW = 0, mfxColorH = 0;
    float enhNanCountNow(); // the newest slot (after a fenced frame: a shot or a bench frame)
    void enhNanInject(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* img, uint32_t w, uint32_t h, bool history);
    SDL_GPUGraphicsPipeline* enhAlphaMaskPipe = nullptr;
    SDL_GPUTexture* rtAlphaMasks = nullptr; // stage 5: the alpha-tested materials' alpha, one 64 x 64 layer each
    SDL_GPUGraphicsPipeline* enhMfxDepthPipe = nullptr;
    SDL_GPUTexture* mfxMotion = nullptr;
    SDL_GPUTexture* mfxDepth = nullptr;
    uint32_t mfxW = 0, mfxH = 0;
    bool metalFxLogged = false;
    // Stage 5 ray queries: the scene (static world, then the moving objects), and whether this frame uses it.
    metal::SceneRT sceneRT;
    uint64_t sceneRTFor = 0;
    bool rtStaleLogged = false; // "items of a released level kept" was reported (prepareSceneRT)
    std::vector<DrawItem> rtExtraItems; // this frame's items outside the view that only the ray tracing sees (gathered with the rest)
    // r_enhPlayerShadow: the player's shadow-only body (docs/render-enhanced.md "Player shadow"): the sun cascades and the ray
    // tracing (its own instance mask) see it, nothing else draws it
    std::vector<DrawItem> shadowOnlyItems;
    // The game is paused (cl_paused, a menu over a frozen world): the MetalFX scaler is not run, its last output is shown
    // again, and its history is reset once the game runs again (docs/render-enhanced.md "MetalFX while paused").
    // GPU command-buffer errors (docs/render-enhanced.md "GPU errors"): the first one and then a count a second go to the log.
    uint64_t gpuErrorsLogged = 0, gpuErrorLogNs = 0, gpuSlowLogged = 0;
    game::GpuGuard gpuGuard;
    bool gpuHold = false; // this frame: no native Metal work (ray tracing, MetalFX)
    bool metalFxNow() const { return enh.metalFx && metalCaps.metalFx && !gpuHold; }
    // Dynamic resolution (docs/render-enhanced.md "Dynamic resolution"): with MetalFX upscaling, the render scale follows the GPU time
    // of the frame's command buffer (game::dynResUpdate), r_enhRenderScale its upper bound. Only the live loop's frames move it
    // (dynResTick); a --shot or an IW2_BENCH run keeps the upper bound unless IW2_DYNRES_BENCH (docs/debug-flags.md).
    game::DynResState dynRes;
    game::DynResParams dynResParams;
    uint64_t dynResSeq = 0, dynResTicks = 0;
    bool dynResFrame = false;          // this frame: MetalFX's inputs at the largest render size, the content at their top left
    uint32_t dynMaxW = 0, dynMaxH = 0; // that size
    float dynMaxScale = 1.0f;          // the upper bound of this frame
    bool dynResWanted() const { return enh.enabled && enh.dynRes && enh.taa && metalFxNow(); }
    // The render scale of a dynamic frame: the controller's, or IW2_DYNRES_FORCE (debug), within 0.5 .. the upper bound.
    float dynResScale(float upper) const {
        static const char* forced = std::getenv("IW2_DYNRES_FORCE");
        return std::clamp(forced ? float(std::atof(forced)) : dynRes.scale, 0.5f, upper);
    }
    // Once per drawn frame of the live loop (and of IW2_DYNRES_BENCH bench frames): the newest frame GPU time moves the scale.
    // IW2_DYNRES_CYCLE=N (debug): instead, one ladder step every N frames, down to the lower bound and back up (size changes on
    // purpose, for the end-to-end test).
    void dynResTick(float displayHz);
    uint64_t gpuReportCalls = 0;
    void gpuErrorReport();
    bool temporalHold = false;
    bool temporalHeld = false; // the previous frame reused the output: the next encode starts a new history
    bool rtWantsBeyondView() const { return metalCaps.rayTracing && enh.enabled && enh.rtBeyondView && (enh.rtReflections || enh.rtShadows); }
    bool rtReflNow = false;
    game::WaterSunShadow waterSunNow = game::WaterSunShadow::None; // this frame: where the water takes its moving-object sun shadow from
    bool rtShadowNow = false;   // this frame: ray-traced shadows / contact occlusion of the moving objects (the AO image)
    // ray-traced shadows of the effect lights (with the shadows of moving objects and the light shadows switch)
    bool rtDlightsNow() const { return rtShadowNow && enh.rtLightShadows && enh.lightShadows && !dlights.empty(); }
    uint64_t sceneRTFrame = ~0ull; // the frame (taaFrame + aoFrame) the scene was last prepared for
    SDL_GPUTexture* rtShadowTex = nullptr;
    SDL_GPUTexture* rtLightTex = nullptr; // the effect lights' ray-traced visibility, one channel each (AO size)
    bool rtLightsReady = false;           // this frame's rtLightTex holds them
    uint32_t rtShadowW = 0, rtShadowH = 0;
    // Ray-traced global illumination (docs/render-enhanced.md): the half-size image (radiance the moving objects bounce onto the
    // visible surfaces, filtered and accumulated over the frames) that the scene shaders add to the baked light.
    bool rtGINow = false;                       // this frame: on (ultra preset or r_enhRTGI, ray tracing, TAA history to take radiance from)
    SDL_GPUTexture* giTex[2] = {nullptr, nullptr}; // the accumulated image (rgb light, a view depth), ping-pong
    SDL_GPUTexture* giRaw = nullptr;            // this frame's rays' radiance (compute output)
    SDL_GPUGraphicsPipeline* enhGiResolvePipe = nullptr;
    uint32_t giW = 0, giH = 0;
    int giCur = 0;                              // the image written last
    bool giReady = false;                       // this frame's image exists (bound by enhBind)
    uint64_t giLastFrame = ~0ull;               // the frame it was last made in (its history is valid for the next one)
    uint64_t giScene = 0;
    void enhRTGI(SDL_GPUCommandBuffer* cmd, uint32_t hw, uint32_t hh, const game::Mat4c& inv, const float zl[2], const float eye[3], const Mat4& vp);
    // IW2_GPU_TRACE (docs/debug-flags.md): what the ray tracing scene held since the last trace line
    bool rtTrace = std::getenv("IW2_GPU_TRACE") != nullptr;
    float rtTraceMaxDef = 0.0f, rtTraceMaxRigid = 0.0f, rtTraceMaxT = 0.0f;
    uint64_t rtTraceItems = 0;
    uint64_t rtLeftOut = 0, rtLeftOutLogMs = 0; // objects game::rtItemSane kept out of the ray tracing scene
    void prepareSceneRT(SDL_GPUCommandBuffer* cmd, const Scene& scene, const std::vector<DrawItem>& items);
    // The level's scene is about to be released: the item lists the renderer keeps between frames point into its models
    // (rtExtraItems, shadowOnlyItems), so they go first and the ray tracing's static scene is rebuilt for the next one.
    void forgetSceneItems();
    void bindSceneRT(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass) {
        if (metalCaps.rayTracing && enh.enabled) sceneRT.bind(dev, cmd, pass);
    }
    bool enhMetalFxResolve(SDL_GPUCommandBuffer* cmd, uint32_t rw, uint32_t rh, uint32_t w, uint32_t h, const Camera& cam, const void* taaUniforms,
                           size_t taaUniformSize);
    void enhFloatzVelocity(SDL_GPUCommandBuffer* cmd, const SDL_GPUColorTargetInfo& fz, const SDL_GPUDepthStencilTargetInfo& fds, const Scene& scene,
                           const Camera& cam, const Camera& camIn, const std::vector<DrawItem>& items, uint32_t w, uint32_t h);
    void enhTaaEndFrame(SDL_GPUCommandBuffer* cmd, const Scene& scene, const Camera& camIn, uint32_t w, uint32_t h, const std::vector<DrawItem>& items);
    SDL_GPUTexture* aoTex[2] = {nullptr, nullptr}; // half size: x AO, y contact shadow, z view depth
    uint32_t aoW = 0, aoH = 0;
    SDL_GPUTexture* aoWhite = nullptr;              // 1 x 1 (1, 1) while AO is off or not built
    bool aoReady = false;
    // The last frame's AO image (its contact channel: the moving objects' shadow) for the temporal filter (enh_shadow_change).
    SDL_GPUTexture* aoPrevTex = nullptr;
    bool aoPrevValid = false;
    uint32_t aoLastFrame = ~0u; // taaFrame of the last AO pass
    uint32_t aoFrame = 0;
    void enhAO(SDL_GPUCommandBuffer* cmd, uint32_t w, uint32_t h, const Camera& cam, const Scene& scene);
    // Cached world sun cascades (docs/render-enhanced.md "World sun shadows"): one depth texture each, re-rendered when the snapped
    // centre or the scene changes.
    struct WorldCascade {
        SDL_GPUBuffer* indices = nullptr;
        uint32_t indexCap = 0;
        std::vector<Batch> batches; // ranges into `indices`
        std::array<float, 3> centre{};
        uint64_t sceneSerial = 0;
        bool valid = false;
        float vp[16] = {};
        float depthBias = 0.0f;
    } worldCascades[3];
    int worldCascadesNow = 0;
    EnhFragUC enhFragPending{}; // the frame's slot-1 uniforms (aoParams.xy completed once the frame size is known)
    uint64_t worldBoundsOf = 0;
    float worldMins[3] = {0, 0, 0}, worldMaxs[3] = {0, 0, 0};
    void renderWorldCascade(SDL_GPUCommandBuffer* cmd, const Scene& scene, int c, const game::WorldShadowQuality& q, const float sun[3]);
    struct EnhDrawUC { float lattice[4], origin[4], step[4]; };
    SDL_GPUGraphicsPipeline *enhTonemapPipe = nullptr, *enhLumPipe = nullptr, *enhExpoPipe = nullptr, *enhBloomPrePipe = nullptr,
                            *enhBloomDownPipe = nullptr, *enhBloomUpPipe = nullptr, *enhPresentPipe = nullptr, *enhPresentSdrPipe = nullptr,
                            *enhShadowPipe = nullptr, *enhVelocityPipe = nullptr, *enhMotionViewPipe = nullptr, *enhTonemapTexPipe = nullptr;
    SDL_GPUTexture* toneTex = nullptr; // the tone-mapped scene when the blur needs it as its source (colorFormat)
    uint32_t toneW = 0, toneH = 0;
    SDL_GPUTexture* velocityTex = nullptr; // RG16F: NDC motion of the static scene since the previous frame (camera motion)
    uint32_t velocityW = 0, velocityH = 0;
    Mat4 prevViewProj{};
    bool hasPrevViewProj = false;
    SDL_GPUSampler* shadowCmpSampler = nullptr;
    SDL_GPUTexture* shadowTex = nullptr;   // cascades side by side, D32
    SDL_GPUTexture* shadowDummy = nullptr; // 1 x 1, bound while shadows are off
    int shadowCascadesNow = 0;             // cascades rendered this frame (0 = none)
    SDL_GPUTexture* lumTex = nullptr;      // 256 x 256 log luminance with its mip chain
    int lumLevels = 0;
    SDL_GPUTexture* expoTex[2] = {nullptr, nullptr}; // 1 x 1 exposure EV, ping-pong
    int expoCur = 0;
    bool expoValid = false;
    int64_t expoLastMs = 0;
    std::vector<SDL_GPUTexture*> bloomTex;
    std::vector<std::array<uint32_t, 2>> bloomSize;
    uint32_t bloomW = 0, bloomH = 0;
    SDL_GPUBuffer* latticeBuf = nullptr;
    SDL_GPUTransferBuffer* latticeXfer = nullptr;
    uint32_t latticeCap = 0; // bytes
    std::vector<float> latticeData;
    std::vector<EnhDrawUC> itemLattice; // parallel to the frame's items
    float sunDirForAO[3] = {0, 0, 1};
    std::unordered_map<int64_t, std::array<float, 28>> gridCache; // light-grid node -> 6 coefficient vectors + sun (e[27] < 0: no node)
    uint64_t gridCacheOf = 0; // Scene::serial of the cached samples
    struct EnhStats { int casters = 0; uint32_t casterTriangles = 0; int latticeItems = 0; int latticePoints = 0; int cascadeRenders = 0; } enhStats;

    template <class Mk>
    void initEnhanced(Mk& mk, const SDL_GPUShaderCreateInfo& vs, const SDL_GPUVertexBufferDescription& vbd, const SDL_GPUVertexAttribute* attrs);

    void ensureBloomTargets(uint32_t w, uint32_t h);

    // Binds the enhanced resources of fs_main / fs_spec (shadow map at `shadowSlot`, the lattice buffer) and pushes the draw's lattice.
    void enhBind(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, uint32_t shadowSlot, const DrawItem* it, const std::vector<DrawItem>& items,
                 int noScreenSpace = 0, int reflectClass = 0);  // noScreenSpace: enhScreenMode

    // Before the scene pass: the sun shadow map of the moving casters, the light-grid lattices of the model items, the per-frame
    // fragment uniforms (slot 1).
    void enhPrepare(SDL_GPUCommandBuffer* cmd, const Scene& scene, const Camera& cam, const std::vector<DrawItem>& items, uint32_t w, uint32_t h);
    // After the scene pass: exposure and bloom.
    void enhPost(SDL_GPUCommandBuffer* cmd, uint32_t w, uint32_t h, const Camera& cam, bool floatzReady);

    void init(SDL_GPUDevice* device, SDL_GPUTextureFormat colorFormat_, int samples = 1);

    void ensureBlurTargets(uint32_t w, uint32_t h);

    void ensureDepth(uint32_t w, uint32_t h);

    // Per-frame world cull (docs/spec/render-hints.md "World and static model culling" and "Dynamic lights"): Scene::batches reduced
    // to their visible pieces (world soups whose box is inside the side and near planes; static models that pass the distance cull and
    // the box test, at the LOD picked for them), and per dynamic light the pieces of its point-lit batches whose box it touches. All of
    // it is one index buffer, rebuilt and uploaded in the frame's own command buffer. IW2_NO_CULL=1 keeps every soup, every static
    // model at LOD 0 and every light on every piece (the draw before the cull existed).
    std::vector<Batch> culledBatches;                   // parallel to Scene::batches; indexCount 0 = nothing visible
    std::vector<std::vector<Batch>> culledLightBatches; // [dlight][Scene::batches index]
    std::vector<uint32_t> culledIndices;
    std::vector<int8_t> staticLods;
    std::vector<uint8_t> soupVisible;
    SDL_GPUBuffer* culledIndexBuf = nullptr;
    SDL_GPUTransferBuffer* culledTransfer = nullptr;
    uint32_t culledCapacity = 0;                        // indices
    float lodScaleDvar = 1.0f, lodBiasDvar = 0.0f;      // r_lodScale / r_lodBias (dll 0x1000acf9 / 0x1000ad1a: defaults 1 and 0)
    float farDist = 0.0f;                               // the far plane distance (game::farPlaneDistance), 0 = none
    struct CullStats { uint32_t soups = 0, soupsVisible = 0, models = 0, modelsVisible = 0, modelsBeyond = 0; int cell = -1, visits = 0, portals = 0; } cullStats;

    void cullWorld(SDL_GPUCommandBuffer* cmd, const Scene& scene, const Camera& cam, const Mat4& vp);

    // Draws the frame; with r_gamma != 1 the whole frame (menus and HUD included, like the hardware ramp of the original) goes to an
    // offscreen texture first and a final full-screen pass applies the ramp (game/gammaramp.h, docs/spec/ui.md "Brightness").
    void draw(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, uint32_t w, uint32_t h, const Scene& scene, const Camera& cam,
              const std::vector<DrawItem>& items = {}, const std::vector<Quad2D>& overlay = {}, float blur = 0.0f);

    // The 3D output below the window size (docs/render-enhanced.md "3D output scale"): the composite writes this image, and a last
    // pass stretches it to the window and draws the HUD there at the window's own resolution.
    SDL_GPUTexture* out3dTex = nullptr;
    SDL_GPUTexture* hudDepth = nullptr;
    uint32_t out3dW = 0, out3dH = 0, hudDepthW = 0, hudDepthH = 0, out3dLoggedW = 0, out3dLoggedH = 0;
    SDL_GPUTexture* ensureOut3d(uint32_t w, uint32_t h);
    SDL_GPUTexture* ensureHudDepth(uint32_t w, uint32_t h);

    void drawFrame(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* windowTarget, uint32_t tw, uint32_t th, const Scene& scene, const Camera& camIn,
                   const std::vector<DrawItem>& items, const std::vector<Quad2D>& overlay, float blur);

    SDL_GPUBuffer* ensureOverlayIndices();

    void drawOverlay(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const Scene& scene, const std::vector<Quad2D>& overlay, size_t nq);
};


// Texture filtering is forced (deliberate deviation, docs/spec/material.md "Texture sampler state"): anisotropic at the highest
// supported level, whatever r_textureMode / r_anisotropy in the profile, the config or a --cvar says (the dvars stay registered
// and archived as the original defines them; nothing reads them). The graphics page's filter row is hidden (src/ui/menuhide.cpp).
inline void applyTextureFilter(Renderer& r) {
    r.setTextureFilter(assets::kForcedTextureMode, assets::kForcedAnisotropy);
}

// Renders one frame into an offscreen target (the same draw as to the swapchain) and returns its pixels, top row first.
std::vector<uint8_t> captureRgba(SDL_GPUDevice* dev, Renderer& r, const Scene& scene, const Camera& cam, uint32_t w, uint32_t h,
                                 const std::vector<DrawItem>& items, const std::vector<Quad2D>& overlay, float blur);

void screenshot(SDL_GPUDevice* dev, Renderer& r, const Scene& scene, const Camera& cam, uint32_t w, uint32_t h, const std::string& out,
                const std::vector<DrawItem>& items, const std::vector<Quad2D>& overlay = {}, float blur = 0.0f);

inline std::vector<float> parseFloats(const std::string& s) {
    std::vector<float> out;
    std::stringstream in(s);
    std::string item;
    while (std::getline(in, item, ',')) out.push_back(std::stof(item));
    return out;
}


} // namespace iw2view
