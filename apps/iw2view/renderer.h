// iw2view's renderer: the per-frame draw items, the Renderer (SDL GPU pipelines, the passes, the enhanced mode setup) and the capture
// helpers. The passes of the enhanced mode are defined out of line in renderer_enhanced.cpp.
#pragma once
#include "scene.h"

namespace iw2view {
using namespace iw2;


inline const char kShaderSource[] =
#include "shaders.metal.inc"
    ;
// Enhanced mode library (docs/render-enhanced.md): kEnhancedPrefix + kShaderSource (with IW2_ENHANCED) + kEnhancedPost.
inline const char kEnhancedPrefix[] =
#include "shaders_enhanced.metal.inc"
    ;
inline const char kEnhancedPost[] =
#include "shaders_enhanced_post.metal.inc"
    ;

// ---------------------------------------------------------------------------------------------
// Renderer

// r_dlightLimit (default 4): of the submitted lights the DLL keeps the ones with the smallest distSq / radius^2 to the view
// origin (quick-select with comparator 0x100150a0 in 0x10015180, called from 0x10015210); order inside the kept set is not defined.
inline std::vector<std::array<float, 7>> selectDlights(const std::vector<game::FxLight>& in, const Vec3& eye, size_t limit = 4,
                                                           const std::vector<std::array<float, 4>>& planes = {}) {
    static const bool off = std::getenv("IW2_NO_DLIGHT") != nullptr;
    std::vector<std::array<float, 7>> out;
    if (off) return out;
    std::vector<std::pair<float, const game::FxLight*>> v;
    for (const auto& l : in) {
        if (!(l.radius > 0.0f)) continue; // AddLightToScene drops radius <= 0 (0x1019bd04)
        // The per-light flag array 0x10657098 is written by 0x1000a880: 1 when n.origin - d < -radius for any view plane (sphere fully
        // outside the frustum); 0x10015210 only considers lights whose flag is 0. TODO(spec): [DLL plane builder not read] the plane set (the effect gate's four sides here).
        bool outside = false;
        for (const auto& pl : planes)
            if (pl[0] * l.origin[0] + pl[1] * l.origin[1] + pl[2] * l.origin[2] - pl[3] < -l.radius) outside = true;
        if (outside) continue;
        const float dx = eye.x - l.origin[0], dy = eye.y - l.origin[1], dz = eye.z - l.origin[2];
        v.push_back({(dx * dx + dy * dy + dz * dz) / (l.radius * l.radius), &l});
    }
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (size_t i = 0; i < v.size() && i < limit; ++i) {
        const auto& l = *v[i].second;
        out.push_back({l.origin[0], l.origin[1], l.origin[2], l.radius, l.rgb[0], l.rgb[1], l.rgb[2]});
    }
    return out;
}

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
    void setTextureFilter(assets::TextureMode mode, int aniso) {
        aniso = assets::clampAnisotropy(aniso);
        if (mode == textureMode && aniso == anisotropy) return;
        textureMode = mode, anisotropy = aniso;
        for (SDL_GPUSampler*& s : matSamplers)
            if (s) SDL_ReleaseGPUSampler(samplerDev, s), s = nullptr;
    }
    // Per-material sampler state (MaterialTexture::samplerState), docs/spec/material.md "Texture sampler state".
    SDL_GPUSampler* matSampler(uint8_t state) {
        state &= 0x7f;
        if (!matSamplers[state]) {
            const assets::SamplerDesc d = assets::decodeSamplerState(state, textureMode);
            SDL_GPUSamplerCreateInfo si{};
            si.min_filter = si.mag_filter = d.linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
            si.mipmap_mode = d.mip == assets::MipFilter::Linear ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR : SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
            si.address_mode_u = d.clampU ? SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE : SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
            si.address_mode_v = d.clampV ? SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE : SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
            si.address_mode_w = d.clampW ? SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE : SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
            si.enable_anisotropy = d.anisotropic;
            si.max_anisotropy = float(anisotropy);
            si.max_lod = d.mip == assets::MipFilter::None ? 0.0f : 1000.0f;
            matSamplers[state] = SDL_CreateGPUSampler(samplerDev, &si);
        }
        return matSamplers[state];
    }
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
    void applyEnhancedLive(const game::EnhancedSettings& s) {
        if (!enh.enabled) return;
        game::EnhancedSettings n = s;
        n.enabled = enh.enabled, n.edr = enh.edr;
        if (n.sunShadows != enh.sunShadows) {
            if (shadowTex) SDL_ReleaseGPUTexture(dev, shadowTex), shadowTex = nullptr;
            const game::SunShadowQuality q = game::sunShadowQuality(n.sunShadows);
            if (q.resolution > 0) {
                SDL_GPUTextureCreateInfo ti{};
                ti.type = SDL_GPU_TEXTURETYPE_2D;
                ti.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
                ti.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
                ti.width = uint32_t(q.resolution * q.cascades), ti.height = uint32_t(q.resolution), ti.layer_count_or_depth = 1, ti.num_levels = 1;
                shadowTex = SDL_CreateGPUTexture(dev, &ti);
            }
        }
        if (n.worldShadows != enh.worldShadows) {
            if (worldShadowArray) SDL_ReleaseGPUTexture(dev, worldShadowArray), worldShadowArray = nullptr;
            for (WorldCascade& wc : worldCascades) wc.valid = false;
            const game::WorldShadowQuality wq = game::worldShadowQuality(n.worldShadows);
            if (wq.cascades > 0) {
                SDL_GPUTextureCreateInfo ti{};
                ti.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
                ti.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
                ti.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
                ti.width = ti.height = uint32_t(wq.resolution), ti.layer_count_or_depth = uint32_t(wq.cascades), ti.num_levels = 1;
                worldShadowArray = SDL_CreateGPUTexture(dev, &ti);
            }
        }
        if (n.taa != enh.taa) taaHistValid = false, taaPrevVPValid = false;
        if (n.metalFx != enh.metalFx || n.renderScale != enh.renderScale || n.dynRes != enh.dynRes || n.outputScale != enh.outputScale)
            taaHistValid = false; // MetalFX, its render size or the 3D output size changed
        if (n.ggx != enh.ggx) envFor = nullptr; // rebuild the environment cube
        enh = n;
    }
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
    void enhBindLight(SDL_GPURenderPass* pass, size_t li, float ls[8]) {
        if (!enh.enabled) return;
        const bool on = int(li) < lightShadowsNow && lightShadowAtlas;
        const bool rt = rtLightsReady && li < size_t(kLightShadowMax); // stage 5: ray traced in the AO pass
        const SDL_GPUTextureSamplerBinding b[2] = {{on ? lightShadowAtlas : shadowDummy, shadowCmpSampler}, {rt ? rtLightTex : aoWhite, clampSampler}};
        SDL_BindGPUFragmentSamplers(pass, 3, b, 2);
        const float v[8] = {on ? 1.0f : 0.0f, lightShadowNear, on ? dlights[li].radius : 1.0f, float(li),
                            rt ? 1.0f : 0.0f, enhFragPending.aoParams[0], enhFragPending.aoParams[1], float(li)};
        std::memcpy(ls, v, sizeof v);
    }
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
    void ensureVelocity(uint32_t w, uint32_t h) {
        if (velocityTex && velocityW == w && velocityH == h) return;
        if (velocityTex) SDL_ReleaseGPUTexture(dev, velocityTex);
        SDL_GPUTextureCreateInfo ti{};
        ti.type = SDL_GPU_TEXTURETYPE_2D;
        ti.format = kVelocityFormat;
        ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ti.width = w, ti.height = h, ti.layer_count_or_depth = 1, ti.num_levels = 1;
        velocityTex = SDL_CreateGPUTexture(dev, &ti);
        if (!velocityTex) sdlFail("velocity texture");
        velocityW = w, velocityH = h;
    }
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
    void ensureScaledTargets(uint32_t rw, uint32_t rh) {
        if (!sceneLo || loW != rw || loH != rh) {
            for (SDL_GPUTexture** t : {&sceneLo, &postSunLo, &floatzLo})
                if (*t) SDL_ReleaseGPUTexture(dev, *t), *t = nullptr;
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            info.width = rw, info.height = rh, info.layer_count_or_depth = 1, info.num_levels = 1;
            info.format = sceneFormat;
            sceneLo = SDL_CreateGPUTexture(dev, &info);
            postSunLo = SDL_CreateGPUTexture(dev, &info);
            info.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT; // $floatz
            floatzLo = SDL_CreateGPUTexture(dev, &info);
            if (!sceneLo || !postSunLo || !floatzLo) sdlFail("render scale targets");
            loW = rw, loH = rh;
        }
        sceneHi = sceneTex, postSunHi = postSunTex, floatzHi = floatzTex;
        sceneTex = sceneLo, postSunTex = postSunLo, floatzTex = floatzLo;
        scaledActive = scaledAux = true;
    }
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
    void dynResTick(float displayHz) {
        const float upper = game::effectiveRenderScale(enh.renderScale, true);
        dynResParams.maxScale = upper;
        dynResParams.targetMs = game::dynResBudgetMs(enh.dynResFps, displayHz);
        if (!dynResWanted() || temporalHold) { // off, MetalFX off or held, or paused (the frame is not rendered: no sample)
            if (!dynResWanted() && dynRes.scale != upper) game::dynResReset(dynRes, dynResParams);
            return;
        }
        const float before = dynRes.scale;
        bool changed = false;
        double sampleMs = 0.0;
        if (static const char* cyc = std::getenv("IW2_DYNRES_CYCLE"); cyc && std::atoi(cyc) > 0) {
            static bool down = true;
            if (++dynResTicks % uint64_t(std::atoi(cyc)) == 0) {
                if (down && dynRes.scale <= dynResParams.minScale + game::kDynResEps) down = false;
                else if (!down && dynRes.scale >= upper - game::kDynResEps) down = true;
                dynRes.scale = down ? game::dynResBelow(dynRes.scale, dynResParams) : game::dynResAbove(dynRes.scale, dynResParams);
                changed = dynRes.scale != before;
            }
        } else {
            const metal::FrameGpuTime t = metal::frameGpuTime();
            if (t.seq == dynResSeq) return;
            dynResSeq = t.seq, sampleMs = t.ms;
            changed = game::dynResUpdate(dynRes, dynResParams, t.ms);
        }
        if (changed)
            std::printf("dynamic resolution: %.2f -> %.2f (GPU %.1f ms, mean %.1f, budget %.1f ms)\n", double(before), double(dynRes.scale), sampleMs,
                        double(dynRes.avgMs), double(dynResParams.targetMs));
    }
    uint64_t gpuReportCalls = 0;
    void gpuErrorReport() {
        ++gpuReportCalls;
        // IW2_GPU_FAKE_ERROR=a[,b] (docs/debug-flags.md): at the a-th (and b-th) drawn frame a command buffer is counted as hung
        if (static const char* fake = std::getenv("IW2_GPU_FAKE_ERROR"); fake) {
            unsigned a = 0, b = 0;
            std::sscanf(fake, "%u,%u", &a, &b);
            if (gpuReportCalls == a || gpuReportCalls == b) {
                if (std::getenv("IW2_GPU_FAKE_VICTIM")) // an error that is not ours: a victim of another process's GPU restart
                    metal::noteGpuError(2, "IW2_GPU_FAKE_ERROR: Discarded (victim of GPU error/recovery) (00000005:kIOGPUCommandBufferCallbackErrorInnocentVictim)");
                else
                    metal::noteGpuError(2, "IW2_GPU_FAKE_ERROR: Caused GPU Hang Error (00000003:kIOGPUCommandBufferCallbackErrorHang)");
            }
        }
        const metal::GpuErrors e = metal::gpuErrors();
        if (e.slow != gpuSlowLogged) {
            std::cout << "GPU: a frame's work took " << e.lastSlowMs << " ms (" << e.slow << " such so far, longest " << e.maxGpuMs << " ms)\n";
            gpuSlowLogged = e.slow;
        }
        static const uint64_t holdMs = std::getenv("IW2_GPU_GUARD_MS") ? uint64_t(std::max(1, std::atoi(std::getenv("IW2_GPU_GUARD_MS")))) : game::kGpuGuardHoldMs;
        const bool heldBefore = gpuHold;
        switch (game::gpuGuardUpdate(gpuGuard, e.count, e.own, SDL_GetTicks(), holdMs)) {
        case game::GpuGuardEvent::Held:
            std::cout << "GPU guard: ray tracing and MetalFX held for " << double(holdMs) / 1000.0 << " s (a GPU error of our own work: strike "
                      << gpuGuard.strikes << " of " << game::kGpuGuardMaxStrikes << ")\n";
            break;
        case game::GpuGuardEvent::HeldNoStrike:
            std::cout << "GPU guard: ray tracing and MetalFX held for " << double(holdMs) / 1000.0 << " s (a GPU error that is not ours: "
                      << game::gpuErrorBlameName(e.lastBlame) << "; no strike)\n";
            break;
        case game::GpuGuardEvent::HeldForGood:
            std::cout << "GPU guard: ray tracing and MetalFX off until the program is started again (GPU errors again)\n";
            break;
        case game::GpuGuardEvent::Released: std::cout << "GPU guard: ray tracing and MetalFX on again\n"; break;
        case game::GpuGuardEvent::None: break;
        }
        gpuHold = gpuGuard.holding(SDL_GetTicks());
        if (gpuHold != heldBefore) taaHistValid = false; // the resolve changes (MetalFX <-> our TAA): no history across it
        if (e.count == gpuErrorsLogged) return;
        const uint64_t now = SDL_GetTicksNS();
        if (gpuErrorsLogged == 0) std::cout << "GPU error: " << e.last << " (code " << e.lastCode << ", " << game::gpuErrorBlameName(e.lastBlame) << ")\n";
        else if (now - gpuErrorLogNs < 1000000000ull) return;
        if (gpuErrorsLogged != 0 || e.count > 1)
            std::cout << "GPU errors: " << e.count << " command buffers not run to the end (" << e.stuck << " stuck, " << e.ignored
                      << " dropped after them; " << e.own << " our own, " << e.external << " victims of another's error); last cause: " << e.last << "\n";
        gpuErrorsLogged = e.count, gpuErrorLogNs = now;
    }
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
    void prepareSceneRT(SDL_GPUCommandBuffer* cmd, const Scene& scene, const std::vector<DrawItem>& items) {
        if (!metalCaps.rayTracing || !enh.enabled) return;
        if (sceneRTFrame == frameCounter) return; // once a frame (the AO pass and the scene pass both ask)
        sceneRTFrame = frameCounter;
        const bool active = rtReflNow || rtShadowNow || rtGINow;
        if (active && sceneRTFor != scene.serial) {
            sceneRTFor = scene.serial;
            sceneRT.clearStatic();
            std::vector<std::pair<uint32_t, uint32_t>> ranges;
            // the static world and static models; the alpha-tested surfaces (foliage, fences) apart: a ray's nearest triangle of
            // them is tested against its material's alpha (an R8 array of 64 x 64 layers, at most 255 materials)
            std::vector<metal::SceneRT::AlphaRange> alpha;
            std::unordered_map<int, uint32_t> layerOf;
            for (const Batch& b : scene.batches) {
                if (b.indexCount < 3) continue;
                if (b.pass == Pass::Opaque) ranges.push_back({b.firstIndex, b.indexCount});
                else if (b.pass == Pass::AlphaTest && b.texture >= 0 && size_t(b.texture) < scene.textures.size()) {
                    auto [li, fresh] = layerOf.try_emplace(b.texture, uint32_t(layerOf.size()));
                    if (li->second >= 255) continue;
                    alpha.push_back({b.firstIndex, b.indexCount, li->second, uint32_t(b.alphaFunc == assets::AlphaFunc::None ? 1 : int(b.alphaFunc))});
                }
            }
            if (rtAlphaMasks) SDL_ReleaseGPUTexture(dev, rtAlphaMasks), rtAlphaMasks = nullptr;
            const uint32_t layers = uint32_t(std::min<size_t>(layerOf.size(), 255));
            if (layers > 0 && enhAlphaMaskPipe) {
                SDL_GPUTextureCreateInfo ti{};
                ti.type = SDL_GPU_TEXTURETYPE_2D_ARRAY, ti.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
                ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
                ti.width = ti.height = 64, ti.layer_count_or_depth = layers, ti.num_levels = 1;
                rtAlphaMasks = SDL_CreateGPUTexture(dev, &ti);
                for (const auto& [tex, layer] : layerOf) {
                    if (!rtAlphaMasks || layer >= layers) continue;
                    SDL_GPUColorTargetInfo ct{};
                    ct.texture = rtAlphaMasks, ct.layer_or_depth_plane = layer;
                    ct.load_op = SDL_GPU_LOADOP_DONT_CARE, ct.store_op = SDL_GPU_STOREOP_STORE;
                    SDL_GPURenderPass* p = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);
                    SDL_BindGPUGraphicsPipeline(p, enhAlphaMaskPipe);
                    const SDL_GPUTextureSamplerBinding tb{scene.textures[size_t(tex)], clampSampler};
                    SDL_BindGPUFragmentSamplers(p, 0, &tb, 1);
                    SDL_DrawGPUPrimitives(p, 3, 1, 0, 0);
                    SDL_EndGPURenderPass(p);
                }
            }
            sceneRT.buildStatic(dev, cmd, scene.vertices, uint32_t(sizeof(GpuVertex)), scene.indices, ranges, alpha, rtAlphaMasks);
        }
        // the moving objects: models in the world (not the view model or effect sprites), their opaque surfaces
        sceneRT.beginItems();
        // Without a level (the menus' empty scene) the kept lists must be empty: items left from a released level point into its
        // freed models (forgetSceneItems drops them). Reported once and never read.
        const bool staleLists = scene.batches.empty() && (!rtExtraItems.empty() || !shadowOnlyItems.empty());
        if (staleLists && !rtStaleLogged) rtStaleLogged = true, std::cout << "ray tracing: items of a released level kept\n";
        if (active)
            for (const std::vector<DrawItem>* list : {&items, static_cast<const std::vector<DrawItem>*>(&rtExtraItems),
                                                      static_cast<const std::vector<DrawItem>*>(&shadowOnlyItems)})
            for (const DrawItem& it : *list) {
                if (staleLists && list != &items) break;
                if (!it.model || it.effects || it.depthMax < 1.0f || !it.model->vertices || !it.model->indices) continue;
                std::vector<std::pair<uint32_t, uint32_t>> ranges;
                for (const Batch& b : it.model->batches)
                    if (b.pass == Pass::Opaque && b.indexCount >= 3) ranges.push_back({b.firstIndex, b.indexCount});
                if (it.model->hasBounds && !game::rtItemSane(it.model->mins, it.model->maxs, it.transform.data())) {
                    if (const uint64_t now = SDL_GetTicks(); now - rtLeftOutLogMs >= 1000 || rtLeftOut == 0) {
                        rtLeftOutLogMs = now;
                        std::cout << "ray tracing: an object left out (box " << it.model->mins[0] << "," << it.model->mins[1] << "," << it.model->mins[2] << " .. "
                                  << it.model->maxs[0] << "," << it.model->maxs[1] << "," << it.model->maxs[2] << "; " << rtLeftOut + 1 << " so far)\n";
                    }
                    ++rtLeftOut;
                    continue;
                }
                if (rtTrace && it.model->hasBounds) {
                    float ext = 0.0f;
                    for (int ax = 0; ax < 3; ++ax) ext = std::max(ext, it.model->maxs[ax] - it.model->mins[ax]);
                    const bool def = it.model->arenaVertices || list == &shadowOnlyItems;
                    float sc = 0.0f;
                    for (int k = 0; k < 16; ++k) sc = std::max(sc, std::abs(it.transform[size_t(k)]));
                    if (def) rtTraceMaxDef = std::max(rtTraceMaxDef, ext); else rtTraceMaxRigid = std::max(rtTraceMaxRigid, ext);
                    rtTraceMaxT = std::max(rtTraceMaxT, sc);
                    ++rtTraceItems;
                }
                sceneRT.addItem(it.model->vertices, it.model->vertexOffset, uint32_t(sizeof(GpuVertex)), it.model->indices, ranges,
                                it.transform.data(), it.model, it.model->arenaVertices || list == &shadowOnlyItems,
                                list == &shadowOnlyItems ? metal::SceneRT::kMaskBody : metal::SceneRT::kMaskDynamic);
            }
        sceneRT.buildFrame(dev, cmd, active);
        static bool logged = false;
        if (active && !logged) logged = true, std::cout << sceneRT.describe() << "\n";
    }
    // The level's scene is about to be released: the item lists the renderer keeps between frames point into its models
    // (rtExtraItems, shadowOnlyItems), so they go first and the ray tracing's static scene is rebuilt for the next one.
    void forgetSceneItems() {
        rtExtraItems.clear();
        shadowOnlyItems.clear();
        sceneRT.clearStatic(); // its acceleration structures and the per-model caches (keyed by the models' addresses)
        sceneRTFor = 0;
        giLastFrame = ~0ull; // no GI history across levels
        envFor = nullptr;    // keyed by the sky texture's address, which the next level's sky may reuse
    }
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
    void initEnhanced(Mk& mk, const SDL_GPUShaderCreateInfo& vs, const SDL_GPUVertexBufferDescription& vbd, const SDL_GPUVertexAttribute* attrs) {
        enhTonemapPipe = mk("fs_enh_tonemap", 3, 1, false, true);
        enhTonemapTexPipe = mk("fs_enh_tonemap", 3, 1, false, false);
        enhLumPipe = mk("fs_enh_lum", 1, 0, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT);
        enhExpoPipe = mk("fs_enh_expo", 2, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R32_FLOAT);
        enhBloomPrePipe = mk("fs_enh_bloom_pre", 2, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhBloomDownPipe = mk("fs_enh_bloom_down", 1, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhBloomUpPipe = mk("fs_enh_bloom_up", 1, 1, true, false, true, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhPresentPipe = mk("fs_enh_present", 1, 1, false, false);
        enhPresentSdrPipe = mk("fs_enh_present", 1, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
        enhVelocityPipe = mk("fs_enh_velocity", 1, 1, false, false, false, kVelocityFormat);
        enhMotionViewPipe = mk("fs_enh_motion_view", 1, 0, false, true);
        enhAoPipe = mk("fs_enh_ao", 2, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhAoBlurPipe = mk("fs_enh_ao_blur", 1, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhAoViewPipe = mk("fs_enh_ao_view", 1, 0, false, true);
        enhTaaPipe = mk("fs_enh_taa", 6, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhMfxMotionPipe = mk("fs_enh_mfx_motion", 2, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT);
        enhAlphaMaskPipe = mk("fs_enh_alpha_mask", 1, 0, false, false, false, SDL_GPU_TEXTUREFORMAT_R8_UNORM);
        enhMfxDepthPipe = mk("fs_enh_mfx_depth", 1, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R32_FLOAT);
        enhFiniteCopyPipe = mk("fs_enh_finite_copy", 1, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhNanCountPipe = mk("fs_enh_nan_count", 1, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R32_FLOAT);
        enhNanSumPipe = mk("fs_enh_nan_sum", 1, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R32_FLOAT);
        enhNanInjectPipe = mk("fs_enh_nan_inject", 0, 0, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhMfxReactivePipe = mk("fs_enh_mfx_reactive", 4, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R8_UNORM);
        enhGiResolvePipe = mk("fs_enh_gi_resolve", 2, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhVolumePipe = mk("fs_enh_volume", 3, 2, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhVolumeApplyPipe = mk("fs_enh_volume_apply", 1, 0, true, false, true, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhMotionBlurPipe = mk("fs_enh_motion_blur", 2, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhDofPipe = mk("fs_enh_dof", 3, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT);
        enhDofFocusPipe = mk("fs_enh_dof_focus", 2, 1, false, false, false, SDL_GPU_TEXTUREFORMAT_R32_FLOAT);
        {   // $floatz + motion vectors (two targets); the previous position comes from a second vertex stream
            SDL_GPUShaderCreateInfo sv = vs;
            sv.entrypoint = "vs_floatz_vel";
            sv.num_uniform_buffers = 1;
            SDL_GPUShaderCreateInfo sf = vs;
            sf.entrypoint = "fs_floatz_vel";
            sf.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
            sf.num_samplers = 1;
            sf.num_uniform_buffers = 1;
            SDL_GPUShader* svs = SDL_CreateGPUShader(dev, &sv);
            SDL_GPUShader* sfs = SDL_CreateGPUShader(dev, &sf);
            if (!svs || !sfs) sdlFail("floatz velocity shaders");
            const SDL_GPUVertexBufferDescription vb2[2] = {vbd, {1, sizeof(GpuVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0}};
            const SDL_GPUVertexAttribute va[4] = {attrs[0], attrs[2], attrs[3], {9, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(GpuVertex, pos)}};
            SDL_GPUColorTargetDescription ct[2]{};
            ct[0].format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
            ct[1].format = kVelocityFormat;
            SDL_GPUGraphicsPipelineCreateInfo pi{};
            pi.vertex_shader = svs;
            pi.fragment_shader = sfs;
            pi.vertex_input_state.vertex_buffer_descriptions = vb2;
            pi.vertex_input_state.num_vertex_buffers = 2;
            pi.vertex_input_state.vertex_attributes = va;
            pi.vertex_input_state.num_vertex_attributes = 4;
            pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            pi.rasterizer_state.front_face = kFrontFace;
            pi.depth_stencil_state.enable_depth_test = true;
            pi.depth_stencil_state.enable_depth_write = true;
            pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
            pi.target_info.color_target_descriptions = ct;
            pi.target_info.num_color_targets = 2;
            pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
            pi.target_info.has_depth_stencil_target = true;
            for (int lvl = 0; lvl < 3; ++lvl)
                for (int c = 0; c < 3; ++c) {
                    pi.rasterizer_state.cull_mode = c == 0 ? SDL_GPU_CULLMODE_NONE : c == 1 ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_FRONT;
                    pi.rasterizer_state.enable_depth_bias = lvl > 0;
                    pi.rasterizer_state.depth_bias_slope_factor = float(lvl) * kPolygonOffsetScale;
                    enhFloatzVelPipes[lvl][c] = SDL_CreateGPUGraphicsPipeline(dev, &pi);
                    if (!enhFloatzVelPipes[lvl][c]) sdlFail("floatz velocity pipeline");
                }
            SDL_ReleaseGPUShader(dev, svs);
            SDL_ReleaseGPUShader(dev, sfs);
        }
        {   // sun shadow casters: depth only
            SDL_GPUShaderCreateInfo sv = vs;
            sv.entrypoint = "vs_shadow";
            sv.num_uniform_buffers = 1;
            SDL_GPUShaderCreateInfo sf = vs;
            sf.entrypoint = "fs_shadow";
            sf.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
            sf.num_samplers = 1;
            sf.num_uniform_buffers = 0;
            SDL_GPUShader* svs = SDL_CreateGPUShader(dev, &sv);
            SDL_GPUShader* sfs = SDL_CreateGPUShader(dev, &sf);
            if (!svs || !sfs) sdlFail("shadow shaders");
            SDL_GPUGraphicsPipelineCreateInfo pi{};
            pi.vertex_shader = svs;
            pi.fragment_shader = sfs;
            pi.vertex_input_state.vertex_buffer_descriptions = &vbd;
            pi.vertex_input_state.num_vertex_buffers = 1;
            pi.vertex_input_state.vertex_attributes = attrs;
            pi.vertex_input_state.num_vertex_attributes = 9;
            pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE; // 2005 meshes are often single-sided
            pi.rasterizer_state.enable_depth_bias = true;
            pi.rasterizer_state.depth_bias_constant_factor = 2.0f;
            pi.rasterizer_state.depth_bias_slope_factor = 2.5f;
            pi.depth_stencil_state.enable_depth_test = true;
            pi.depth_stencil_state.enable_depth_write = true;
            pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
            pi.target_info.num_color_targets = 0;
            pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
            pi.target_info.has_depth_stencil_target = true;
            enhShadowPipe = SDL_CreateGPUGraphicsPipeline(dev, &pi);
            if (!enhShadowPipe) sdlFail("shadow pipeline");
            SDL_ReleaseGPUShader(dev, svs);
            SDL_ReleaseGPUShader(dev, sfs);
        }
        SDL_GPUSamplerCreateInfo cs{};
        cs.min_filter = cs.mag_filter = SDL_GPU_FILTER_LINEAR; // 2 x 2 hardware percentage-closer filter per tap
        cs.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        cs.address_mode_u = cs.address_mode_v = cs.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        cs.enable_compare = true;
        cs.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL; // lit when the receiver's depth <= the stored caster depth
        shadowCmpSampler = SDL_CreateGPUSampler(dev, &cs);
        auto tex = [&](SDL_GPUTextureFormat f, uint32_t w, uint32_t h, SDL_GPUTextureUsageFlags usage, uint32_t levels = 1) {
            SDL_GPUTextureCreateInfo ti{};
            ti.type = SDL_GPU_TEXTURETYPE_2D;
            ti.format = f;
            ti.usage = usage;
            ti.width = w;
            ti.height = h;
            ti.layer_count_or_depth = 1;
            ti.num_levels = levels;
            SDL_GPUTexture* t = SDL_CreateGPUTexture(dev, &ti);
            if (!t) sdlFail("enhanced texture");
            return t;
        };
        shadowDummy = tex(SDL_GPU_TEXTUREFORMAT_D32_FLOAT, 1, 1, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        aoWhite = tex(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 1, 1, SDL_GPU_TEXTUREUSAGE_SAMPLER);
        {
            const uint8_t white[4] = {255, 255, 255, 255};
            Uploader up(dev);
            up.texture(aoWhite, 0, 0, 1, 1, white, 4);
        }
        const game::SunShadowQuality q = game::sunShadowQuality(enh.sunShadows);
        if (q.resolution > 0)
            shadowTex = tex(SDL_GPU_TEXTUREFORMAT_D32_FLOAT, uint32_t(q.resolution * q.cascades), uint32_t(q.resolution),
                            SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        {
            const game::WorldShadowQuality wq = game::worldShadowQuality(enh.worldShadows);
            if (wq.cascades > 0) {
                SDL_GPUTextureCreateInfo ti{};
                ti.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
                ti.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
                ti.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
                ti.width = ti.height = uint32_t(wq.resolution);
                ti.layer_count_or_depth = uint32_t(wq.cascades);
                ti.num_levels = 1;
                worldShadowArray = SDL_CreateGPUTexture(dev, &ti);
                if (!worldShadowArray) sdlFail("world cascade texture");
            }
            SDL_GPUTextureCreateInfo di{};
            di.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
            di.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
            di.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            di.width = di.height = 1, di.layer_count_or_depth = 1, di.num_levels = 1;
            shadowDummyArray = SDL_CreateGPUTexture(dev, &di);
            envDummy = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 1, 1, 1, 6, SDL_GPU_TEXTURETYPE_2D_ARRAY);
            const uint8_t black[4] = {0, 0, 0, 255};
            Uploader up(dev);
            for (uint32_t f = 0; f < 6; ++f) up.texture(envDummy, 0, f, 1, 1, black, 4);
            const uint32_t zero = 0;
            SDL_GPUBufferCreateInfo pbi{};
            pbi.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
            pbi.size = sizeof zero;
            probeIdxDummy = SDL_CreateGPUBuffer(dev, &pbi);
            if (!probeIdxDummy) sdlFail("probe index dummy");
            up.buffer(probeIdxDummy, &zero, sizeof zero);
            if (!shadowDummyArray) sdlFail("dummy shadow array");
        }
        lumLevels = 9; // 256 .. 1
        lumTex = tex(SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT, 256, 256, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, uint32_t(lumLevels));
        for (SDL_GPUTexture*& e : expoTex) e = tex(SDL_GPU_TEXTUREFORMAT_R32_FLOAT, 1, 1, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        bi.size = latticeCap = 7 * 16 * 64;
        latticeBuf = SDL_CreateGPUBuffer(dev, &bi);
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = latticeCap;
        latticeXfer = SDL_CreateGPUTransferBuffer(dev, &ti);
        if (!latticeBuf || !latticeXfer) sdlFail("lattice buffer");
    }

    void ensureBloomTargets(uint32_t w, uint32_t h) {
        if (!bloomTex.empty() && bloomW == w && bloomH == h) return;
        for (SDL_GPUTexture* t : bloomTex) SDL_ReleaseGPUTexture(dev, t);
        bloomTex.clear();
        bloomSize.clear();
        const int n = game::bloomLevels(int(w), int(h));
        uint32_t bw = std::max(w / 2, 1u), bh = std::max(h / 2, 1u);
        for (int i = 0; i < n; ++i) {
            SDL_GPUTextureCreateInfo ti{};
            ti.type = SDL_GPU_TEXTURETYPE_2D;
            ti.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
            ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            ti.width = bw;
            ti.height = bh;
            ti.layer_count_or_depth = 1;
            ti.num_levels = 1;
            SDL_GPUTexture* t = SDL_CreateGPUTexture(dev, &ti);
            if (!t) sdlFail("bloom texture");
            bloomTex.push_back(t);
            bloomSize.push_back({bw, bh});
            bw = std::max(bw / 2, 1u), bh = std::max(bh / 2, 1u);
        }
        bloomW = w, bloomH = h;
    }

    // Binds the enhanced resources of fs_main / fs_spec (shadow map at `shadowSlot`, the lattice buffer) and pushes the draw's lattice.
    void enhBind(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, uint32_t shadowSlot, const DrawItem* it, const std::vector<DrawItem>& items,
                 int noScreenSpace = 0, int reflectClass = 0) { // noScreenSpace: enhScreenMode
        if (!enh.enabled) return;
        const SDL_GPUTextureSamplerBinding sb[8] = {
            {shadowCascadesNow > 0 ? shadowTex : shadowDummy, shadowCmpSampler},
            {worldCascadesNow > 0 ? worldShadowArray : shadowDummyArray, shadowCmpSampler},
            {aoReady ? aoTex[0] : aoWhite, clampSampler},
            {envCube ? envCube : envDummy, clampSampler},
            {frameHist ? frameHist : aoWhite, clampSampler},
            {frameDepth ? frameDepth : aoWhite, pointClampSampler},
            {lightShadowAtlas ? lightShadowAtlas : shadowDummy, shadowCmpSampler},
            {giReady ? giTex[giCur] : aoWhite, clampSampler}}; // ray-traced global illumination (read only where its strength is set)
        SDL_BindGPUFragmentSamplers(pass, shadowSlot, sb, 8);
        SDL_GPUBuffer* const storage[3] = {latticeBuf, probeIdxDummy, probeIdxBuf ? probeIdxBuf : probeIdxDummy};
        SDL_BindGPUFragmentStorageBuffers(pass, 0, storage, 3); // lattice, (static-model lighting, bound by its draw), probe index
        EnhDrawUC d{};
        if (it && size_t(it - items.data()) < itemLattice.size()) d = itemLattice[size_t(it - items.data())];
        if (it && it->effects) d.step[3] = 1.0f; // sprites and clouds take no dynamic sun shadow
        // r_enhPlayerShadow: the view weapon and hands sit inside the player's body, so they skip the moving casters' map
        if (it && it->depthMax < 1.0f && !shadowOnlyItems.empty()) d.step[3] = 1.0f;
        // AO / contact shadows (and the moving objects' ray-traced shadows in them) come from the opaque depth: a blended surface
        // takes them where it lies on the opaque one (2, enhScreenMode); not a multiplying blend, sprites or the view model (1)
        d.origin[3] = float(noScreenSpace);
        if (it && (it->effects || it->depthMax < 1.0f)) d.origin[3] = 1.0f;
        if (!it) d.origin[0] = float(reflectClass); // world draws: the reflective surface class (EnhDrawU.origin.x)
        SDL_PushGPUFragmentUniformData(cmd, 2, &d, sizeof d);
    }

    // Before the scene pass: the sun shadow map of the moving casters, the light-grid lattices of the model items, the per-frame
    // fragment uniforms (slot 1).
    void enhPrepare(SDL_GPUCommandBuffer* cmd, const Scene& scene, const Camera& cam, const std::vector<DrawItem>& items, uint32_t w, uint32_t h);
    // After the scene pass: exposure and bloom.
    void enhPost(SDL_GPUCommandBuffer* cmd, uint32_t w, uint32_t h, const Camera& cam, bool floatzReady);

    void init(SDL_GPUDevice* device, SDL_GPUTextureFormat colorFormat_, int samples = 1) {
        dev = device;
        colorFormat = colorFormat_;
        // Enhanced mode (docs/render-enhanced.md): the scene renders into RGBA16F, so light above 1 survives to the tone curve. The
        // frame (composite, HUD) keeps the target's format.
        sceneFormat = enh.enabled ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT : colorFormat;
        // Enhanced mode with TAA (and so with MetalFX, which needs it): one sample (game::enhancedSceneSamples). The temporal filter
        // smooths the edges itself, and multisampling the RGBA16F scene cost 3.5 to 5 ms a frame at 3024 x 1712 on an M4 Pro.
        sceneSamples = game::enhancedSceneSamples(enh, samples);
        while (sceneSamples > 1 && !(SDL_GPUTextureSupportsSampleCount(dev, sceneFormat, sampleCountEnum()) &&
                                     SDL_GPUTextureSupportsSampleCount(dev, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, sampleCountEnum())))
            sceneSamples /= 2;
        SDL_GPUShaderCreateInfo vs{};
        vs.code = reinterpret_cast<const Uint8*>(kShaderSource);
        vs.code_size = sizeof(kShaderSource) - 1;
        if (enh.enabled) {
            // stage 5: the ray query variant only where the GPU has hardware ray tracing (docs/render-enhanced.md)
            enhancedLibrary = std::string(kEnhancedPrefix) + kShaderSource + kEnhancedPost;
            if (metalCaps.rayTracing) enhancedLibraryRT = "#define IW2_ENH_RT 1\n" + enhancedLibrary;
            vs.code = reinterpret_cast<const Uint8*>(enhancedLibrary.data());
            vs.code_size = enhancedLibrary.size();
        }
        vs.entrypoint = "vs_main";
        vs.format = SDL_GPU_SHADERFORMAT_MSL;
        vs.stage = SDL_GPU_SHADERSTAGE_VERTEX;
        vs.num_uniform_buffers = 1;
        SDL_GPUShaderCreateInfo vmain = vs;
        vmain.num_uniform_buffers = 2; // slot 1: gameTime (flag_flap)
        SDL_GPUShader* vsh = SDL_CreateGPUShader(dev, &vmain);
        SDL_GPUShaderCreateInfo fs = vs;
        fs.entrypoint = "fs_main";
        fs.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
        fs.num_samplers = 4;
        SDL_GPUShaderCreateInfo fmain = fs;
        SDL_GPUShader* overlayFsh = nullptr; // enhanced: the HUD keeps the default fs_main (no shadow / lattice resources)
        if (enh.enabled) {
            fmain.num_samplers = 12;       // + moving-caster shadows, world cascades, AO, environment cube, history, $floatz, light atlas, global illumination
            fmain.num_uniform_buffers = 3; // + EnhFragU (slot 1) and EnhDrawU (slot 2)
            fmain.num_storage_buffers = 3; // the light-grid lattices, (static-model lighting), the reflection probe index
            SDL_GPUShaderCreateInfo plain = fs;
            plain.code = reinterpret_cast<const Uint8*>(kShaderSource);
            plain.code_size = sizeof(kShaderSource) - 1;
            overlayFsh = SDL_CreateGPUShader(dev, &plain);
            if (!overlayFsh) sdlFail("overlay shader");
        }
        SDL_GPUShader* fsh = SDL_CreateGPUShader(dev, &fmain);
        if (!vsh || !fsh) sdlFail("SDL_CreateGPUShader");
        if (enh.enabled && !enhancedLibraryRT.empty()) {
            SDL_GPUShaderCreateInfo frt = fmain;
            frt.code = reinterpret_cast<const Uint8*>(enhancedLibraryRT.data());
            frt.code_size = enhancedLibraryRT.size();
            fmainRT = SDL_CreateGPUShader(dev, &frt);
            if (!fmainRT) sdlFail("ray query shader");
        }

        SDL_GPUVertexBufferDescription vbd{};
        vbd.slot = 0;
        vbd.pitch = sizeof(GpuVertex);
        vbd.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        SDL_GPUVertexAttribute attrs[9] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(GpuVertex, pos)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(GpuVertex, normal)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(GpuVertex, color)},
            {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(GpuVertex, uv)},
            {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(GpuVertex, lmUv)},
            {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(GpuVertex, light)},
            {6, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(GpuVertex, tangent)},
            {7, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(GpuVertex, binormal)},
            {8, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(GpuVertex, wave)},
        };

        SDL_GPUVertexBufferDescription vbd2[2] = {vbd, {1, 24, SDL_GPU_VERTEXINPUTRATE_VERTEX, 0}};
        SDL_GPUVertexAttribute attrs8[8] = {attrs[0], attrs[1], attrs[2], attrs[3], attrs[4], attrs[5],
                                            {6, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0},
                                            {7, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 12}};
        SDL_GPUShaderCreateInfo svsi = vs;
        svsi.entrypoint = "vs_spec";
        SDL_GPUShaderCreateInfo sfsi = fs;
        sfsi.entrypoint = "fs_spec";
        sfsi.num_samplers = 8;
        if (enh.enabled) sfsi.num_samplers = 16, sfsi.num_uniform_buffers = 3, sfsi.num_storage_buffers = 3;
        SDL_GPUShaderCreateInfo dfsi = fs;
        dfsi.entrypoint = "fs_dlight";
        dfsi.num_samplers = 3;
        if (enh.enabled) dfsi.num_samplers = 5; // + the point light shadow atlas, the ray-traced lights
        SDL_GPUShader* dlightFsh = SDL_CreateGPUShader(dev, &dfsi);
        SDL_GPUShaderCreateInfo dvsi = vs;
        dvsi.entrypoint = "vs_dlight";
        dvsi.num_uniform_buffers = 2; // slot 1: gameTime (flag_flap)
        SDL_GPUShader* dlightVsh = SDL_CreateGPUShader(dev, &dvsi);
        if (!dlightFsh || !dlightVsh) sdlFail("dlight shader");
        const SDL_GPUVertexAttribute* dlightAttrs = attrs; // tangent frame and flag wave from the one vertex buffer
        SDL_GPUShader* specVsh = SDL_CreateGPUShader(dev, &svsi);
        SDL_GPUShader* specFsh = SDL_CreateGPUShader(dev, &sfsi);
        if (!specVsh || !specFsh) sdlFail("spec shaders");
        SDL_GPUShaderCreateInfo pvsi = vmain;
        pvsi.entrypoint = "vs_probe";
        SDL_GPUShaderCreateInfo pfsi = fs;
        pfsi.entrypoint = "fs_probe";
        pfsi.num_samplers = 5;
        if (enh.enabled) pfsi.num_samplers = 13, pfsi.num_uniform_buffers = 3, pfsi.num_storage_buffers = 3;
        SDL_GPUShader* probeVsh = SDL_CreateGPUShader(dev, &pvsi);
        SDL_GPUShader* probeFsh = SDL_CreateGPUShader(dev, &pfsi);
        if (!probeVsh || !probeFsh) sdlFail("probe shaders");
        SDL_GPUShaderCreateInfo smvsi = pvsi;
        smvsi.entrypoint = "vs_smodel";
        SDL_GPUShaderCreateInfo smfsi = pfsi;
        smfsi.entrypoint = "fs_smodel";
        smfsi.num_storage_buffers = enh.enabled ? 3 : 1; // enhanced: the lattice, the static-model lighting, the probe index
        SDL_GPUShader* smodelVsh = SDL_CreateGPUShader(dev, &smvsi);
        SDL_GPUShader* smodelFsh = SDL_CreateGPUShader(dev, &smfsi);
        if (!smodelVsh || !smodelFsh) sdlFail("static model shaders");
        for (int p = 0; p < 5; ++p) {
            SDL_GPUColorTargetDescription ct{};
            ct.format = sceneFormat;
            if (p >= 2) {
                ct.blend_state.enable_blend = true;
                ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
                ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
                ct.blend_state.src_color_blendfactor = p == 4 ? SDL_GPU_BLENDFACTOR_DST_COLOR : p == 2 ? SDL_GPU_BLENDFACTOR_SRC_ALPHA : SDL_GPU_BLENDFACTOR_ONE;
                ct.blend_state.dst_color_blendfactor = p == 4 ? SDL_GPU_BLENDFACTOR_ZERO : p == 2 ? SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA : SDL_GPU_BLENDFACTOR_ONE;
                ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            }
            SDL_GPUGraphicsPipelineCreateInfo pi{};
            pi.vertex_shader = vsh;
            pi.fragment_shader = fsh;
            pi.vertex_input_state.vertex_buffer_descriptions = &vbd;
            pi.vertex_input_state.num_vertex_buffers = 1;
            pi.vertex_input_state.vertex_attributes = attrs;
            pi.vertex_input_state.num_vertex_attributes = 9;
            pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
            pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            pi.depth_stencil_state.enable_depth_test = true;
            pi.depth_stencil_state.enable_depth_write = p < 2;
            pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
            pi.target_info.color_target_descriptions = &ct;
            pi.target_info.num_color_targets = 1;
            pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
            pi.target_info.has_depth_stencil_target = true;
            if (p == int(Pass::Blend)) { // the HUD / composite quads draw into the frame (colorFormat)
                SDL_GPUGraphicsPipelineCreateInfo oi = pi;
                SDL_GPUColorTargetDescription oct = ct;
                oct.format = colorFormat;
                oi.target_info.color_target_descriptions = &oct;
                if (overlayFsh) oi.fragment_shader = overlayFsh;
                overlayPipe = SDL_CreateGPUGraphicsPipeline(dev, &oi);
                if (!overlayPipe) sdlFail("SDL_CreateGPUGraphicsPipeline");
            }
            multisampleScene(pi, p == int(Pass::AlphaTest));
            pipelines[p] = SDL_CreateGPUGraphicsPipeline(dev, &pi);
            if (!pipelines[p]) sdlFail("SDL_CreateGPUGraphicsPipeline");
            // Polygon offset (1.3 renderer 0x1003d230): level = state bits 4–5; D3DRS_SLOPESCALEDEPTHBIAS =
            // level · r_polygonOffsetScale and D3DRS_DEPTHBIAS = level · r_polygonOffsetBias / 65536 (0x1019be30);
            // both dvars default −1 (0x1000adaa / 0x1000adce). Without slope-scale support the depth bias is
            // doubled instead (not used here). The slope part is the pipeline's slope factor; the constant part is
            // added to the clip depth in the vertex shader (eye.w), which is the D3D9 meaning of DEPTHBIAS.
            // Cull: D3D9 treats clockwise screen-space triangles as front faces; kFrontFace is the winding that
            // matches it under this viewer's projection (checked on the rendered world, not a game rule).
            for (int lvl = 0; lvl <= 2; ++lvl)
                for (int c = 0; c < 3; ++c) {
                    pi.rasterizer_state.enable_depth_bias = lvl > 0;
                    pi.rasterizer_state.depth_bias_slope_factor = float(lvl) * kPolygonOffsetScale;
                    pi.rasterizer_state.cull_mode = c == 0 ? SDL_GPU_CULLMODE_NONE : c == 1 ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_FRONT;
                    pi.rasterizer_state.front_face = kFrontFace;
                    multisampleScene(pi, p == int(Pass::AlphaTest));
                    statePipelines[p][lvl][c] = SDL_CreateGPUGraphicsPipeline(dev, &pi);
                    if (!statePipelines[p][lvl][c]) sdlFail("SDL_CreateGPUGraphicsPipeline");
                    if (fmainRT) {
                        SDL_GPUGraphicsPipelineCreateInfo rpi = pi;
                        rpi.fragment_shader = fmainRT;
                        statePipelinesRT[p][lvl][c] = SDL_CreateGPUGraphicsPipeline(dev, &rpi);
                        if (!statePipelinesRT[p][lvl][c]) sdlFail("ray query pipeline");
                    }
                    SDL_GPUGraphicsPipelineCreateInfo ppi = pi; // lprobe*: same states, the probe shaders
                    ppi.vertex_shader = probeVsh;
                    ppi.fragment_shader = probeFsh;
                    probePipelines[p][lvl][c] = SDL_CreateGPUGraphicsPipeline(dev, &ppi);
                    if (!probePipelines[p][lvl][c]) sdlFail("probe pipeline");
                    ppi.vertex_shader = smodelVsh;
                    ppi.fragment_shader = smodelFsh;
                    smodelPipelines[p][lvl][c] = SDL_CreateGPUGraphicsPipeline(dev, &ppi);
                    if (!smodelPipelines[p][lvl][c]) sdlFail("static model pipeline");
                }
            if (p == 3) { // l_point (stateMap additive_nofog): ONE / ONE, depth test only
                pi.vertex_shader = dlightVsh;
                pi.fragment_shader = dlightFsh;
                pi.vertex_input_state.vertex_attributes = dlightAttrs;
                pi.vertex_input_state.num_vertex_attributes = 9;
                for (int lvl = 0; lvl <= 2; ++lvl)
                    for (int c = 0; c < 3; ++c) {
                        pi.rasterizer_state.enable_depth_bias = lvl > 0;
                        pi.rasterizer_state.depth_bias_slope_factor = float(lvl) * kPolygonOffsetScale;
                        pi.rasterizer_state.cull_mode = c == 0 ? SDL_GPU_CULLMODE_NONE : c == 1 ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_FRONT;
                        pi.rasterizer_state.front_face = kFrontFace;
                        multisampleScene(pi, false);
                        dlightPipelines[lvl][c] = SDL_CreateGPUGraphicsPipeline(dev, &pi);
                        if (!dlightPipelines[lvl][c]) sdlFail("dlight pipeline");
                    }
                pi.vertex_shader = vsh;
                pi.fragment_shader = fsh;
                pi.vertex_input_state.vertex_attributes = attrs;
                pi.vertex_input_state.num_vertex_attributes = 9;
                pi.rasterizer_state.enable_depth_bias = false;
                pi.rasterizer_state.depth_bias_slope_factor = 0;
                pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            }
            if (p < 3) { // lmap_s (specular) variants: tangent frame in vertex buffer 1, six samplers
                pi.vertex_shader = specVsh;
                pi.fragment_shader = specFsh;
                pi.vertex_input_state.vertex_buffer_descriptions = vbd2;
                pi.vertex_input_state.num_vertex_buffers = 2;
                pi.vertex_input_state.vertex_attributes = attrs8;
                pi.vertex_input_state.num_vertex_attributes = 8;
                for (int lvl = 0; lvl <= 2; ++lvl)
                    for (int c = 0; c < 3; ++c) {
                        pi.rasterizer_state.enable_depth_bias = lvl > 0;
                        pi.rasterizer_state.depth_bias_slope_factor = float(lvl) * kPolygonOffsetScale;
                        pi.rasterizer_state.cull_mode = c == 0 ? SDL_GPU_CULLMODE_NONE : c == 1 ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_FRONT;
                        pi.rasterizer_state.front_face = kFrontFace;
                        multisampleScene(pi, p == int(Pass::AlphaTest));
                        specPipelines[p][lvl][c] = SDL_CreateGPUGraphicsPipeline(dev, &pi);
                        if (!specPipelines[p][lvl][c]) sdlFail("spec pipeline");
                    }
                pi.vertex_shader = vsh;
                pi.fragment_shader = fsh;
                pi.vertex_input_state.vertex_buffer_descriptions = &vbd;
                pi.vertex_input_state.num_vertex_buffers = 1;
                pi.vertex_input_state.vertex_attributes = attrs;
                pi.vertex_input_state.num_vertex_attributes = 9;
            }
            pi.rasterizer_state.enable_depth_bias = false;
            pi.rasterizer_state.depth_bias_slope_factor = 0;
            pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        }
        SDL_ReleaseGPUShader(dev, specVsh);
        SDL_ReleaseGPUShader(dev, specFsh);
        SDL_ReleaseGPUShader(dev, probeVsh);
        SDL_ReleaseGPUShader(dev, probeFsh);
        SDL_ReleaseGPUShader(dev, smodelVsh);
        SDL_ReleaseGPUShader(dev, smodelFsh);
        {
            SDL_GPUShaderCreateInfo svs = vs;
            svs.entrypoint = "vs_sky";
            SDL_GPUShaderCreateInfo sfs = fs;
            sfs.entrypoint = "fs_sky";
            sfs.num_samplers = 1;
            SDL_GPUShader* sv = SDL_CreateGPUShader(dev, &svs);
            SDL_GPUShader* sf = SDL_CreateGPUShader(dev, &sfs);
            if (!sv || !sf) sdlFail("sky shaders");
            SDL_GPUColorTargetDescription ct{};
            ct.format = sceneFormat;
            SDL_GPUGraphicsPipelineCreateInfo pi{};
            pi.vertex_shader = sv;
            pi.fragment_shader = sf;
            pi.vertex_input_state.vertex_buffer_descriptions = &vbd;
            pi.vertex_input_state.num_vertex_buffers = 1;
            pi.vertex_input_state.vertex_attributes = attrs;
            pi.vertex_input_state.num_vertex_attributes = 9;
            pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
            pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            pi.depth_stencil_state.enable_depth_test = true;
            pi.depth_stencil_state.enable_depth_write = false;
            pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
            pi.target_info.color_target_descriptions = &ct;
            pi.target_info.num_color_targets = 1;
            pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
            pi.target_info.has_depth_stencil_target = true;
            ct.blend_state.enable_color_write_mask = true;
            ct.blend_state.color_write_mask = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G | SDL_GPU_COLORCOMPONENT_B; // alpha stays 0 for sky (scene alpha = non-sky mask for glow_setup)
            multisampleScene(pi, false);
            skyPipeline = SDL_CreateGPUGraphicsPipeline(dev, &pi);
            if (!skyPipeline) sdlFail("sky pipeline");
            // objective.sm: blendFunc Add, SrcAlpha, One; separateAlphaBlendFunc Disable; cullFace Back; depthTest LessEqual;
            // depthWrite Disable; colorWrite Enable, Disable (rgb only); fog Disable; polygonOffset passthrough (the material's).
            {
                SDL_GPUShaderCreateInfo ofi = fs;
                ofi.entrypoint = "fs_objective";
                ofi.num_samplers = 1;
                SDL_GPUShader* ofs = SDL_CreateGPUShader(dev, &ofi);
                if (!ofs) sdlFail("objective shader");
                SDL_GPUColorTargetDescription oct{};
                oct.format = sceneFormat;
                oct.blend_state.enable_blend = true;
                oct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
                oct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
                oct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                oct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                oct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
                oct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                oct.blend_state.enable_color_write_mask = true;
                oct.blend_state.color_write_mask = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G | SDL_GPU_COLORCOMPONENT_B;
                SDL_GPUGraphicsPipelineCreateInfo opi{};
                opi.vertex_shader = vsh;
                opi.fragment_shader = ofs;
                opi.vertex_input_state.vertex_buffer_descriptions = &vbd;
                opi.vertex_input_state.num_vertex_buffers = 1;
                opi.vertex_input_state.vertex_attributes = attrs;
                opi.vertex_input_state.num_vertex_attributes = 9;
                opi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
                opi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
                opi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
                opi.rasterizer_state.front_face = kFrontFace;
                opi.depth_stencil_state.enable_depth_test = true;
                opi.depth_stencil_state.enable_depth_write = false;
                opi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
                opi.target_info.color_target_descriptions = &oct;
                opi.target_info.num_color_targets = 1;
                opi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
                opi.target_info.has_depth_stencil_target = true;
                for (int lvl = 0; lvl <= 2; ++lvl) {
                    opi.rasterizer_state.enable_depth_bias = lvl > 0;
                    opi.rasterizer_state.depth_bias_slope_factor = float(lvl) * kPolygonOffsetScale;
                    multisampleScene(opi, false);
                    objectivePipelines[lvl] = SDL_CreateGPUGraphicsPipeline(dev, &opi);
                    if (!objectivePipelines[lvl]) sdlFail("objective pipeline");
                }
                SDL_ReleaseGPUShader(dev, ofs);
            }
            SDL_ReleaseGPUShader(dev, sv);
            SDL_ReleaseGPUShader(dev, sf);
        }
        {
            SDL_GPUShaderCreateInfo gv = vs;
            gv.entrypoint = "vs_fs";
            gv.num_uniform_buffers = 0;
            SDL_GPUShader* gvs = SDL_CreateGPUShader(dev, &gv);
            auto mk = [&](const char* entry, uint32_t samplers, uint32_t ubs, bool blend, bool depthTarget, bool additive = false,
                          SDL_GPUTextureFormat fmt = SDL_GPU_TEXTUREFORMAT_INVALID) {
                if (fmt == SDL_GPU_TEXTUREFORMAT_INVALID) fmt = colorFormat;
                SDL_GPUShaderCreateInfo gf = fs;
                gf.entrypoint = entry;
                gf.num_samplers = samplers;
                gf.num_uniform_buffers = ubs;
                SDL_GPUShader* gfs = SDL_CreateGPUShader(dev, &gf);
                if (!gvs || !gfs) sdlFail("glow shaders");
                SDL_GPUColorTargetDescription ct{};
                ct.format = fmt;
                if (blend) { // premultiplied over: rgb + dst * (1 - a)
                    ct.blend_state.enable_blend = true;
                    ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
                    ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
                    ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                    ct.blend_state.dst_color_blendfactor = additive ? SDL_GPU_BLENDFACTOR_ONE : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                    ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
                    ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                }
                SDL_GPUGraphicsPipelineCreateInfo pi{};
                pi.vertex_shader = gvs;
                pi.fragment_shader = gfs;
                pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
                pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
                pi.depth_stencil_state.enable_depth_test = false;
                pi.depth_stencil_state.enable_depth_write = false;
                pi.target_info.color_target_descriptions = &ct;
                pi.target_info.num_color_targets = 1;
                if (depthTarget) {
                    pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
                    pi.target_info.has_depth_stencil_target = true;
                }
                SDL_GPUGraphicsPipeline* gp = SDL_CreateGPUGraphicsPipeline(dev, &pi);
                if (!gp) sdlFail("glow pipeline");
                SDL_ReleaseGPUShader(dev, gfs);
                return gp;
            };
            copyPipe = mk("fs_copy", 1, 0, false, true);
            glowSetupPipe = mk("fs_glow_setup", 2, 1, false, false, false, sceneFormat); // into the quarter-size scene-format images
            glowBlurPipe = mk("fs_glow_blur", 1, 1, false, false, false, sceneFormat);
            glowApplyPipe = mk("fs_glow_apply", 2, 1, true, true);
            glowBloomPipe = mk("fs_glow_bloom", 1, 1, true, true, true);
            feedbackBlendPipe = mk("fs_feedback_blend", 1, 1, true, true);
            gammaPipe = mk("fs_gamma", 1, 1, false, false);
            if (enh.enabled) initEnhanced(mk, vs, vbd, attrs);
            SDL_ReleaseGPUShader(dev, gvs);
        }
        {
            // Effects that read the post-sun copy / $floatz: distortion_floatz.tech (stateMap nofog with the material's blend
            // 0x65 = SrcAlpha / InvSrcAlpha, depth test, no depth write) and zfeather(_add).tech.
            auto mkFx = [&](const char* vsEntry, const char* fsEntry, uint32_t samplers, int blend) {
                SDL_GPUShaderCreateInfo ev = vs;
                ev.entrypoint = vsEntry;
                SDL_GPUShaderCreateInfo ef = fs;
                ef.entrypoint = fsEntry;
                ef.num_samplers = samplers;
                ef.num_uniform_buffers = 1;
                SDL_GPUShader* evs = SDL_CreateGPUShader(dev, &ev);
                SDL_GPUShader* efs = SDL_CreateGPUShader(dev, &ef);
                if (!evs || !efs) sdlFail("effect shaders");
                SDL_GPUColorTargetDescription ct{};
                ct.format = sceneFormat;
                ct.blend_state.enable_blend = true;
                ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
                ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
                ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                ct.blend_state.dst_color_blendfactor = blend == 1 ? SDL_GPU_BLENDFACTOR_ONE : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                SDL_GPUGraphicsPipelineCreateInfo pi{};
                pi.vertex_shader = evs;
                pi.fragment_shader = efs;
                pi.vertex_input_state.vertex_buffer_descriptions = &vbd;
                pi.vertex_input_state.num_vertex_buffers = 1;
                pi.vertex_input_state.vertex_attributes = attrs;
                pi.vertex_input_state.num_vertex_attributes = 9;
                pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
                pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
                pi.depth_stencil_state.enable_depth_test = true;
                pi.depth_stencil_state.enable_depth_write = false;
                pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
                pi.target_info.color_target_descriptions = &ct;
                pi.target_info.num_color_targets = 1;
                pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
                pi.target_info.has_depth_stencil_target = true;
                multisampleScene(pi, false);
                SDL_GPUGraphicsPipeline* gp = SDL_CreateGPUGraphicsPipeline(dev, &pi);
                if (!gp) sdlFail("effect pipeline");
                SDL_ReleaseGPUShader(dev, evs);
                SDL_ReleaseGPUShader(dev, efs);
                return gp;
            };
            distortionPipe = mkFx("vs_distort", "fs_distort", 3, 0);
            {
                // build_floatz.sm: no blend, depth write on, colour write on, alpha test Always (the atest shader clips), cull and
                // polygon offset passthrough.
                SDL_GPUShaderCreateInfo ev = vs;
                ev.entrypoint = "vs_floatz";
                SDL_GPUShaderCreateInfo ef = fs;
                ef.entrypoint = "fs_floatz";
                ef.num_samplers = 1;
                ef.num_uniform_buffers = 1;
                SDL_GPUShader* evs = SDL_CreateGPUShader(dev, &ev);
                SDL_GPUShader* efs = SDL_CreateGPUShader(dev, &ef);
                if (!evs || !efs) sdlFail("floatz shaders");
                SDL_GPUColorTargetDescription ct{};
                ct.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
                SDL_GPUGraphicsPipelineCreateInfo pi{};
                pi.vertex_shader = evs;
                pi.fragment_shader = efs;
                pi.vertex_input_state.vertex_buffer_descriptions = &vbd;
                pi.vertex_input_state.num_vertex_buffers = 1;
                pi.vertex_input_state.vertex_attributes = attrs;
                pi.vertex_input_state.num_vertex_attributes = 9;
                pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
                pi.rasterizer_state.front_face = kFrontFace;
                pi.depth_stencil_state.enable_depth_test = true;
                pi.depth_stencil_state.enable_depth_write = true;
                pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
                pi.target_info.color_target_descriptions = &ct;
                pi.target_info.num_color_targets = 1;
                pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
                pi.target_info.has_depth_stencil_target = true;
                for (int lvl = 0; lvl < 3; ++lvl)
                    for (int c = 0; c < 3; ++c) {
                        pi.rasterizer_state.cull_mode = c == 0 ? SDL_GPU_CULLMODE_NONE : c == 1 ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_FRONT;
                        pi.rasterizer_state.enable_depth_bias = lvl > 0;
                        pi.rasterizer_state.depth_bias_slope_factor = float(lvl) * kPolygonOffsetScale;
                        floatzPipes[lvl][c] = SDL_CreateGPUGraphicsPipeline(dev, &pi);
                        if (!floatzPipes[lvl][c]) sdlFail("floatz pipeline");
                    }
                SDL_ReleaseGPUShader(dev, evs);
                SDL_ReleaseGPUShader(dev, efs);
            }
            featherPipes[0] = mkFx("vs_feather", "fs_feather", 3, 0);
            featherPipes[1] = mkFx("vs_feather", "fs_feather", 3, 1); // zfeather_add_nofog.sm: Add, SrcAlpha, One
        }
        {
            SDL_GPUShaderCreateInfo wvs = vs;
            wvs.entrypoint = "vs_water";
            SDL_GPUShaderCreateInfo wfs = fs;
            wfs.entrypoint = "fs_water";
            wfs.num_samplers = 2;
            wfs.num_uniform_buffers = 1;
            if (enh.enabled) wfs.num_samplers = 10, wfs.num_uniform_buffers = 3, wfs.num_storage_buffers = 3; // after the default count
            SDL_GPUShader* wv = SDL_CreateGPUShader(dev, &wvs);
            SDL_GPUShader* wf = SDL_CreateGPUShader(dev, &wfs);
            SDL_GPUShader* wfRT = nullptr; // stage 5: the water with ray-traced reflections
            if (enh.enabled && !enhancedLibraryRT.empty()) {
                SDL_GPUShaderCreateInfo wrt = wfs;
                wrt.code = reinterpret_cast<const Uint8*>(enhancedLibraryRT.data());
                wrt.code_size = enhancedLibraryRT.size();
                wfRT = SDL_CreateGPUShader(dev, &wrt);
                if (!wfRT) sdlFail("ray query water shader");
            }
            if (!wv || !wf) sdlFail("water shaders");
            for (int blend = 0; blend < 2; ++blend) {
                SDL_GPUColorTargetDescription ct{};
                ct.format = sceneFormat;
                if (blend) { // nofog.sm: blendFunc passthrough (SrcAlpha, InvSrcAlpha), separateAlphaBlendFunc Add InvDestAlpha, One
                    ct.blend_state.enable_blend = true;
                    ct.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
                    ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
                    ct.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                    ct.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                    ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
                    ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                }
                SDL_GPUGraphicsPipelineCreateInfo pi{};
                pi.vertex_shader = wv;
                pi.fragment_shader = wf;
                pi.vertex_input_state.vertex_buffer_descriptions = &vbd;
                pi.vertex_input_state.num_vertex_buffers = 1;
                pi.vertex_input_state.vertex_attributes = attrs;
                pi.vertex_input_state.num_vertex_attributes = 9;
                pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
                pi.rasterizer_state.front_face = kFrontFace;
                pi.depth_stencil_state.enable_depth_test = true;
                pi.depth_stencil_state.enable_depth_write = !blend; // nofog.sm depthWrite: Enable only when mtlBlendOp == Disable
                pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
                pi.target_info.color_target_descriptions = &ct;
                pi.target_info.num_color_targets = 1;
                pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
                pi.target_info.has_depth_stencil_target = true;
                for (int c = 0; c < 3; ++c) {
                    pi.rasterizer_state.cull_mode = c == 0 ? SDL_GPU_CULLMODE_NONE : c == 1 ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_FRONT;
                    multisampleScene(pi, false);
                    waterPipelines[blend][c] = SDL_CreateGPUGraphicsPipeline(dev, &pi);
                    if (!waterPipelines[blend][c]) sdlFail("water pipeline");
                    if (wfRT) {
                        SDL_GPUGraphicsPipelineCreateInfo rpi = pi;
                        rpi.fragment_shader = wfRT;
                        waterPipelinesRT[blend][c] = SDL_CreateGPUGraphicsPipeline(dev, &rpi);
                        if (!waterPipelinesRT[blend][c]) sdlFail("ray query water pipeline");
                    }
                }
            }
            SDL_ReleaseGPUShader(dev, wv);
            SDL_ReleaseGPUShader(dev, wf);
            if (wfRT) SDL_ReleaseGPUShader(dev, wfRT);
        }
        SDL_ReleaseGPUShader(dev, vsh);
        SDL_ReleaseGPUShader(dev, fsh);
        if (overlayFsh) SDL_ReleaseGPUShader(dev, overlayFsh);

        SDL_GPUSamplerCreateInfo si{};
        si.min_filter = SDL_GPU_FILTER_LINEAR;
        si.mag_filter = SDL_GPU_FILTER_LINEAR;
        si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
        si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        si.enable_anisotropy = true;
        si.max_anisotropy = 8;
        si.max_lod = 1000;
        samplerDev = dev;
        repeatSampler = SDL_CreateGPUSampler(dev, &si);
        si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        si.enable_anisotropy = false;
        clampSampler = SDL_CreateGPUSampler(dev, &si);
        si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        waterMapSampler = SDL_CreateGPUSampler(dev, &si);
        si.min_filter = si.mag_filter = SDL_GPU_FILTER_NEAREST;
        si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        pointClampSampler = SDL_CreateGPUSampler(dev, &si);
    }

    void ensureBlurTargets(uint32_t w, uint32_t h) {
        if (sceneTex && blurW == w && blurH == h) return;
        for (SDL_GPUTexture** t : {&sceneTex, &quarterTex, &pingpongTex[0], &pingpongTex[1], &glowTex, &ghostTex[0], &ghostTex[1],
                                   &postSunTex, &floatzTex})
            if (*t) SDL_ReleaseGPUTexture(dev, *t), *t = nullptr;
        auto make = [&](uint32_t tw, uint32_t th, SDL_GPUTextureFormat fmt = SDL_GPU_TEXTUREFORMAT_INVALID) {
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = fmt == SDL_GPU_TEXTUREFORMAT_INVALID ? sceneFormat : fmt;
            info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            info.width = std::max(tw, 1u);
            info.height = std::max(th, 1u);
            info.layer_count_or_depth = 1;
            info.num_levels = 1;
            SDL_GPUTexture* t = SDL_CreateGPUTexture(dev, &info);
            if (!t) sdlFail("blur texture");
            return t;
        };
        sceneTex = make(w, h);
        pingpongTex[0] = make(w / 4, h / 4); // all screen filter targets: (width >> 2, height >> 2), gfx 0x100235aa onwards
        pingpongTex[1] = make(w / 4, h / 4);
        glowTex = make(w / 4, h / 4);
        ghostTex[0] = make(w, h, colorFormat); // composed frames
        ghostTex[1] = make(w, h, colorFormat);
        ghostValid = false;
        postSunTex = make(w, h);
        {
            // $floatz: D3DFMT_R32F, window size (0x10023240..0x10023276).
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
            info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            info.width = std::max(w, 1u);
            info.height = std::max(h, 1u);
            info.layer_count_or_depth = 1;
            info.num_levels = 1;
            floatzTex = SDL_CreateGPUTexture(dev, &info);
            if (!floatzTex) sdlFail("floatz texture");
        }
        quarterTex = make(w / 4, h / 4); // $blurred_screen: (screenW>>2, screenH>>2) clamped >= 1 (gfx 0x100235b5)
        if (!blurVerts) {
            SDL_GPUBufferCreateInfo vb{};
            vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
            vb.size = uint32_t(12 * sizeof(GpuVertex));
            blurVerts = SDL_CreateGPUBuffer(dev, &vb);
        }
        blurW = w;
        blurH = h;
    }

    void ensureDepth(uint32_t w, uint32_t h) {
        if (depth && depthW == w && depthH == h) return;
        if (depth) SDL_ReleaseGPUTexture(dev, depth);
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER; // read by the $floatz build
        info.width = w;
        info.height = h;
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        depth = SDL_CreateGPUTexture(dev, &info);
        if (!depth) sdlFail("depth texture");
        depthW = w;
        depthH = h;
        if (sceneSamples > 1) {
            for (SDL_GPUTexture** t : {&msaaColor, &msaaDepth})
                if (*t) SDL_ReleaseGPUTexture(dev, *t), *t = nullptr;
            SDL_GPUTextureCreateInfo ms = info;
            ms.sample_count = sampleCountEnum();
            ms.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
            msaaDepth = SDL_CreateGPUTexture(dev, &ms);
            ms.format = sceneFormat;
            ms.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
            msaaColor = SDL_CreateGPUTexture(dev, &ms);
            if (!msaaDepth || !msaaColor) sdlFail("multisample targets");
        }
    }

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

    void cullWorld(SDL_GPUCommandBuffer* cmd, const Scene& scene, const Camera& cam, const Mat4& vp) {
        static const bool noCull = std::getenv("IW2_NO_CULL") != nullptr;
        static const bool noLod = std::getenv("IW2_NO_LOD") != nullptr; // debug: LOD 0 and no distance cull, the plane and light culls stay
        static const bool noPortals = std::getenv("IW2_NO_PORTALS") != nullptr; // debug: the plane test only, no portal flood
        // The plane list (0x1000a910): four side planes, the near plane and, with a far distance, the far plane.
        std::vector<game::ViewPlane> planes(4);
        game::frustumSidePlanes(vp.data(), planes.data());
        const Vec3 f = cam.forward();
        const float eye[3] = {cam.pos.x, cam.pos.y, cam.pos.z}, fwd[3] = {f.x, f.y, f.z};
        planes.push_back(game::nearViewPlane(eye, fwd));
        if (farDist != 0.0f) planes.push_back(game::farViewPlane(eye, fwd, farDist));
        const size_t tailCount = planes.size() - 4;
        const game::LodView lv = game::lodView(eye, cam.fovX43, lodScaleDvar, lodBiasDvar);
        cullStats = {};
        cullStats.models = uint32_t(scene.staticModels.size());
        cullStats.soups = uint32_t(scene.soupBoxes.size());
        staticLods.resize(scene.staticModels.size());
        for (size_t i = 0; i < scene.staticModels.size(); ++i) {
            const StaticModelInstance& m = scene.staticModels[i];
            const int lod = noCull || noLod ? 0 : game::staticModelLod(lv, m.origin, m.scale, m.lodDist, m.lodCount);
            if (lod < 0) ++cullStats.modelsBeyond;
            staticLods[i] = int8_t(lod);
        }
        soupVisible.assign(scene.soupBoxes.size(), noCull ? 1 : 0);
        // Portal flood from the camera cell; outside every cell (or when the flood gives up) each box is tested against the plane list.
        const int cell = noCull || noPortals || !scene.vis.valid() ? -1 : game::cellForPoint(scene.vis, eye);
        cullStats.cell = cell;
        game::PortalFlood flood;
        if (cell >= 0) {
            game::FloodParams fp;
            for (int a = 0; a < 3; ++a) fp.eye[a] = eye[a], fp.forward[a] = fwd[a];
            fp.viewProj = vp.data();
            flood = game::portalFlood(scene.vis, cell, planes, tailCount, fp);
            cullStats.visits = int(flood.visits.size());
            cullStats.portals = flood.portalsTaken;
        }
        if (!noCull && cell >= 0 && !flood.fellBack) {
            std::vector<uint8_t> modelSeen(scene.staticModels.size(), 0);
            for (const game::CellVisit& v : flood.visits) {
                const std::vector<game::ViewPlane>& pl = flood.planeLists[size_t(v.planeList)];
                for (const int s : scene.vis.cells[size_t(v.cell)].surfaces) {
                    if (s < 0 || size_t(s) >= scene.soupBoxOfSoup.size()) continue;
                    const int b = scene.soupBoxOfSoup[size_t(s)];
                    if (b < 0 || soupVisible[size_t(b)]) continue;
                    const auto& bx = scene.soupBoxes[size_t(b)];
                    soupVisible[size_t(b)] = !game::boxOutsidePlanes(pl.data(), int(pl.size()), &bx[0], &bx[3]);
                }
                for (const int mi : scene.cellStaticModels[size_t(v.cell)]) {
                    if (modelSeen[size_t(mi)] || staticLods[size_t(mi)] < 0) continue;
                    const StaticModelInstance& m = scene.staticModels[size_t(mi)];
                    modelSeen[size_t(mi)] = !game::boxOutsidePlanes(pl.data(), int(pl.size()), m.mins, m.maxs);
                }
            }
            for (const int mi : scene.outsideStaticModels) {
                const StaticModelInstance& m = scene.staticModels[size_t(mi)];
                modelSeen[size_t(mi)] = !game::boxOutsidePlanes(planes.data(), int(planes.size()), m.mins, m.maxs);
            }
            for (size_t i = 0; i < staticLods.size(); ++i)
                if (!modelSeen[i]) staticLods[i] = -1;
        } else if (!noCull) {
            for (size_t i = 0; i < scene.staticModels.size(); ++i) {
                const StaticModelInstance& m = scene.staticModels[i];
                if (staticLods[i] >= 0 && game::boxOutsidePlanes(planes.data(), int(planes.size()), m.mins, m.maxs)) staticLods[i] = -1;
            }
            for (size_t i = 0; i < scene.soupBoxes.size(); ++i) {
                const auto& b = scene.soupBoxes[i];
                soupVisible[i] = !game::boxOutsidePlanes(planes.data(), int(planes.size()), &b[0], &b[3]);
            }
        }
        for (size_t i = 0; i < staticLods.size(); ++i) cullStats.modelsVisible += staticLods[i] >= 0;
        for (const uint8_t v : soupVisible) cullStats.soupsVisible += v;
        auto pieceVisible = [&](const CullPiece& pc) {
            return pc.owner >= 0 ? staticLods[size_t(pc.owner)] == pc.lod : soupVisible[size_t(-pc.owner - 1)] != 0;
        };
        auto pieceBox = [&](const CullPiece& pc, const float*& mn, const float*& mx) {
            if (pc.owner >= 0) {
                mn = scene.staticModels[size_t(pc.owner)].mins;
                mx = scene.staticModels[size_t(pc.owner)].maxs;
            } else {
                mn = &scene.soupBoxes[size_t(-pc.owner - 1)][0];
                mx = &scene.soupBoxes[size_t(-pc.owner - 1)][3];
            }
        };
        culledIndices.clear();
        // Appends the batch's pieces that pass `keep` (in index order, adjacent ranges copied as one) and returns the batch with its range
        // in culledIndices.
        auto compact = [&](const Batch& src, auto&& keep) {
            Batch b = src;
            b.firstIndex = uint32_t(culledIndices.size());
            uint32_t runFirst = 0, runEnd = 0;
            bool run = false;
            auto flush = [&]() {
                if (run) culledIndices.insert(culledIndices.end(), scene.cpuIndices.begin() + runFirst, scene.cpuIndices.begin() + runEnd);
            };
            for (uint32_t k = 0; k < src.pieceCount; ++k) {
                const CullPiece& pc = scene.cullPieces[src.pieceFirst + k];
                if (!pieceVisible(pc) || !keep(pc)) continue;
                if (run && pc.firstIndex == runEnd) {
                    runEnd += pc.indexCount;
                    continue;
                }
                flush();
                runFirst = pc.firstIndex;
                runEnd = pc.firstIndex + pc.indexCount;
                run = true;
            }
            flush();
            b.indexCount = uint32_t(culledIndices.size()) - b.firstIndex;
            return b;
        };
        culledBatches.resize(scene.batches.size());
        for (size_t i = 0; i < scene.batches.size(); ++i) {
            if (scene.batches[i].pass == Pass::Sky) { // drawn by the sky pass from the static buffer
                culledBatches[i] = scene.batches[i];
                culledBatches[i].indexCount = 0;
                continue;
            }
            culledBatches[i] = compact(scene.batches[i], [](const CullPiece&) { return true; });
        }
        culledLightBatches.assign(dlights.size(), {});
        for (size_t li = 0; li < dlights.size(); ++li) {
            auto& out = culledLightBatches[li];
            out.resize(scene.batches.size());
            const DLight& dl = dlights[li];
            for (size_t i = 0; i < scene.batches.size(); ++i) {
                out[i] = scene.batches[i];
                out[i].indexCount = 0;
                if (!scene.batches[i].pointLit || culledBatches[i].indexCount == 0) continue;
                out[i] = compact(scene.batches[i], [&](const CullPiece& pc) {
                    if (noCull) return true;
                    const float *mn, *mx;
                    pieceBox(pc, mn, mx);
                    return game::lightTouchesBox(dl.pos, dl.radius, mn, mx);
                });
            }
        }
        const uint32_t n = uint32_t(culledIndices.size());
        if (n == 0) return;
        if (n > culledCapacity) {
            if (culledIndexBuf) SDL_ReleaseGPUBuffer(dev, culledIndexBuf);
            if (culledTransfer) SDL_ReleaseGPUTransferBuffer(dev, culledTransfer);
            culledCapacity = std::max(n, culledCapacity + culledCapacity / 2);
            SDL_GPUBufferCreateInfo bi{};
            bi.usage = SDL_GPU_BUFFERUSAGE_INDEX;
            bi.size = culledCapacity * 4;
            culledIndexBuf = SDL_CreateGPUBuffer(dev, &bi);
            SDL_GPUTransferBufferCreateInfo ti{};
            ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            ti.size = culledCapacity * 4;
            culledTransfer = SDL_CreateGPUTransferBuffer(dev, &ti);
            if (!culledIndexBuf || !culledTransfer) sdlFail("culled index buffer");
        }
        void* dst = SDL_MapGPUTransferBuffer(dev, culledTransfer, true);
        std::memcpy(dst, culledIndices.data(), size_t(n) * 4);
        SDL_UnmapGPUTransferBuffer(dev, culledTransfer);
        SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTransferBufferLocation src{culledTransfer, 0};
        const SDL_GPUBufferRegion region{culledIndexBuf, 0, n * 4};
        SDL_UploadToGPUBuffer(cp, &src, &region, true);
        SDL_EndGPUCopyPass(cp);
    }

    // Draws the frame; with r_gamma != 1 the whole frame (menus and HUD included, like the hardware ramp of the original) goes to an
    // offscreen texture first and a final full-screen pass applies the ramp (game/gammaramp.h, docs/spec/ui.md "Brightness").
    void draw(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, uint32_t w, uint32_t h, const Scene& scene, const Camera& cam,
              const std::vector<DrawItem>& items = {}, const std::vector<Quad2D>& overlay = {}, float blur = 0.0f) {
        metal::watchCommandBuffer(cmd, true); // the frame's GPU time: dynamic resolution's sample
        gpuErrorReport();
        if (enh.enabled && enh.ggx && enh.probes && !capturingProbes && probesFor != scene.serial && !scene.batches.empty()) {
            captureProbes(cmd, scene);
        }
        if (const char* dump = std::getenv("IW2_PROBE_DUMP"); dump && probeCount > 0 && drawnSerial == scene.serial) {
            static bool dumped = false;
            if (!dumped) dumped = true, dumpProbes(dump);
        }
        drawnSerial = scene.serial;
        const float g = game::clampGamma(gamma);
        const bool present = enh.enabled && edrOut; // the EDR frame goes through fs_enh_present (an SDR image for a capture)
        if (g == 1.0f && !present) return drawFrame(cmd, target, w, h, scene, cam, items, overlay, blur);
        if (!gammaTex || gammaW != w || gammaH != h) {
            if (gammaTex) SDL_ReleaseGPUTexture(dev, gammaTex);
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D;
            info.format = colorFormat;
            info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            info.width = w;
            info.height = h;
            info.layer_count_or_depth = 1;
            info.num_levels = 1;
            gammaTex = SDL_CreateGPUTexture(dev, &info);
            if (!gammaTex) sdlFail("gamma texture");
            gammaW = w;
            gammaH = h;
        }
        drawFrame(cmd, gammaTex, w, h, scene, cam, items, overlay, blur);
        SDL_GPUColorTargetInfo c{};
        c.texture = target;
        c.load_op = SDL_GPU_LOADOP_DONT_CARE;
        c.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* p = SDL_BeginGPURenderPass(cmd, &c, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(p, present ? (captureMode ? enhPresentSdrPipe : enhPresentPipe) : gammaPipe);
        SDL_GPUTextureSamplerBinding tb{gammaTex, clampSampler};
        SDL_BindGPUFragmentSamplers(p, 0, &tb, 1);
        const float u[4] = {g, 1.0f / g, present && !captureMode ? 1.0f : 0.0f, 0};
        SDL_PushGPUFragmentUniformData(cmd, 0, u, sizeof(u));
        SDL_DrawGPUPrimitives(p, 3, 1, 0, 0);
        SDL_EndGPURenderPass(p);
    }

    // The 3D output below the window size (docs/render-enhanced.md "3D output scale"): the composite writes this image, and a last
    // pass stretches it to the window and draws the HUD there at the window's own resolution.
    SDL_GPUTexture* out3dTex = nullptr;
    SDL_GPUTexture* hudDepth = nullptr;
    uint32_t out3dW = 0, out3dH = 0, hudDepthW = 0, hudDepthH = 0, out3dLoggedW = 0, out3dLoggedH = 0;
    SDL_GPUTexture* ensureOut3d(uint32_t w, uint32_t h) {
        if (!out3dTex || out3dW != w || out3dH != h) {
            if (out3dTex) SDL_ReleaseGPUTexture(dev, out3dTex);
            SDL_GPUTextureCreateInfo info{};
            info.type = SDL_GPU_TEXTURETYPE_2D, info.format = colorFormat;
            info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            info.width = w, info.height = h, info.layer_count_or_depth = 1, info.num_levels = 1;
            out3dTex = SDL_CreateGPUTexture(dev, &info);
            if (!out3dTex) sdlFail("3D output texture");
            out3dW = w, out3dH = h;
        }
        return out3dTex;
    }
    SDL_GPUTexture* ensureHudDepth(uint32_t w, uint32_t h) {
        if (!hudDepth || hudDepthW != w || hudDepthH != h) {
            if (hudDepth) SDL_ReleaseGPUTexture(dev, hudDepth);
            SDL_GPUTextureCreateInfo di{};
            di.type = SDL_GPU_TEXTURETYPE_2D, di.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
            di.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
            di.width = w, di.height = h, di.layer_count_or_depth = 1, di.num_levels = 1;
            hudDepth = SDL_CreateGPUTexture(dev, &di);
            if (!hudDepth) sdlFail("HUD depth");
            hudDepthW = w, hudDepthH = h;
        }
        return hudDepth;
    }

    void drawFrame(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* windowTarget, uint32_t tw, uint32_t th, const Scene& scene, const Camera& camIn,
                   const std::vector<DrawItem>& items, const std::vector<Quad2D>& overlay, float blur) {
        // 3D output scale (docs/render-enhanced.md "3D output scale"): w x h is the 3D output, tw x th the window (the target); every
        // 3D pass up to the composite runs at w x h into its own image, the HUD is drawn at tw x th after the stretch.
        const auto osz = game::renderSize(tw, th, game::effectiveOutputScale(enh.outputScale, enh.enabled, capturingProbes));
        const uint32_t w = osz[0], h = osz[1];
        const bool lowOut = w != tw || h != th;
        SDL_GPUTexture* const target = lowOut ? ensureOut3d(w, h) : windowTarget;
        if (lowOut && (w != out3dLoggedW || h != out3dLoggedH))
            out3dLoggedW = w, out3dLoggedH = h, std::printf("3D output %ux%u of %ux%u\n", w, h, tw, th);
        // Enhanced TAA (docs/render-enhanced.md "Temporal anti-aliasing"): every scene pass of the frame uses the jittered camera.
        Camera cam = camIn;
        const bool taaOn = enh.enabled && enh.taa;
        // Stage 5 render scale (docs/render-enhanced.md): with MetalFX upscaling the scene passes run at rw x rh and MetalFX
        // writes the output size; everything after the resolve (post, HUD) stays at w x h.
        const bool mfxScaling = metalFxNow() && !capturingProbes;
        dynResFrame = taaOn && dynResWanted() && !capturingProbes; // dynamic resolution: the render scale moves under the upper bound
        dynMaxScale = game::effectiveRenderScale(enh.renderScale, mfxScaling);
        if (dynResFrame) {
            const auto m = game::renderSize(w, h, dynMaxScale);
            dynMaxW = m[0], dynMaxH = m[1];
        }
        const float rscale = taaOn ? (dynResFrame ? dynResScale(dynMaxScale) : dynMaxScale) : 1.0f;
        const auto rsz = game::renderSize(w, h, rscale);
        const uint32_t rw = rsz[0], rh = rsz[1];
        const bool scaled = rw != w || rh != h;
        outW = w, outH = h, renderScaleNow = float(rw) / float(w);
        const bool rtNow = metalCaps.rayTracing && !gpuHold && !capturingProbes; // the GPU guard holds the ray tracing after a GPU error
        rtReflNow = enh.enabled && enh.rtReflections && rtNow;
        rtShadowNow = enh.enabled && (enh.rtShadows || enh.rtContactAO || (enh.rtLightShadows && enh.lightShadows && !dlights.empty())) && rtNow;
        rtLightsReady = false;
        rtGINow = enh.enabled && enh.rtGI && rtNow && taaOn; // (everywhere else the ultra preset is the high one)
        giReady = false;
        ++frameCounter;
        frameItems = &items;
        if (taaOn) {
            const auto j = game::taaJitter(taaFrame, int(rw), int(rh), game::taaJitterPhases(rscale));
            cam.jitterX = j[0], cam.jitterY = j[1];
        }
        ensureDepth(rw, rh);
        if (const char* dt = std::getenv("IW2_DLIGHT_TEST")) { // debug: one white dynamic light dist units ahead, 40 up, of radius r
            float d = 120.0f, r = 300.0f;
            std::sscanf(dt, "%f,%f", &d, &r);
            const Vec3 at = camIn.pos + camIn.forward() * d + Vec3{0, 0, 40};
            if (dlights.empty() || dlights.back().radius != r) dlights.push_back({{at.x, at.y, at.z}, r, {1.0f, 0.9f, 0.7f}});
        }
        cullWorld(cmd, scene, cam, cam.viewProj(float(w) / float(h)));
        if (enh.enabled) enhPrepare(cmd, scene, cam, items, rw, rh);
        {   // gameTime for every vs_main / vs_dlight draw of this command buffer (vertex uniform slot 1)
            const assets::GameTimeConst g = assets::gameTimeConst(renderTimeMs);
            const float gt[8] = {g.x, g.y, g.z, g.w, assets::staticFlagBends(fog.active) ? 0.0f : 1.0f, 0, 0, 0}; // + rigid: static flags with fog
            SDL_PushGPUVertexUniformData(cmd, 1, gt, sizeof(gt));
        }
        // Blur post effect: only when the composed radius is > 0 (gate in gfx 0x10030ed0); the scene goes to an offscreen
        // texture, then composite pass: scene, blurred quarter copy with alpha min(R / F, 1), then the HUD (not blurred).
        const float blurA = game::blurAlpha(blur, float(h));
        // r_glow (default 1, gfx 0x1000b7b8); IW2_NO_GLOW=1 disables the chain.
        static const bool noGlow = std::getenv("IW2_NO_GLOW") != nullptr;
        const bool glowOn = !noGlow; // enhanced: the original glow stays (art direction); the enhanced bloom adds light above 1
        const bool post = blurA > 0.0f || glowOn || ghostActive || sceneSamples > 1 || enh.enabled; // the resolve target is sceneTex
        if (post) {
            ensureBlurTargets(w, h);
            if (scaled) ensureScaledTargets(rw, rh); // the scene passes' own targets at the render size
            GpuVertex bv[12]{};
            // quad 0: scene, 1: blur, 2: shock ghost (previous composed frame); alpha = min(0.01^(elapsed/blend), 0.99) (gfx 0x10031160)
            const float ghostA = ghostBlendMs > 0.0f && ghostElapsedMs >= 0.0f && ghostElapsedMs < ghostBlendMs
                                     ? std::min(std::pow(0.01f, ghostElapsedMs / ghostBlendMs), 0.99f) : 0.0f;
            for (int q = 0; q < 3; ++q)
                for (int k = 0; k < 4; ++k) {
                    GpuVertex& g = bv[q * 4 + k];
                    const float xs[4] = {-1, 1, 1, -1}, ys[4] = {1, 1, -1, -1}, us[4] = {0, 1, 1, 0}, vs[4] = {0, 0, 1, 1};
                    g.pos[0] = xs[k];
                    g.pos[1] = ys[k];
                    g.normal[2] = 1;
                    std::memset(g.color, 255, 3);
                    g.color[3] = q == 0 ? 255 : q == 2 ? uint8_t(std::lround(ghostA * 255.0f)) : uint8_t(std::lround(game::blurAlpha(blur, float(h)) * 255.0f));
                    g.uv[0] = us[k];
                    g.uv[1] = vs[k];
                }
            Uploader up(dev, false);
            up.buffer(blurVerts, bv, sizeof(bv));
        }
        // HUD quads go to their own buffers before the render pass (alpha-blended, no lighting, at the near plane).
        const size_t nq = std::min<size_t>(overlay.size(), kMaxQuads);
        if (nq) {
            if (!overlayVerts) {
                SDL_GPUBufferCreateInfo vb{};
                vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
                vb.size = uint32_t(kMaxQuads * 4 * sizeof(GpuVertex));
                overlayVerts = SDL_CreateGPUBuffer(dev, &vb);
                SDL_GPUBufferCreateInfo ib{};
                ib.usage = SDL_GPU_BUFFERUSAGE_INDEX;
                ib.size = kMaxQuads * 6 * 4;
                overlayIndices = SDL_CreateGPUBuffer(dev, &ib);
                std::vector<uint32_t> idx;
                for (uint32_t q = 0; q < kMaxQuads; ++q)
                    for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u}) idx.push_back(q * 4 + k);
                Uploader up(dev);
                up.buffer(overlayIndices, idx.data(), uint32_t(idx.size() * 4));
            }
            std::vector<GpuVertex> verts;
            verts.reserve(nq * 4);
            for (size_t i = 0; i < nq; ++i) {
                const Quad2D& q = overlay[i];
                float xs[4] = {q.x0, q.x1, q.x1, q.x0}, ys[4] = {q.y0, q.y0, q.y1, q.y1};
                if (q.free)
                    for (int k = 0; k < 4; ++k) { xs[k] = q.qx[k]; ys[k] = q.qy[k]; }
                if (q.rotDeg != 0) { // rotate the corners about the box (or free-corner) centre, clockwise on screen (y down)
                    const float cx = (xs[0] + xs[2]) * 0.5f, cy = (ys[0] + ys[2]) * 0.5f;
                    const float a = q.rotDeg * 0.0174532925f, ca = std::cos(a), sa = std::sin(a);
                    for (int k = 0; k < 4; ++k) {
                        const float dx = xs[k] - cx, dy = ys[k] - cy;
                        xs[k] = cx + dx * ca - dy * sa;
                        ys[k] = cy + dx * sa + dy * ca;
                    }
                }
                const float s4[4] = {q.s0, q.s1, q.s1, q.s0}, t4[4] = {q.t0, q.t0, q.t1, q.t1};
                // 0x4b0310: the corner the image's corner i lands on is i + rot (TL, TR, BR, BL order).
                float ss[4], ts[4];
                for (int k = 0; k < 4; ++k) {
                    ss[(k + q.rot) & 3] = s4[k];
                    ts[(k + q.rot) & 3] = t4[k];
                }
                for (int k = 0; k < 4; ++k) {
                    GpuVertex g{};
                    g.pos[0] = xs[k] / float(tw) * 2.0f - 1.0f;
                    g.pos[1] = 1.0f - ys[k] / float(th) * 2.0f;
                    g.pos[2] = 0.0f;
                    g.normal[2] = 1;
                    std::memcpy(g.color, q.rgba, 4);
                    g.uv[0] = ss[k];
                    g.uv[1] = ts[k];
                    verts.push_back(g);
                }
            }
            Uploader up(dev, false);
            up.buffer(overlayVerts, verts.data(), uint32_t(verts.size() * sizeof(GpuVertex)));
        }
        SDL_GPUColorTargetInfo color{};
        color.texture = post ? sceneTex : target;
        // Frame clear (0x10024d70): the current fog colour, black without fog (docs/spec/render-hints.md "World and static model culling").
        color.clear_color = {fog.active ? fog.color[0] : 0.0f, fog.active ? fog.color[1] : 0.0f, fog.active ? fog.color[2] : 0.0f, post ? 0.0f : 1.0f};
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        if (sceneSamples > 1) {
            color.resolve_texture = sceneTex;
            color.texture = msaaColor;
        }
        // Effects that read the post-sun scene copy or $floatz (distortion, zfeather). The copy needs the scene in an offscreen
        // target (post) and is made only when the scene viewport is the whole window (0x10025ce5 flag; always here).
        // IW2_NO_POSTSUN=1 disables the copy and the float-z pass (distortion then skipped, zfeather drawn unfeathered).
        static const bool noPostSun = std::getenv("IW2_NO_POSTSUN") != nullptr;
        bool postSunWanted = false;
        if (post && !noPostSun)
            for (const DrawItem& it : items)
                if (it.model)
                    for (const Batch& b : it.model->batches) postSunWanted = postSunWanted || b.fxKind != 0;
        if (post && !noPostSun && enh.enabled && (enh.motionDebug || enh.ao || enh.contactShadows || enh.taa || rtShadowNow)) postSunWanted = true; // read $floatz
        bool postSunReady = false;
        if (postSunWanted && scene.outdoor.valid() && outdoorFor != &scene.outdoor) {
            if (outdoorTex) SDL_ReleaseGPUTexture(dev, outdoorTex);
            outdoorTex = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8_UNORM, 512, 512, 1);
            Uploader oup(dev, false);
            oup.texture(outdoorTex, 0, 0, 512, 512, scene.outdoor.image().data(), uint32_t(scene.outdoor.image().size()));
            outdoorFor = &scene.outdoor;
        }
        // The scene pass is interrupted before the blended passes for the post-sun copy (also read by glow_setup) and resumed with
        // LOAD, so its first part must keep the colour samples and the depth (assets::scenePassStores, docs/spec/material.md
        // "Multisampling"); a resolve-only / DONT_CARE store left the resumed pass reading undefined sample memory.
        const bool resumedPass = postSunWanted || glowOn;
        const assets::ScenePassStores stores = assets::scenePassStores(sceneSamples, resumedPass);
        color.store_op = sdlStoreOp(stores.color);
        SDL_GPUDepthStencilTargetInfo ds{};
        ds.texture = sceneSamples > 1 ? msaaDepth : depth;
        ds.clear_depth = 1.0f;
        ds.load_op = SDL_GPU_LOADOP_CLEAR;
        ds.store_op = sdlStoreOp(stores.depth);
        ds.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        ds.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        struct VU { Mat4 vp; float eye[4]; Mat4 model; } vu{cam.viewProj(float(w) / float(h)), {cam.pos.x, cam.pos.y, cam.pos.z, 0}, kIdentity};
        if (postSunWanted) {
            // $floatz build pass (0x10024ee0, first thing in the scene builder): render target 6 ($floatz, R32F), depth and stencil
            // cleared (0x10024e90: z 1.0), then the draw list of technique type 2 "build floatz". Only the *_replace /
            // *_alphatest technique sets (phong, ambient, unlit, default) have that technique (build_floatz / build_floatz_atest(_scroll)):
            // Pass::Opaque / Pass::AlphaTest batches here; sky.techset uses build_floatz_clear (262144 · 2 · 1.732 everywhere),
            // which the clear colour reproduces. Blended, effect and water surfaces are not in it.
            const float kMaxExtent = 262144.0f * 2.0f * 1.732f;
            SDL_GPUColorTargetInfo fz{};
            fz.texture = floatzTex;
            fz.clear_color = {kMaxExtent, kMaxExtent, kMaxExtent, kMaxExtent};
            fz.load_op = SDL_GPU_LOADOP_CLEAR;
            fz.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPUDepthStencilTargetInfo fds = ds;
            fds.store_op = SDL_GPU_STOREOP_DONT_CARE;
            fds.texture = depth; // $floatz is single-sampled
            velocityFromFloatz = false;
            if (taaOn) enhFloatzVelocity(cmd, fz, fds, scene, cam, camIn, items, rw, rh); // enhanced TAA: $floatz + motion vectors
            else {
            SDL_GPURenderPass* fp = SDL_BeginGPURenderPass(cmd, &fz, 1, &fds);
            stats.phase = 1;
            auto drawFz = [&](const Batch& b, VU u) {
                if (b.pass != Pass::Opaque && b.pass != Pass::AlphaTest) return;
                SDL_BindGPUGraphicsPipeline(fp, floatzPipes[std::clamp(int(b.polygonOffset), 0, 2)][std::clamp(b.cull, 0, 2)]);
                u.eye[3] = float(b.polygonOffset) * kPolygonOffsetBias / 65536.0f;
                SDL_PushGPUVertexUniformData(cmd, 0, &u, sizeof(u));
                SDL_GPUTextureSamplerBinding tb{scene.textures[size_t(b.texture)], matSampler(b.colorState)};
                SDL_BindGPUFragmentSamplers(fp, 0, &tb, 1);
                const struct { float p[4]; } fzu{{b.pass == Pass::AlphaTest ? 1.0f : 0.0f, 0.0f, 0, 0}};
                SDL_PushGPUFragmentUniformData(cmd, 0, &fzu, sizeof(fzu));
                drawIndexed(fp, b.indexCount, 1, b.firstIndex, 0, 0);
            };
            SDL_GPUBufferBinding fvb{scene.vertices, 0};
            SDL_BindGPUVertexBuffers(fp, 0, &fvb, 1);
            if (culledIndexBuf) { // the static world after the cull (cullWorld)
                SDL_GPUBufferBinding cib{culledIndexBuf, 0};
                SDL_BindGPUIndexBuffer(fp, &cib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                // r_depthPrepassModels (dvar 0x101ce750, default 0): the build floatz walk gets no technique for static models
                // (0x1002f730; docs/spec/material.md "Model lighting techniques"), so their batches (lightmap -2) stay out of $floatz.
                // (Enhanced keeps them: its AO and motion vectors read $floatz; docs/render-enhanced.md.)
                for (const Batch& b : culledBatches)
                    if (b.indexCount && (enh.enabled || b.lightmap != -2 ||
                                         assets::litTechniqueSlot(assets::kTechBuildFloatz, 31, assets::kStaticModelEntity, 2) >= 0))
                        drawFz(b, vu);
            }
            SDL_GPUBufferBinding fib{scene.indices, 0};
            SDL_BindGPUIndexBuffer(fp, &fib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            for (const DrawItem& it : items) {
                if (!it.worldBatches) continue;
                VU u = vu;
                u.model = it.transform;
                for (const Batch& b : *it.worldBatches) drawFz(b, u);
            }
            for (const DrawItem& it : items) {
                if (!it.model) continue;
                // r_depthPrepassModels 0: a model record (type <= 2) without render flag 0x100 gets no build floatz technique (0x1002f730), so
                // only setshadowhint "receiver" models are in $floatz; the view model is not (enhanced keeps every model: its AO and motion
                // vectors read $floatz).
                if (!enh.enabled && assets::litTechniqueSlot(assets::kTechBuildFloatz, 31, int(&it - items.data()), 0, it.shadowReceiver ? 0x100 : 0) < 0)
                    continue;
                const SDL_GPUViewport fzRange{0, 0, float(rw), float(rh), 0.0f, it.depthMax};
                SDL_SetGPUViewport(fp, &fzRange);
                SDL_GPUBufferBinding mvb{it.model->vertices, it.model->vertexOffset};
                SDL_BindGPUVertexBuffers(fp, 0, &mvb, 1);
                SDL_GPUBufferBinding mib{it.model->indices, 0};
                SDL_BindGPUIndexBuffer(fp, &mib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                VU u = vu;
                u.model = it.transform;
                if (it.depthMax < 1.0f) u.vp = cam.viewProj(float(w) / float(h), it.zNear, true);
                for (const Batch& b : it.model->batches) drawFz(b, u);
            }
            SDL_EndGPURenderPass(fp);
            stats.phase = 0;
            }
            if (enh.enabled) frameDepth = floatzTex; // screen-space reflections read it
            if (enh.enabled && (enh.ao || enh.contactShadows || rtShadowNow || rtGINow)) enhAO(cmd, rw, rh, cam, scene);
        }
        prepareSceneRT(cmd, scene, items); // stage 5: the frame's ray query scene, before the scene passes
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, &ds);
        bindSceneRT(cmd, pass);

        // World surface groups: the static world, then each visible brush model at its entity transform (same shaders,
        // lightmaps and buffers).
        // The static world is drawn from the culled index buffer (cullWorld), brush models from the static one.
        struct WorldGroup { const std::vector<Batch>* batches; Mat4 model; SDL_GPUBuffer* indices; };
        std::vector<WorldGroup> worldGroups{{&culledBatches, kIdentity, culledIndexBuf}};
        for (const DrawItem& it : items)
            if (it.worldBatches) worldGroups.push_back({it.worldBatches, it.transform, scene.indices});
        // Binds the pass pipeline for a batch's polygon offset level; w of eye carries the constant depth bias.
        // lib/shade.hlsl USE_DETAIL: texture slot 3 + detailScale in FragmentUniforms.scroll.yzw (white texture when absent).
        auto detailBinding = [&](int d) {
            return d >= 0 ? SDL_GPUTextureSamplerBinding{scene.textures[size_t(scene.details[size_t(d)].tex)], matSampler(scene.details[size_t(d)].state)}
                          : SDL_GPUTextureSamplerBinding{scene.textures[0], repeatSampler};
        };
        auto detailUniforms = [&](FragmentUniforms& fu, int d) {
            static const bool noDetail = std::getenv("IW2_NO_DETAIL") != nullptr;
            if (d < 0 || noDetail) return;
            fu.scroll[1] = 1.0f;
            fu.scroll[2] = scene.details[size_t(d)].scale[0];
            fu.scroll[3] = scene.details[size_t(d)].scale[1];
        };
        auto bindOffset = [&](Pass p, int level, int cull, VU u, float tieBias = 0.0f, bool rayQueries = false) {
            SDL_BindGPUGraphicsPipeline(pass, rayQueries && statePipelinesRT[int(p)][level][cull] ? statePipelinesRT[int(p)][level][cull]
                                                                                                    : statePipelines[int(p)][level][cull]);
            u.eye[3] = float(level) * kPolygonOffsetBias / 65536.0f + tieBias;
            SDL_PushGPUVertexUniformData(cmd, 0, &u, sizeof(u));
        };
        SDL_PushGPUVertexUniformData(cmd, 0, &vu, sizeof(vu));
        SDL_GPUBufferBinding vb{scene.vertices, 0};
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        SDL_GPUBufferBinding ib{scene.indices, 0};
        SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);

        if (scene.sky) {
            SDL_BindGPUGraphicsPipeline(pass, skyPipeline);
            SDL_GPUTextureSamplerBinding sb{scene.sky, clampSampler};
            SDL_BindGPUFragmentSamplers(pass, 0, &sb, 1);
            for (const Batch& b : scene.batches)
                if (b.pass == Pass::Sky) drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
        }
        // One l_point draw of a world batch (the DLL collects the touched surfaces per light, 0x10014fe0).
        auto drawDlightBatch = [&](const DLight& dl, const Batch& b, const Mat4& model) {
            const bool pointWritesDepth = b.pass == Pass::Opaque || b.pass == Pass::AlphaTest;
            static const float ramp[16] = {255, 255, 244, 223, 202, 181, 159, 138, 117, 96, 74, 53, 32, 11, 0, 0}; // images/falloff_linear.iwi
            static const bool depthProbe = std::getenv("IW2_DEPTH_PROBE") != nullptr;
            SDL_BindGPUGraphicsPipeline(pass, dlightPipelines[b.polygonOffset][b.cull]);
            VU du = vu;
            du.model = model;
            du.eye[3] = float(b.polygonOffset) * kPolygonOffsetBias / 65536.0f + assets::layerTieBias(pointWritesDepth);
            SDL_PushGPUVertexUniformData(cmd, 0, &du, sizeof(du));
            const bool hasNormalMap = b.pointNormalTex >= 0;
            const SDL_GPUTextureSamplerBinding tb[3] = {{scene.textures[size_t(b.texture)], matSampler(b.colorState)},
                                                        {scene.textures[size_t(hasNormalMap ? b.pointNormalTex : b.texture)], matSampler(b.pointNormalState)},
                                                        detailBinding(b.detail)};
            SDL_BindGPUFragmentSamplers(pass, 0, tb, 3);
            struct DU { float light[4], color[4], params[4], eye[4], ramp[16], detail[4], ls[8]; } fu{}; // ls: enhanced only
            enhBindLight(pass, size_t(&dl - dlights.data()), fu.ls);
            if (b.detail >= 0) fu.detail[0] = scene.details[size_t(b.detail)].scale[0], fu.detail[1] = scene.details[size_t(b.detail)].scale[1], fu.detail[2] = 1.0f;
            std::memcpy(fu.light, dl.pos, 12);
            fu.light[3] = dl.radius;
            std::memcpy(fu.color, dl.rgb, 12);
            fu.params[0] = float(int(b.alphaFunc));
            fu.params[1] = depthProbe ? 1.0f : 0.0f;
            fu.params[2] = b.pointBlend ? 1.0f : 0.0f;
            fu.params[3] = hasNormalMap ? 1.0f : 0.0f;
            fu.eye[0] = cam.pos.x, fu.eye[1] = cam.pos.y, fu.eye[2] = cam.pos.z;
            for (int k = 0; k < 16; ++k) fu.ramp[k] = ramp[k] / 255.0f;
            SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
            drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
        };
        // The scene draw list (1.3 renderer key writer 0x100247d0, sort 0x10024900): world, brush-model, static and dynamic surfaces in one order.
        // Effect sprites and clouds stay after it (type-2 records sort after every other record).
        // worldIndex: the Scene::batches index of a static world batch (its per-light ranges in culledLightBatches), else -1.
        struct ListRef { const Batch* batch; const Mat4* model; const DrawItem* item; assets::SurfaceKey key; SDL_GPUBuffer* indices; int worldIndex; };
        std::vector<ListRef> drawList;
        for (size_t g = 0; g < worldGroups.size(); ++g)
            for (size_t bi = 0; bi < worldGroups[g].batches->size(); ++bi) {
                const Batch& b = (*worldGroups[g].batches)[bi];
                if (b.pass == Pass::Sky || b.pass == Pass::Skip || b.pass == Pass::Objective || b.indexCount == 0) continue;
                const int entity = g ? int(g) : b.lightmap == -2 ? assets::kStaticModelEntity : assets::kWorldEntity;
                drawList.push_back({&b, &worldGroups[g].model, nullptr, {b.sort, b.materialOrder, b.lightmap >= 0 ? b.lightmap : 31, entity},
                                    worldGroups[g].indices, g ? -1 : int(bi)});
            }
        for (size_t n = 0; n < items.size(); ++n) {
            if (!items[n].model || items[n].effects) continue;
            for (const Batch& b : items[n].model->batches)
                if (b.fxKind == 0 && b.pass != Pass::Objective && b.pass != Pass::Skip && b.pass != Pass::Sky)
                    drawList.push_back({&b, &items[n].transform, &items[n], {b.sort, b.materialOrder, 31, int(n)}, nullptr, -1});
        }
        std::stable_sort(drawList.begin(), drawList.end(), [](const ListRef& x, const ListRef& y) { return assets::surfaceDrawsBefore(x.key, y.key); });
        int stream = -1; // what the world buffers are bound as: 0 single vertex stream, 1 with the tangent frame, -1 not bound
        SDL_GPUBuffer* streamIndices = nullptr; // the index buffer bound with them (static or culled)
        auto bindStream = [&](int want, SDL_GPUBuffer* indexBuf) {
            if (stream == want && streamIndices == indexBuf) return;
            if (want) {
                SDL_GPUBufferBinding tvb[2] = {{scene.vertices, 0}, {scene.tbn, 0}};
                SDL_BindGPUVertexBuffers(pass, 0, tvb, 2);
            } else SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
            const SDL_GPUBufferBinding sib{indexBuf, 0};
            SDL_BindGPUIndexBuffer(pass, &sib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            stream = want;
            streamIndices = indexBuf;
        };
        auto bindItem = [&](const DrawItem& it) {
            SDL_GPUBufferBinding mvb{it.model->vertices, it.model->vertexOffset};
            SDL_BindGPUVertexBuffers(pass, 0, &mvb, 1);
            SDL_GPUBufferBinding mib{it.model->indices, 0};
            SDL_BindGPUIndexBuffer(pass, &mib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            stream = -1;
            if (it.depthMax < 1.0f) {
                const SDL_GPUViewport vpDepth{0, 0, float(rw), float(rh), 0.0f, it.depthMax};
                SDL_SetGPUViewport(pass, &vpDepth);
            }
        };
        auto unbindItem = [&](const DrawItem& it) {
            if (it.depthMax < 1.0f) {
                const SDL_GPUViewport vpFull{0, 0, float(rw), float(rh), 0.0f, 1.0f};
                SDL_SetGPUViewport(pass, &vpFull);
            }
        };
        auto itemVu = [&](const DrawItem& it) {
            VU mu = vu;
            mu.model = it.transform;
            if (it.depthMax < 1.0f) applyViewModelSpace(mu, cam, it, float(w) / float(h));
            return mu;
        };
        auto drawItemBatch = [&](const DrawItem& it, const Batch& b) {
            const Pass p = b.pass;
            // An xmodel entity's lit surface without a lightmap takes the light-probe technique (docs/spec/material.md "Model lighting
            // techniques"); for phong_* sets that is lprobe*. IW2_NO_LPROBE=1 (debug) draws it with the per-vertex fs_main path instead.
            static const bool noLprobe = std::getenv("IW2_NO_LPROBE") != nullptr;
            const int itemEntity = int(&it - items.data());
            if (b.probeLit && !noLprobe && scene.specularity &&
                assets::litTechniqueSlot(assets::kTechLightmap, b.lightmap >= 0 ? b.lightmap : 31, itemEntity, 0) == assets::kTechLightProbe) {
                bindItem(it);
                SDL_BindGPUGraphicsPipeline(pass, probePipelines[int(p)][b.polygonOffset][b.cull]);
                struct PVU { VU base; float sun[4]; } pvu{itemVu(it), {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, 0}};
                pvu.base.eye[3] = float(b.polygonOffset) * kPolygonOffsetBias / 65536.0f;
                SDL_PushGPUVertexUniformData(cmd, 0, &pvu, sizeof(pvu));
                const bool hasNormal = b.pointNormalTex >= 0, hasSpec = b.specTex >= 0;
                const SDL_GPUTextureSamplerBinding tex[5] = {
                    {scene.textures[size_t(b.texture)], matSampler(b.colorState)},
                    {scene.textures[size_t(hasNormal ? b.pointNormalTex : b.texture)], matSampler(b.pointNormalState)},
                    {scene.textures[size_t(hasSpec ? b.specTex : b.texture)], matSampler(b.specState)},
                    {scene.specularity, clampSampler},
                    detailBinding(b.detail)};
                SDL_BindGPUFragmentSamplers(pass, 0, tex, 5);
                enhBind(pass, cmd, 5, &it, items, enhScreenMode(p));
                FragmentUniforms fu = {
                    {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, it.hasProbe ? 1.0f : 0.0f},
                    {scene.sunColor.x, scene.sunColor.y, scene.sunColor.z, specColorScaleDvar()},
                    {b.detail >= 0 ? scene.details[size_t(b.detail)].scale[0] : 0.0f, b.detail >= 0 ? scene.details[size_t(b.detail)].scale[1] : 0.0f,
                     b.detail >= 0 && !std::getenv("IW2_NO_DETAIL") ? 1.0f : 0.0f, 0.0f},
                    {alphaParam(b, p), hasSpec ? 1.0f : 0.0f, hasNormal ? 1.0f : 0.0f, fullbright ? 1.0f : 0.0f},
                    {it.ambient[0], it.ambient[1], it.ambient[2], it.sunVisibility},
                    {b.scroll ? it.scrollV : 0.0f, 0, 0, 0}};
                std::memcpy(fu.probe, it.probe, sizeof(fu.probe));
                if (p != Pass::Multiply) applyFog(fu, p);
                SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
                drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
                unbindItem(it);
                return;
            }
            bindItem(it);
            bindOffset(p, b.polygonOffset, b.cull, itemVu(it));
            const Lightmap& elm = b.lightmap >= 0 ? scene.lightmaps[size_t(b.lightmap)] : scene.dummyLightmap;
            SDL_GPUTextureSamplerBinding tex[4] = {
                {scene.textures[size_t(b.texture)], matSampler(b.colorState)}, {elm.coeffs, clampSampler}, {elm.sun, clampSampler}, detailBinding(b.detail)};
            SDL_BindGPUFragmentSamplers(pass, 0, tex, 4);
            enhBind(pass, cmd, 4, &it, items, enhScreenMode(p));
            FragmentUniforms fu = {
                {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, it.hasProbe ? 1.0f : 0.0f},
                {scene.sunColor.x, scene.sunColor.y, scene.sunColor.z, 0},
                {lmWeights[0], lmWeights[1], lmWeights[2], lmWeights[3]},
                {alphaParam(b, p), b.lightmap >= 0 ? 1.0f : 3.0f, lmScale, fullbright ? 1.0f : 0.0f},
                {it.ambient[0], it.ambient[1], it.ambient[2], it.sunVisibility},
                {b.scroll ? it.scrollV : 0.0f, 0, 0, 0}};
            std::memcpy(fu.probe, it.probe, sizeof(fu.probe));
            detailUniforms(fu, b.detail);
            if (p != Pass::Multiply) applyFog(fu, p); // additive: black fog colour (render-hints.md); the multiply fix-up pass is world-only
            SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
            drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
            unbindItem(it);
        };
        auto drawItemDlight = [&](const DLight& dl, const DrawItem& it, const Batch& b) {
            static const float ramp[16] = {255, 255, 244, 223, 202, 181, 159, 138, 117, 96, 74, 53, 32, 11, 0, 0}; // images/falloff_linear.iwi
            static const bool depthProbe = std::getenv("IW2_DEPTH_PROBE") != nullptr;
            bindItem(it);
            SDL_BindGPUGraphicsPipeline(pass, dlightPipelines[b.polygonOffset][b.cull]);
            VU mu = itemVu(it);
            mu.eye[3] = float(b.polygonOffset) * kPolygonOffsetBias / 65536.0f;
            SDL_PushGPUVertexUniformData(cmd, 0, &mu, sizeof(mu));
            const bool hasNormalMap = b.pointNormalTex >= 0;
            const SDL_GPUTextureSamplerBinding tb[3] = {{scene.textures[size_t(b.texture)], matSampler(b.colorState)},
                                                        {scene.textures[size_t(hasNormalMap ? b.pointNormalTex : b.texture)], matSampler(b.pointNormalState)},
                                                        detailBinding(b.detail)};
            SDL_BindGPUFragmentSamplers(pass, 0, tb, 3);
            struct DU { float light[4], color[4], params[4], eye[4], ramp[16], detail[4], ls[8]; } fu{}; // ls: enhanced only
            enhBindLight(pass, size_t(&dl - dlights.data()), fu.ls);
            if (b.detail >= 0) fu.detail[0] = scene.details[size_t(b.detail)].scale[0], fu.detail[1] = scene.details[size_t(b.detail)].scale[1], fu.detail[2] = 1.0f;
            std::memcpy(fu.light, dl.pos, 12);
            fu.light[3] = dl.radius;
            std::memcpy(fu.color, dl.rgb, 12);
            fu.params[0] = float(int(b.alphaFunc));
            fu.params[1] = depthProbe ? 1.0f : 0.0f;
            fu.params[2] = b.pointBlend ? 1.0f : 0.0f;
            fu.params[3] = hasNormalMap ? 1.0f : 0.0f;
            fu.eye[0] = cam.pos.x, fu.eye[1] = cam.pos.y, fu.eye[2] = cam.pos.z;
            if (it.depthMax < 1.0f) { // camera-relative item (applyViewModelSpace): the light moves with the eye
                fu.light[0] -= cam.pos.x, fu.light[1] -= cam.pos.y, fu.light[2] -= cam.pos.z;
                fu.eye[0] = fu.eye[1] = fu.eye[2] = 0.0f;
            }
            for (int k = 0; k < 16; ++k) fu.ramp[k] = ramp[k] / 255.0f;
            SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
            drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
            unbindItem(it);
        };
        auto drawWater = [&](const Batch& b, const Mat4& model, SDL_GPUBuffer* indexBuf) {
            const WaterMat& wm = scene.waters[size_t(b.texture)];
            if (!wm.cube || !wm.normalMap) return;
            bindStream(0, indexBuf);
            SDL_BindGPUGraphicsPipeline(pass, (rtReflNow || waterSunNow == game::WaterSunShadow::RayTraced) && waterPipelinesRT[wm.blend ? 1 : 0][b.cull] ? waterPipelinesRT[wm.blend ? 1 : 0][b.cull]
                                                                                                    : waterPipelines[wm.blend ? 1 : 0][b.cull]);
            VU wu = vu;
            wu.model = model;
            SDL_PushGPUVertexUniformData(cmd, 0, &wu, sizeof(wu));
            // cubicEnvMap: sampler state 0x30 (clamp U/V); normalMap: 0x6 = linear min/mag, point mip filter, repeat (0x1003dd..e1b1).
            SDL_GPUTextureSamplerBinding wsb[2] = {{wm.cube, clampSampler}, {wm.normalMap, waterMapSampler}};
            SDL_BindGPUFragmentSamplers(pass, 0, wsb, 2);
            enhBind(pass, cmd, 2, nullptr, items);
            FragmentUniforms fu = {
                {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, 0},
                {scene.sunColor.x, scene.sunColor.y, scene.sunColor.z, 0},
                {0, 0, 0, 0},
                {0, 0, 0, 0},
                {wm.color[0], wm.color[1], wm.color[2], 0}};
            applyFog(fu);
            SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
            drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
        };
        // One walk of the list: the lit surfaces (technique type 6) or the emissive ones (0x18 / 0x15).
        auto drawListWalk = [&](bool emissive) {
            static const bool noMultiply = std::getenv("IW2_DEPTH_PROBE") && std::atoi(std::getenv("IW2_DEPTH_PROBE")) == 2;
            stream = -1;
            for (const ListRef& r : drawList) {
                const Batch& b = *r.batch;
                const Pass p = b.pass;
                if (b.emissive != emissive || (noMultiply && p == Pass::Multiply)) continue;
                if (r.item) { drawItemBatch(*r.item, b); continue; }
                if (p == Pass::Water) { drawWater(b, *r.model, r.indices); continue; }
                const bool writesDepth = p == Pass::Opaque || p == Pass::AlphaTest;
                const float tieBias = assets::layerTieBias(writesDepth);
                static const bool noLprobeS = std::getenv("IW2_NO_LPROBE") != nullptr;
                if (b.lightmap == -2 && b.probeLit && scene.smodelLightBuf && scene.specularity && !noLprobeS) {
                    // lprobe_sm* (docs/spec/material.md "Model lighting techniques"): a static model surface of a phong_* set
                    bindStream(0, r.indices);
                    SDL_BindGPUGraphicsPipeline(pass, smodelPipelines[int(p)][b.polygonOffset][b.cull]);
                    struct PVU { VU base; float sun[4]; } pvu{vu, {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, 0}};
                    pvu.base.model = *r.model;
                    pvu.base.eye[3] = float(b.polygonOffset) * kPolygonOffsetBias / 65536.0f + tieBias;
                    SDL_PushGPUVertexUniformData(cmd, 0, &pvu, sizeof(pvu));
                    const bool hasNormal = b.pointNormalTex >= 0, hasSpec = b.specTex >= 0;
                    const SDL_GPUTextureSamplerBinding tex[5] = {
                        {scene.textures[size_t(b.texture)], matSampler(b.colorState)},
                        {scene.textures[size_t(hasNormal ? b.pointNormalTex : b.texture)], matSampler(b.pointNormalState)},
                        {scene.textures[size_t(hasSpec ? b.specTex : b.texture)], matSampler(b.specState)},
                        {scene.specularity, clampSampler},
                        detailBinding(b.detail)};
                    SDL_BindGPUFragmentSamplers(pass, 0, tex, 5);
                    if (enh.enabled) {
                        enhBind(pass, cmd, 5, nullptr, items, enhScreenMode(p));
                        SDL_BindGPUFragmentStorageBuffers(pass, 1, &scene.smodelLightBuf, 1);
                    } else {
                        SDL_GPUBuffer* const sb = scene.smodelLightBuf;
                        SDL_BindGPUFragmentStorageBuffers(pass, 0, &sb, 1);
                    }
                    FragmentUniforms fu = {
                        {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, 0.0f},
                        {scene.sunColor.x, scene.sunColor.y, scene.sunColor.z, specColorScaleDvar()},
                        {b.detail >= 0 ? scene.details[size_t(b.detail)].scale[0] : 0.0f, b.detail >= 0 ? scene.details[size_t(b.detail)].scale[1] : 0.0f,
                         b.detail >= 0 && !std::getenv("IW2_NO_DETAIL") ? 1.0f : 0.0f, 0.0f},
                        {alphaParam(b, p), hasSpec ? 1.0f : 0.0f, hasNormal ? 1.0f : 0.0f, fullbright ? 1.0f : 0.0f},
                        {0, 0, 0, 0}};
                    if (p != Pass::Multiply) applyFog(fu, p);
                    SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
                    drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
                    continue;
                }
                if (b.specTex >= 0) {
                    if (!scene.tbn || !scene.specularity || !scene.lmWeightTex) continue;
                    bindStream(1, r.indices);
                    SDL_BindGPUGraphicsPipeline(pass, specPipelines[int(p)][b.polygonOffset][b.cull]);
                    const float specColorScale = specColorScaleDvar();
                    struct SVU { VU base; float sun[4]; } svu{vu, {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, 0}};
                    svu.base.model = *r.model;
                    svu.base.eye[3] = float(b.polygonOffset) * kPolygonOffsetBias / 65536.0f + tieBias;
                    SDL_PushGPUVertexUniformData(cmd, 0, &svu, sizeof(svu));
                    const Lightmap& lm = scene.lightmaps[size_t(b.lightmap)];
                    SDL_GPUTextureSamplerBinding tex[8] = {{scene.textures[size_t(b.texture)], matSampler(b.colorState)}, {lm.coeffs, clampSampler},
                                                           {lm.sun, clampSampler}, {scene.textures[size_t(b.normalTex)], matSampler(b.normalState)},
                                                           {scene.textures[size_t(b.specTex)], matSampler(b.specState)}, {scene.specularity, clampSampler}, {scene.lmWeightTex, clampSampler},
                                                           {scene.textures[b.detail >= 0 ? size_t(scene.details[size_t(b.detail)].tex) : 0],
                                                            matSampler(b.detail >= 0 ? scene.details[size_t(b.detail)].state : uint8_t(0))}};
                    SDL_BindGPUFragmentSamplers(pass, 0, tex, 8);
                    enhBind(pass, cmd, 8, nullptr, items, enhScreenMode(p),
                            size_t(b.texture) < scene.texReflect.size() ? scene.texReflect[size_t(b.texture)] : 0);
                    FragmentUniforms fu = {
                        {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, specColorScale},
                        {scene.sunColor.x, scene.sunColor.y, scene.sunColor.z, 0},
                        {b.detail >= 0 ? scene.details[size_t(b.detail)].scale[0] : 0.0f, b.detail >= 0 ? scene.details[size_t(b.detail)].scale[1] : 0.0f, b.detail >= 0 ? 1.0f : 0.0f, 0.0f},
                        {alphaParam(b, p), 1.0f, lmScale, fullbright ? 1.0f : 0.0f},
                        {0, 0, 0, 0}};
                    applyFog(fu);
                    SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
                    drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
                } else {
                    bindStream(0, r.indices);
                    VU gu = vu;
                    gu.model = *r.model;
                    const int reflCls = size_t(b.texture) < scene.texReflect.size() ? scene.texReflect[size_t(b.texture)] : 0;
                    bindOffset(p, b.polygonOffset, b.cull, gu, tieBias, rtReflNow && reflCls > 0); // stage 5: the ray query pipeline
                    const Lightmap& lm = b.lightmap >= 0 ? scene.lightmaps[size_t(b.lightmap)] : scene.dummyLightmap;
                    SDL_GPUTextureSamplerBinding tex[4] = {
                        {scene.textures[size_t(b.texture)], matSampler(b.colorState)}, {lm.coeffs, clampSampler}, {lm.sun, clampSampler}, detailBinding(b.detail)};
                    SDL_BindGPUFragmentSamplers(pass, 0, tex, 4);
                    enhBind(pass, cmd, 4, nullptr, items, enhScreenMode(p),
                            size_t(b.texture) < scene.texReflect.size() ? scene.texReflect[size_t(b.texture)] : 0);
                    FragmentUniforms fu = {
                        {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, 0},
                        {scene.sunColor.x, scene.sunColor.y, scene.sunColor.z, 0},
                        {lmWeights[0], lmWeights[1], lmWeights[2], lmWeights[3]},
                        {alphaParam(b, p), p == Pass::Multiply ? 4.0f : b.lightmap >= 0 ? 1.0f : (b.lightmap == -2 ? 2.0f : 0.0f), lmScale, fullbright ? 1.0f : 0.0f},
                        {0, 0, 0, 0}};
                    detailUniforms(fu, b.detail);
                    // Additive world surfaces fog through the fixed-function stage, whose colour is black for a destination blend of One
                    // (gfx 0x10035050; docs/spec/render-hints.md "Additive fog").
                    if (p != Pass::Multiply) applyFog(fu, p);
                    SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
                    drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
                    if (p == Pass::Multiply && b.multiplyFog && fog.active) {
                        // effect_multiply.techset "unlit linear / exp fog" = vertcol_mul_lfog / _efog: pass 1 is the plain multiply
                        // (stateMap nofog), pass 2 (stateMap multiply_fog: blend Add One One, depth write off, depth test and polygon
                        // offset of the material) adds the fog the multiply took away (docs/spec/render-hints.md "Multiply decals in fog").
                        bindOffset(Pass::Additive, b.polygonOffset, b.cull, gu, tieBias);
                        fu.params[1] = 5.0f;
                        applyFog(fu);
                        SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
                        drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
                    }
                }
            }
            bindStream(0, scene.indices);
            SDL_PushGPUVertexUniformData(cmd, 0, &vu, sizeof(vu));
        };
        stats.phase = 2;
        drawListWalk(false);
        stats.phase = 0;
        if (resumedPass) { // glow_setup reads the copy too
            // Scene builder 0x10025490: the sky and "lightmap no fog" lists, then render command 0x19 (0x100310a0: StretchRect of
            // the back buffer into resolvedPostSun), then the effect lists. ($floatz was built at the start of the frame.)
            SDL_EndGPURenderPass(pass);
            {
                SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
                SDL_GPUTextureLocation src{}, dst{};
                src.texture = sceneTex;
                dst.texture = postSunTex;
                SDL_CopyGPUTextureToTexture(cp, &src, &dst, rw, rh, 1, false);
                SDL_EndGPUCopyPass(cp);
            }
            SDL_GPUColorTargetInfo again = color;
            again.load_op = SDL_GPU_LOADOP_LOAD;
            if (sceneSamples > 1) again.store_op = SDL_GPU_STOREOP_RESOLVE;
            SDL_GPUDepthStencilTargetInfo dsAgain = ds;
            dsAgain.load_op = SDL_GPU_LOADOP_LOAD;
            dsAgain.store_op = SDL_GPU_STOREOP_DONT_CARE;
            pass = SDL_BeginGPURenderPass(cmd, &again, 1, &dsAgain);
            bindSceneRT(cmd, pass);
            SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
            SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            SDL_PushGPUVertexUniformData(cmd, 0, &vu, sizeof(vu));
            postSunReady = true;
        }
        stream = -1;
        // Dynamic lights (0x10015210, emitted at 0x10025643): after the lit walk and the post-sun copy, one reversed walk per light, over every
        // surface whose technique set has a pointlight technique.
        {
            static const bool depthProbe = std::getenv("IW2_DEPTH_PROBE") != nullptr;
            if (depthProbe) {
                dlights.clear();
                dlights.push_back({{cam.pos.x, cam.pos.y, cam.pos.z}, 1e9f, {1, 0, 0}});
            }
            stats.phase = 3;
            // World boxes of the model items (drawn-vertex box through the item transform) for the light test of 0x10014fe0; the view
            // model (camera-relative) and items without a box always take every light.
            std::vector<std::array<float, 6>> itemBoxes(items.size());
            std::vector<uint8_t> itemHasBox(items.size(), 0);
            static const bool noCullLights = std::getenv("IW2_NO_CULL") != nullptr;
            for (size_t n = 0; n < items.size(); ++n)
                if (!noCullLights && !depthProbe && items[n].model && items[n].model->hasBounds && items[n].depthMax >= 1.0f) {
                    game::transformedBoxBounds(items[n].model->mins, items[n].model->maxs, items[n].transform.data(), &itemBoxes[n][0], &itemBoxes[n][3]);
                    itemHasBox[n] = 1;
                }
            for (size_t li = 0; li < dlights.size(); ++li) {
                const DLight& dl = dlights[li];
                for (auto r = drawList.rbegin(); r != drawList.rend(); ++r) {
                    if (!assets::receivesDynamicLight(r->batch->pointLit, r->batch->fullbright)) continue;
                    if (r->item) {
                        const size_t n = size_t(r->item - items.data());
                        if (itemHasBox[n] && !game::lightTouchesBox(dl.pos, dl.radius, &itemBoxes[n][0], &itemBoxes[n][3])) continue;
                        drawItemDlight(dl, *r->item, *r->batch);
                    }
                    else if (r->worldIndex >= 0 && li < culledLightBatches.size() && !depthProbe) {
                        // Static world: only the pieces whose box the light touches (0x10014fe0; cullWorld).
                        const Batch& lb = culledLightBatches[li][size_t(r->worldIndex)];
                        if (lb.indexCount == 0) continue;
                        bindStream(0, r->indices);
                        drawDlightBatch(dl, lb, *r->model);
                    } else {
                        bindStream(0, r->indices);
                        drawDlightBatch(dl, *r->batch, *r->model);
                    }
                }
            }
            bindStream(0, scene.indices);
            SDL_PushGPUVertexUniformData(cmd, 0, &vu, sizeof(vu));
        }
        stats.phase = 2;
        drawListWalk(true);
        stats.phase = 0;
        // Effect items: after every list surface. The sprite model's batches are steps of their own, in order (back to front).
        struct FxStep { Pass p; int run; };
        std::vector<FxStep> steps = {{Pass::Blend, -1}, {Pass::Additive, -1}, {Pass::Multiply, -1}};
        for (const DrawItem& it : items)
            if (it.model && it.fxOrdered)
                for (size_t i = 0; i < it.model->batches.size(); ++i) steps.push_back({it.model->batches[i].pass, int(i)});
        for (const FxStep& st : steps) {
            const Pass p = st.p;
            SDL_BindGPUGraphicsPipeline(pass, pipelines[int(p)]);
            SDL_PushGPUVertexUniformData(cmd, 0, &vu, sizeof(vu));
            // Entity models of this pass. Effect items draw their emissive parts in the last steps (fxStep).
            for (const DrawItem& it : items) {
                if (!it.model || it.fxOrdered != (st.run >= 0)) continue;
                bool bound = false;
                if (it.depthMax < 1.0f) {
                    const SDL_GPUViewport vpDepth{0, 0, float(rw), float(rh), 0.0f, it.depthMax};
                    SDL_SetGPUViewport(pass, &vpDepth);
                }
                for (const Batch& b : it.model->batches) {
                    if (b.pass != p || (!it.effects && b.fxKind == 0) || (st.run >= 0 && &b != &it.model->batches[size_t(st.run)])) continue;
                    if (b.fxKind == 2 && !postSunReady) continue; // distortion needs the post-sun copy (Skip before, docs/spec/effects.md)
                    // r_zFeather 0: the effects use technique type 0x15 "emissive no fog" instead of 0x18 "emissive feathered" (the
                    // distortion keeps its float-z variant), i.e. the ordinary unfeathered draw below.
                    if (b.fxKind != 0 && postSunReady && (b.fxKind == 2 || zFeather)) {
                        // distortion_floatz.tech / zfeather(_add).tech: vertex uniforms + the material constant, samplers colorMap,
                        // resolvedPostSun / floatZ.
                        SDL_GPUBufferBinding mvb{it.model->vertices, it.model->vertexOffset};
                        SDL_BindGPUVertexBuffers(pass, 0, &mvb, 1);
                        SDL_GPUBufferBinding mib{it.model->indices, 0};
                        SDL_BindGPUIndexBuffer(pass, &mib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                        bound = true;
                        SDL_BindGPUGraphicsPipeline(pass, b.fxKind == 2 ? distortionPipe : featherPipes[p == Pass::Additive ? 1 : 0]);
                        struct EVU { VU base; float parms[4]; float outMin[4]; float outInv[4]; } evu{vu, {b.fxParm[0], b.fxParm[1], 0, 0}, {}, {}};
                        evu.base.model = it.transform;
                        SDL_PushGPUVertexUniformData(cmd, 0, &evu, sizeof(evu));
                        if (b.fxKind == 2) {
                            SDL_GPUTextureSamplerBinding tex[3] = {{scene.textures[size_t(b.texture)], matSampler(b.colorState)}, {postSunTex, clampSampler},
                                                                   {floatzTex, pointClampSampler}};
                            SDL_BindGPUFragmentSamplers(pass, 0, tex, 3);
                        } else {
                            const bool outdoorOk = b.fxKind == 3 && outdoorTex;
                            SDL_GPUTextureSamplerBinding tex[3] = {{scene.textures[size_t(b.texture)], matSampler(b.colorState)}, {floatzTex, pointClampSampler},
                                                                   {outdoorOk ? outdoorTex : floatzTex, pointClampSampler}};
                            SDL_BindGPUFragmentSamplers(pass, 0, tex, 3);
                            evu.parms[1] = outdoorOk ? 1.0f : 0.0f;
                            if (outdoorOk) {
                                // worldOutdoorLookupMatrix (0x10020a50): p -> (p - mins) / (maxs - mins); outdoorFeatherParms (code constant 0xb2,
                                // 0x1070c320) = r_outdoorFeather (dvar 0x101ce6bc, registered at 0x1000b927 with default 8) in all four lanes
                                // (0x10033fd0 / 0x10034082).
                                const auto& mn = scene.outdoor.mins();
                                const auto& mx = scene.outdoor.maxs();
                                for (int k = 0; k < 3; ++k) evu.outMin[k] = mn[size_t(k)], evu.outInv[k] = mx[size_t(k)] - mn[size_t(k)] != 0 ? 1.0f / (mx[size_t(k)] - mn[size_t(k)]) : 0.0f;
                                evu.outMin[3] = 8.0f;
                            }
                            SDL_PushGPUVertexUniformData(cmd, 0, &evu, sizeof(evu));
                        }
                        // The effect list is drawn with technique type 0x18 "emissive feathered no fog" (scene builder, docs/spec/effects.md),
                        // so zfeather / distortion always run their no-fog variants (zfeather_lfog / _efog techniques are not even shipped).
                        FragmentUniforms fu{};
                        SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
                        drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
                        SDL_BindGPUGraphicsPipeline(pass, pipelines[int(p)]);
                        VU mu = vu;
                        mu.model = it.transform;
                        if (it.depthMax < 1.0f) applyViewModelSpace(mu, cam, it, float(w) / float(h));
                        SDL_PushGPUVertexUniformData(cmd, 0, &mu, sizeof(mu));
                        continue;
                    }
                    if (!bound) {
                        SDL_GPUBufferBinding mvb{it.model->vertices, it.model->vertexOffset};
                        SDL_BindGPUVertexBuffers(pass, 0, &mvb, 1);
                        SDL_GPUBufferBinding mib{it.model->indices, 0};
                        SDL_BindGPUIndexBuffer(pass, &mib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                        VU mu = vu;
                        mu.model = it.transform;
                        if (it.depthMax < 1.0f) applyViewModelSpace(mu, cam, it, float(w) / float(h));
                        SDL_PushGPUVertexUniformData(cmd, 0, &mu, sizeof(mu));
                        bound = true;
                    }
                    const Lightmap& elm = b.lightmap >= 0 ? scene.lightmaps[size_t(b.lightmap)] : scene.dummyLightmap;
                    SDL_GPUTextureSamplerBinding tex[4] = {
                        {scene.textures[size_t(b.texture)], matSampler(b.colorState)}, {elm.coeffs, clampSampler}, {elm.sun, clampSampler}, detailBinding(b.detail)};
                    SDL_BindGPUFragmentSamplers(pass, 0, tex, 4);
                    enhBind(pass, cmd, 4, &it, items, true);
                    FragmentUniforms fu = {
                        {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, it.hasProbe ? 1.0f : 0.0f},
                        {scene.sunColor.x, scene.sunColor.y, scene.sunColor.z, 0},
                        {lmWeights[0], lmWeights[1], lmWeights[2], lmWeights[3]},
                        {alphaParam(b, p), b.lightmap >= 0 ? 1.0f : 3.0f, lmScale, fullbright ? 1.0f : 0.0f},
                        {it.ambient[0], it.ambient[1], it.ambient[2], it.sunVisibility},
                        {b.scroll ? it.scrollV : 0.0f, 0, 0, 0}};
                    std::memcpy(fu.probe, it.probe, sizeof(fu.probe));
                    detailUniforms(fu, b.detail);
                    if (p != Pass::Multiply) applyFog(fu, p); // additive: black fog colour (render-hints.md); the multiply fix-up pass is world-only
                    SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
                    if (b.polygonOffset || b.cull) {
                        VU mu = vu;
                        mu.model = it.transform;
                        if (it.depthMax < 1.0f) applyViewModelSpace(mu, cam, it, float(w) / float(h));
                        bindOffset(p, b.polygonOffset, b.cull, mu);
                    }
                    drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
                    if (b.polygonOffset || b.cull) {
                        VU mu = vu;
                        mu.model = it.transform;
                        if (it.depthMax < 1.0f) applyViewModelSpace(mu, cam, it, float(w) / float(h));
                        bindOffset(p, 0, 0, mu);
                    }
                }
                if (it.depthMax < 1.0f) {
                    const SDL_GPUViewport vpFull{0, 0, float(rw), float(rh), 0.0f, 1.0f};
                    SDL_SetGPUViewport(pass, &vpFull);
                }
                if (bound) {
                    // Restore world buffers for the next pass's world batches.
                    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                    SDL_PushGPUVertexUniformData(cmd, 0, &vu, sizeof(vu));
                }
            }
        }
        // Objective technique (Pass::Objective, shaders fs_objective) after the other passes. gameTime is code constant 0x82,
        // stored at 0x1070c020 (code constants 0x80.. live at 0x1070c000 + (id - 0x80) * 16, 0x100394d0). 0x1002f6a0 sets it per
        // draw from t = scene time (0x1070c3bc, seconds) - the refEntity's material time (+0x5c, 0x1002fa49): gameTime =
        // (sin 2 pi f, cos 2 pi f, f, t) with f = t - floor(t). The cgame writes a material time only for vehicles (0x4ac839;
        // zero for other entities after the memset at 0x4ac7b0), so here gameTime.z = frac(game seconds) (the shader's sin has
        // period 1, so the fraction is the same pulse). TODO(spec): [walker position of this pass not traced] this pass's place in the sort order (drawn last here).
        {
            const Vec3 fwd = cam.forward();
            const struct { float forward[4]; } ou{{fwd.x, fwd.y, fwd.z, gameTimeSeconds}};
            auto drawObjective = [&](const Batch& b, const VU& u) {
                if (b.pass != Pass::Objective) return;
                SDL_BindGPUGraphicsPipeline(pass, objectivePipelines[std::clamp(b.polygonOffset, 0, 2)]);
                VU ov = u;
                ov.eye[3] = float(b.polygonOffset) * kPolygonOffsetBias / 65536.0f;
                SDL_PushGPUVertexUniformData(cmd, 0, &ov, sizeof(ov));
                SDL_GPUTextureSamplerBinding tb{scene.textures[size_t(b.texture)], matSampler(b.colorState)};
                SDL_BindGPUFragmentSamplers(pass, 0, &tb, 1);
                SDL_PushGPUFragmentUniformData(cmd, 0, &ou, sizeof(ou));
                drawIndexed(pass, b.indexCount, 1, b.firstIndex, 0, 0);
            };
            for (const WorldGroup& wg : worldGroups) {
                if (!wg.indices) continue;
                VU gu = vu;
                gu.model = wg.model;
                SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                const SDL_GPUBufferBinding gib{wg.indices, 0};
                SDL_BindGPUIndexBuffer(pass, &gib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                for (const Batch& b : *wg.batches)
                    if (b.indexCount) drawObjective(b, gu);
            }
            for (const DrawItem& it : items) {
                if (!it.model) continue;
                bool any = false;
                for (const Batch& b : it.model->batches) any = any || b.pass == Pass::Objective;
                if (!any) continue;
                if (it.depthMax < 1.0f) {
                    const SDL_GPUViewport vpDepth{0, 0, float(rw), float(rh), 0.0f, it.depthMax};
                    SDL_SetGPUViewport(pass, &vpDepth);
                }
                SDL_GPUBufferBinding mvb{it.model->vertices, it.model->vertexOffset};
                SDL_BindGPUVertexBuffers(pass, 0, &mvb, 1);
                SDL_GPUBufferBinding mib{it.model->indices, 0};
                SDL_BindGPUIndexBuffer(pass, &mib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                VU mu = vu;
                mu.model = it.transform;
                if (it.depthMax < 1.0f) applyViewModelSpace(mu, cam, it, float(w) / float(h));
                for (const Batch& b : it.model->batches) drawObjective(b, mu);
                if (it.depthMax < 1.0f) {
                    const SDL_GPUViewport vpFull{0, 0, float(rw), float(rh), 0.0f, 1.0f};
                    SDL_SetGPUViewport(pass, &vpFull);
                }
                SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            }
            SDL_PushGPUVertexUniformData(cmd, 0, &vu, sizeof(vu));
        }
        if (nq && !post) drawOverlay(pass, cmd, scene, overlay, nq);
        SDL_EndGPURenderPass(pass);
        if (enh.enabled && enh.volumetric > 0.0f && frameDepth && sceneFormat == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT)
            enhVolume(cmd, rw, rh, scene, cam);
        if (taaOn && velocityFromFloatz) {
            enhTaaResolve(cmd, rw, rh, w, h, scene, cam); // with a render scale the scene targets go back to the output size here
            if (enh.motionBlur > 0.0f) enhMotionBlur(cmd, w, h);
            if (enh.dof > 0.0f && adsFrac > 0.01f) enhDof(cmd, w, h, cam);
        } else taaHistValid = false;
        restoreScaledScene();
        if (enh.enabled) enhPost(cmd, w, h, cam, postSunWanted);
        if (post) {
            // Screen filter chain, docs/spec/effects.md "Glow and the blurred screen". Passes alternate between the pingpong images, the
            // last one writes dst. A one-pass chain reading dst stays in the pingpong image (the result is returned).
            const uint32_t gw = std::max(w / 4, 1u), gh = std::max(h / 4, 1u);
            auto fullscreen = [&](SDL_GPUGraphicsPipeline* pipe, SDL_GPUTexture* dst, const SDL_GPUTextureSamplerBinding* src, uint32_t nsrc, const void* gu, uint32_t size) {
                SDL_GPUColorTargetInfo gc{};
                gc.texture = dst;
                gc.load_op = SDL_GPU_LOADOP_DONT_CARE;
                gc.store_op = SDL_GPU_STOREOP_STORE;
                SDL_GPURenderPass* gp = SDL_BeginGPURenderPass(cmd, &gc, 1, nullptr);
                SDL_BindGPUGraphicsPipeline(gp, pipe);
                SDL_BindGPUFragmentSamplers(gp, 0, src, nsrc);
                SDL_PushGPUFragmentUniformData(cmd, 0, gu, size);
                SDL_DrawGPUPrimitives(gp, 3, 1, 0, 0);
                SDL_EndGPURenderPass(gp);
            };
            auto filterChain = [&](SDL_GPUTexture* src, SDL_GPUTexture* dst, const std::vector<game::FilterPass>& plan, size_t done) {
                for (size_t i = 0; i < plan.size(); ++i) {
                    const size_t k = i + done;
                    SDL_GPUTexture* out = i + 1 == plan.size() && src != dst ? dst : pingpongTex[k & 1];
                    if (out == src) out = pingpongTex[(k + 1) & 1];
                    struct { float tap[8][4]; float count[4]; } fu{};
                    for (int t = 0; t < plan[i].count; ++t) {
                        const game::FilterTap& ft = plan[i].taps[size_t(t)];
                        fu.tap[t][0] = ft.x;
                        fu.tap[t][1] = ft.y;
                        fu.tap[t][3] = ft.w;
                    }
                    fu.count[0] = float(plan[i].count);
                    SDL_GPUTextureSamplerBinding fb{src, clampSampler};
                    fullscreen(glowBlurPipe, out, &fb, 1, &fu, sizeof(fu));
                    src = out;
                }
                return src;
            };
            // Enhanced: the tone pass inputs and, while the screen is blurred, the tone-mapped scene in its own image so the blur reads
            // exposure and the shoulder too (docs/render-enhanced.md).
            const bool bloomOn = enh.enabled && enh.bloom && !bloomTex.empty();
            const SDL_GPUTextureSamplerBinding toneIn[3] = {{sceneTex, clampSampler}, {bloomOn ? bloomTex[0] : (expoTex[0] ? expoTex[0] : sceneTex), clampSampler},
                                                            {expoTex[expoCur] ? expoTex[expoCur] : sceneTex, pointClampSampler}};
            const float toneU[12] = {enh.tonemap ? 1.0f : 0.0f, captureMode ? 1.0f : edrWhite, enh.bloomIntensity, enh.autoExposure ? 1.0f : 0.0f,
                                     enh.exposureBias, bloomOn ? 1.0f : 0.0f, game::kToneKnee, float(taaFrame % 1024u),
                                     1.0f / float(w), 1.0f / float(h), enh.enabled && enh.taa && taaHistValid ? 0.35f : 0.0f, float(enh.grade)};
            SDL_GPUTexture* enhToneSrc = nullptr;
            if (enh.enabled && blurA > 0.0f) {
                if (!toneTex || toneW != w || toneH != h) {
                    if (toneTex) SDL_ReleaseGPUTexture(dev, toneTex);
                    SDL_GPUTextureCreateInfo ti{};
                    ti.type = SDL_GPU_TEXTURETYPE_2D;
                    ti.format = colorFormat;
                    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
                    ti.width = w, ti.height = h, ti.layer_count_or_depth = 1, ti.num_levels = 1;
                    toneTex = SDL_CreateGPUTexture(dev, &ti);
                    if (!toneTex) sdlFail("tone texture");
                    toneW = w, toneH = h;
                }
                fullscreen(enhTonemapTexPipe, toneTex, toneIn, 3, toneU, sizeof toneU);
                enhToneSrc = toneTex;
            }
            SDL_GPUTexture* blurredTex = quarterTex;
            if (blurA > 0.0f) { // sigma in scene pixels; pixels are square
                const float sigma = float(h) * game::blurImageRadius(blur, float(h)) / 480.0f;
                blurredTex = filterChain(enhToneSrc ? enhToneSrc : sceneTex, quarterTex, game::filterPlan(sigma, sigma, int(w), int(h), int(gw), int(gh)), 0);
            }
            const game::GlowDvars glowDvars;
            const bool worldSky = scene.sky != nullptr;
            const game::GlowChain glow = glowOn ? game::glowChain(glowDvars, worldSky, float(gw) / float(w)) : game::GlowChain{};
            SDL_GPUTexture* glowResult = nullptr;
            if (glow.images > 0) {
                const float setupU[16] = {1.0f / float(gw), 1.0f / float(gh), 0, 0, glowDvars.cutoff, 1.0f / (1.0f - glowDvars.cutoff), glowDvars.desaturation, 0};
                const float px = float(h) / 480.0f;
                auto plan = game::filterPlan(glow.stage[0] * px, glow.stage[0] * px, int(gw), int(gh), int(gw), int(gh));
                SDL_GPUTextureSamplerBinding sb[2] = {{sceneTex, clampSampler}, {postSunReady ? postSunTex : sceneTex, clampSampler}};
                SDL_GPUTexture* setupDst = plan.empty() ? glowTex : pingpongTex[0];
                fullscreen(glowSetupPipe, setupDst, sb, 2, setupU, sizeof(setupU));
                glowResult = plan.empty() ? glowTex : filterChain(setupDst, glowTex, plan, 1);
                if (glow.images > 1)
                    glowResult = filterChain(glowResult, glowTex, game::filterPlan(glow.stage[1] * px, glow.stage[1] * px, int(gw), int(gh), int(gw), int(gh)), 0);
            }
            SDL_GPUColorTargetInfo c2{};
            // Shock blend: compose into the persistent ghost texture, which then becomes next frame's blend source.
            SDL_GPUTexture* composeDst = ghostActive ? ghostTex[ghostCur] : target;
            c2.texture = composeDst;
            c2.load_op = SDL_GPU_LOADOP_DONT_CARE;
            c2.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPUDepthStencilTargetInfo d2 = ds;
            d2.texture = depth; // the composite pass is single-sampled
            if (scaled) { // render scale: the scene depth is at the render size; the composite (which clears it) needs the output size
                if (!outDepth || outDepthW != w || outDepthH != h) {
                    if (outDepth) SDL_ReleaseGPUTexture(dev, outDepth);
                    SDL_GPUTextureCreateInfo di{};
                    di.type = SDL_GPU_TEXTURETYPE_2D, di.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
                    di.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
                    di.width = w, di.height = h, di.layer_count_or_depth = 1, di.num_levels = 1;
                    outDepth = SDL_CreateGPUTexture(dev, &di);
                    if (!outDepth) sdlFail("output depth");
                    outDepthW = w, outDepthH = h;
                }
                d2.texture = outDepth;
            }
            SDL_GPURenderPass* p2 = SDL_BeginGPURenderPass(cmd, &c2, 1, &d2);
            if (enh.enabled) { // tone mapping (docs/render-enhanced.md): the HDR scene, exposure and bloom into the frame
                if (enhToneSrc) {
                    SDL_BindGPUGraphicsPipeline(p2, copyPipe);
                    const SDL_GPUTextureSamplerBinding cb{enhToneSrc, clampSampler};
                    SDL_BindGPUFragmentSamplers(p2, 0, &cb, 1);
                } else {
                    SDL_BindGPUGraphicsPipeline(p2, enhTonemapPipe);
                    SDL_BindGPUFragmentSamplers(p2, 0, toneIn, 3);
                    SDL_PushGPUFragmentUniformData(cmd, 0, toneU, sizeof toneU);
                }
                SDL_DrawGPUPrimitives(p2, 3, 1, 0, 0);
                if (enh.motionDebug == 2 && aoReady) {
                    SDL_BindGPUGraphicsPipeline(p2, enhAoViewPipe);
                    const SDL_GPUTextureSamplerBinding ab{aoTex[0], clampSampler};
                    SDL_BindGPUFragmentSamplers(p2, 0, &ab, 1);
                    SDL_DrawGPUPrimitives(p2, 3, 1, 0, 0);
                }
                if (enh.motionDebug == 1 && velocityTex && (postSunWanted || velocityFromFloatz)) {
                    SDL_BindGPUGraphicsPipeline(p2, enhMotionViewPipe);
                    const SDL_GPUTextureSamplerBinding vb{velocityTex, pointClampSampler};
                    SDL_BindGPUFragmentSamplers(p2, 0, &vb, 1);
                    SDL_DrawGPUPrimitives(p2, 3, 1, 0, 0);
                }
            } else {
                SDL_BindGPUGraphicsPipeline(p2, copyPipe);
                SDL_GPUTextureSamplerBinding cb{sceneTex, clampSampler};
                SDL_BindGPUFragmentSamplers(p2, 0, &cb, 1);
                SDL_DrawGPUPrimitives(p2, 3, 1, 0, 0);
            }
            // Each image is applied once, alternating layers. The code sampler "sky" (0x10, 1.3 DLL switch 0x10038dd0 case 0x10038f4f) is
            // the world's sky image (world +0x20): without one the sky bleed is 0 and the bloom-only material draws (gfx 0x10030910).
            if (glowResult) {
                // glow_apply_sky_bleed.hlsl: skyCoords = nearPlaneOrg + (u - 0.5) * nearPlaneDx + (v - 0.5) * nearPlaneDy.
                const Vec3 f = cam.forward(), r = cam.right(), up = cross(r, f);
                const float ty = std::tan(cam.fovX43 * 0.5f * float(M_PI) / 180.0f) * 0.75f, tx = ty * float(w) / float(h);
                const Vec3 dx = r * (2.0f * tx), dy = up * (-2.0f * ty);
                for (int n = 0, l = glow.first; n < glow.images; ++n, l = 1 - l) {
                    const float sky = game::glowSkyBleed(glowDvars, l, worldSky);
                    const float gu[16] = {glowDvars.bloom[l], sky, 0, 0, f.x, f.y, f.z, 0, dx.x, dx.y, dx.z, 0, dy.x, dy.y, dy.z, 0};
                    SDL_BindGPUGraphicsPipeline(p2, sky != 0.0f ? glowApplyPipe : glowBloomPipe);
                    SDL_GPUTextureSamplerBinding ab[2] = {{glowResult, clampSampler}, {scene.sky, clampSampler}};
                    SDL_BindGPUFragmentSamplers(p2, 0, ab, sky != 0.0f ? 2 : 1);
                    SDL_PushGPUFragmentUniformData(cmd, 0, gu, sizeof(gu));
                    SDL_DrawGPUPrimitives(p2, 3, 1, 0, 0);
                }
            }
            // Material feedbackblend (passthru_vertalpha, SrcAlpha / InvSrcAlpha): colour from the image, alpha from the vertex only, so
            // the sky's zero scene alpha does not let the sharp scene through.
            if (blurA > 0.0f) {
                const float fa[4] = {std::round(blurA * 255.0f) / 255.0f, 0, 0, 0};
                SDL_BindGPUGraphicsPipeline(p2, feedbackBlendPipe);
                SDL_GPUTextureSamplerBinding fb{blurredTex, clampSampler};
                SDL_BindGPUFragmentSamplers(p2, 0, &fb, 1);
                SDL_PushGPUFragmentUniformData(cmd, 0, fa, sizeof(fa));
                SDL_DrawGPUPrimitives(p2, 3, 1, 0, 0);
            }
            auto bindBlend = [&]() {
                SDL_BindGPUGraphicsPipeline(p2, overlayPipe);
                struct VU2 { Mat4 vp; float eye[4]; Mat4 model; } ou{kIdentity, {0, 0, 0, 0}, kIdentity};
                SDL_PushGPUVertexUniformData(cmd, 0, &ou, sizeof(ou));
                SDL_GPUBufferBinding bvb{blurVerts, 0};
                SDL_BindGPUVertexBuffers(p2, 0, &bvb, 1);
                SDL_GPUBufferBinding bib{overlayIndices ? overlayIndices : nullptr, 0};
                if (!bib.buffer) bib.buffer = ensureOverlayIndices();
                SDL_BindGPUIndexBuffer(p2, &bib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                FragmentUniforms fu = {{0, 0, 1, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 1, 1}, {0, 0, 0, 0}};
                SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
            };
            bindBlend();
            // Order from the exe: the scene command (gfx 0x10030fc0) runs glow + blur (0x10030ed0) itself, the exe queues the shock
            // blend (cmd 0x1d) and the capture (cmd 0xa) after it (0x4bfccd), so the blurred scene is what gets blended and captured.
            if (ghostActive) {
                if (ghostValid && ghostElapsedMs >= 0.0f && ghostElapsedMs < ghostBlendMs) {
                    SDL_GPUTextureSamplerBinding tex[4] = {{ghostTex[1 - ghostCur], clampSampler},
                                                           {scene.dummyLightmap.coeffs, clampSampler},
                                                           {scene.dummyLightmap.sun, clampSampler},
                                                           {scene.textures[0], repeatSampler}};
                    SDL_BindGPUFragmentSamplers(p2, 0, tex, 4);
                    drawIndexed(p2, 6, 1, 0, 2 * 4, 0);
                }
                // Capture (cmd 0xa) happens after the blend and before the 2D pass: end the pass, copy the composed frame to the target.
                SDL_EndGPURenderPass(p2);
                SDL_GPUColorTargetInfo c3{};
                c3.texture = target;
                c3.load_op = SDL_GPU_LOADOP_DONT_CARE;
                c3.store_op = SDL_GPU_STOREOP_STORE;
                p2 = SDL_BeginGPURenderPass(cmd, &c3, 1, &d2);
                SDL_BindGPUGraphicsPipeline(p2, copyPipe);
                SDL_GPUTextureSamplerBinding cb{ghostTex[ghostCur], clampSampler};
                SDL_BindGPUFragmentSamplers(p2, 0, &cb, 1);
                SDL_DrawGPUPrimitives(p2, 3, 1, 0, 0);
                bindBlend();
                ghostCur = 1 - ghostCur;
                ghostValid = true;
            } else {
                ghostValid = false; // flag 0xf7e8a4 cleared: the next shock starts with a capture only
            }
            if (nq && !lowOut) drawOverlay(p2, cmd, scene, overlay, nq);
            SDL_EndGPURenderPass(p2);
            if (lowOut) { // the 3D output stretched to the window (bilinear), then the HUD at the window's resolution
                SDL_GPUColorTargetInfo fc{};
                fc.texture = windowTarget;
                fc.load_op = SDL_GPU_LOADOP_DONT_CARE;
                fc.store_op = SDL_GPU_STOREOP_STORE;
                SDL_GPUDepthStencilTargetInfo fd = d2;
                fd.texture = ensureHudDepth(tw, th);
                fd.load_op = SDL_GPU_LOADOP_CLEAR, fd.store_op = SDL_GPU_STOREOP_DONT_CARE;
                SDL_GPURenderPass* p3 = SDL_BeginGPURenderPass(cmd, &fc, 1, &fd);
                SDL_BindGPUGraphicsPipeline(p3, copyPipe);
                const SDL_GPUTextureSamplerBinding ob{out3dTex, clampSampler};
                SDL_BindGPUFragmentSamplers(p3, 0, &ob, 1);
                SDL_DrawGPUPrimitives(p3, 3, 1, 0, 0);
                if (nq) drawOverlay(p3, cmd, scene, overlay, nq);
                SDL_EndGPURenderPass(p3);
            }
        }
        if (taaOn) enhTaaEndFrame(cmd, scene, camIn, w, h, items);
        restoreScaledTargets();
    }

    SDL_GPUBuffer* ensureOverlayIndices() {
        if (!overlayIndices) {
            SDL_GPUBufferCreateInfo ib{};
            ib.usage = SDL_GPU_BUFFERUSAGE_INDEX;
            ib.size = kMaxQuads * 6 * 4;
            overlayIndices = SDL_CreateGPUBuffer(dev, &ib);
            std::vector<uint32_t> idx;
            for (uint32_t q = 0; q < kMaxQuads; ++q)
                for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u}) idx.push_back(q * 4 + k);
            Uploader up(dev);
            up.buffer(overlayIndices, idx.data(), uint32_t(idx.size() * 4));
        }
        return overlayIndices;
    }

    void drawOverlay(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const Scene& scene, const std::vector<Quad2D>& overlay, size_t nq) {
        {
            SDL_BindGPUGraphicsPipeline(pass, overlayPipe);
            struct VU2 { Mat4 vp; float eye[4]; Mat4 model; } ou{kIdentity, {0, 0, 0, 0}, kIdentity};
            SDL_PushGPUVertexUniformData(cmd, 0, &ou, sizeof(ou));
            SDL_GPUBufferBinding ovb{overlayVerts, 0};
            SDL_BindGPUVertexBuffers(pass, 0, &ovb, 1);
            SDL_GPUBufferBinding oib{overlayIndices, 0};
            SDL_BindGPUIndexBuffer(pass, &oib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            FragmentUniforms fu = {{0, 0, 1, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 1, 1}, {0, 0, 0, 0}};
            SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
            // Consecutive quads with the same texture share a draw call.
            size_t i = 0;
            while (i < nq) {
                size_t j = i + 1;
                while (j < nq && overlay[j].texture == overlay[i].texture) ++j;
                SDL_GPUTextureSamplerBinding tex[4] = {{scene.textures[size_t(overlay[i].texture)], clampSampler},
                                                       {scene.dummyLightmap.coeffs, clampSampler},
                                                       {scene.dummyLightmap.sun, clampSampler},
                                                       {scene.textures[0], repeatSampler}};
                SDL_BindGPUFragmentSamplers(pass, 0, tex, 4);
                drawIndexed(pass, uint32_t((j - i) * 6), 1, uint32_t(i * 6), 0, 0);
                i = j;
            }
        }
    }
};

// The enhanced mode passes (Renderer::enh*, probes, light shadows) are defined in renderer_enhanced.cpp.

// Texture filtering is forced (deliberate deviation, docs/spec/material.md "Texture sampler state"): anisotropic at the highest
// supported level, whatever r_textureMode / r_anisotropy in the profile, the config or a --cvar says (the dvars stay registered
// and archived as the original defines them; nothing reads them). The graphics page's filter row is hidden (src/ui/menuhide.cpp).
inline void applyTextureFilter(Renderer& r) {
    r.setTextureFilter(assets::kForcedTextureMode, assets::kForcedAnisotropy);
}

// Renders one frame into an offscreen target (the same draw as to the swapchain) and returns its pixels, top row first.
inline std::vector<uint8_t> captureRgba(SDL_GPUDevice* dev, Renderer& r, const Scene& scene, const Camera& cam, uint32_t w, uint32_t h,
                                 const std::vector<DrawItem>& items, const std::vector<Quad2D>& overlay, float blur) {
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    SDL_GPUTexture* target = SDL_CreateGPUTexture(dev, &info);
    SDL_GPUTransferBufferCreateInfo tbi{};
    tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tbi.size = w * h * 4;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(dev, &tbi);
    if (!target || !tb) sdlFail("screenshot resources");

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
    r.captureMode = true; // an 8-bit SDR image even from an EDR window
    r.draw(cmd, target, w, h, scene, cam, items, overlay, blur);
    r.captureMode = false;
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion region{};
    region.texture = target;
    region.w = w;
    region.h = h;
    region.d = 1;
    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = tb;
    SDL_DownloadFromGPUTexture(copy, &region, &dst);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(dev, true, &fence, 1);
    SDL_ReleaseGPUFence(dev, fence);

    const auto* px = static_cast<const uint8_t*>(SDL_MapGPUTransferBuffer(dev, tb, false));
    std::vector<uint8_t> out(px, px + size_t(w) * size_t(h) * 4);
    SDL_UnmapGPUTransferBuffer(dev, tb);
    SDL_ReleaseGPUTransferBuffer(dev, tb);
    SDL_ReleaseGPUTexture(dev, target);
    return out;
}

inline void screenshot(SDL_GPUDevice* dev, Renderer& r, const Scene& scene, const Camera& cam, uint32_t w, uint32_t h, const std::string& out,
                const std::vector<DrawItem>& items, const std::vector<Quad2D>& overlay = {}, float blur = 0.0f) {
    const std::vector<uint8_t> px = captureRgba(dev, r, scene, cam, w, h, items, overlay, blur);
    util::writePngRgba(out, px.data(), int(w), int(h));
    std::cout << "wrote " << out << "\n";
}

inline std::vector<float> parseFloats(const std::string& s) {
    std::vector<float> out;
    std::stringstream in(s);
    std::string item;
    while (std::getline(in, item, ',')) out.push_back(std::stof(item));
    return out;
}


} // namespace iw2view
