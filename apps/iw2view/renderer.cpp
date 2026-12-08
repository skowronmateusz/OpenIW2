// Renderer: its setup (pipelines, the enhanced mode's init), render targets, samplers and live settings, and the capture helpers.
#include "renderer.h"

namespace iw2view {

namespace {

const char kShaderSource[] =
#include "shaders.metal.inc"
    ;
// Enhanced mode library (docs/render-enhanced.md): kEnhancedPrefix + kShaderSource (with IW2_ENHANCED) + kEnhancedPost.
const char kEnhancedPrefix[] =
#include "shaders_enhanced.metal.inc"
    ;
const char kEnhancedPost[] =
#include "shaders_enhanced_post.metal.inc"
    ;

} // namespace

std::vector<std::array<float, 7>> selectDlights(const std::vector<game::FxLight>& in, const Vec3& eye, size_t limit,
                                                           const std::vector<std::array<float, 4>>& planes) {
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

void Renderer::setTextureFilter(assets::TextureMode mode, int aniso) {
    aniso = assets::clampAnisotropy(aniso);
    if (mode == textureMode && aniso == anisotropy) return;
    textureMode = mode, anisotropy = aniso;
    for (SDL_GPUSampler*& s : matSamplers)
        if (s) SDL_ReleaseGPUSampler(samplerDev, s), s = nullptr;
}

SDL_GPUSampler* Renderer::matSampler(uint8_t state) {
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

void Renderer::applyEnhancedLive(const game::EnhancedSettings& s) {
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

void Renderer::ensureVelocity(uint32_t w, uint32_t h) {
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

void Renderer::ensureScaledTargets(uint32_t rw, uint32_t rh) {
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

template <class Mk>
void Renderer::initEnhanced(Mk& mk, const SDL_GPUShaderCreateInfo& vs, const SDL_GPUVertexBufferDescription& vbd, const SDL_GPUVertexAttribute* attrs) {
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

void Renderer::ensureBloomTargets(uint32_t w, uint32_t h) {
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

void Renderer::init(SDL_GPUDevice* device, SDL_GPUTextureFormat colorFormat_, int samples) {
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

void Renderer::ensureBlurTargets(uint32_t w, uint32_t h) {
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

void Renderer::ensureDepth(uint32_t w, uint32_t h) {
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

SDL_GPUTexture* Renderer::ensureOut3d(uint32_t w, uint32_t h) {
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

SDL_GPUTexture* Renderer::ensureHudDepth(uint32_t w, uint32_t h) {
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

std::vector<uint8_t> captureRgba(SDL_GPUDevice* dev, Renderer& r, const Scene& scene, const Camera& cam, uint32_t w, uint32_t h,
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

void screenshot(SDL_GPUDevice* dev, Renderer& r, const Scene& scene, const Camera& cam, uint32_t w, uint32_t h, const std::string& out,
                const std::vector<DrawItem>& items, const std::vector<Quad2D>& overlay, float blur) {
    const std::vector<uint8_t> px = captureRgba(dev, r, scene, cam, w, h, items, overlay, blur);
    util::writePngRgba(out, px.data(), int(w), int(h));
    std::cout << "wrote " << out << "\n";
}

} // namespace iw2view
