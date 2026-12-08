// Renderer: world culling, the frame's passes and the 2D overlay.
#include "renderer.h"

namespace iw2view {

void Renderer::enhBindLight(SDL_GPURenderPass* pass, size_t li, float ls[8]) {
    if (!enh.enabled) return;
    const bool on = int(li) < lightShadowsNow && lightShadowAtlas;
    const bool rt = rtLightsReady && li < size_t(kLightShadowMax); // stage 5: ray traced in the AO pass
    const SDL_GPUTextureSamplerBinding b[2] = {{on ? lightShadowAtlas : shadowDummy, shadowCmpSampler}, {rt ? rtLightTex : aoWhite, clampSampler}};
    SDL_BindGPUFragmentSamplers(pass, 3, b, 2);
    const float v[8] = {on ? 1.0f : 0.0f, lightShadowNear, on ? dlights[li].radius : 1.0f, float(li),
                        rt ? 1.0f : 0.0f, enhFragPending.aoParams[0], enhFragPending.aoParams[1], float(li)};
    std::memcpy(ls, v, sizeof v);
}

void Renderer::enhBind(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, uint32_t shadowSlot, const DrawItem* it, const std::vector<DrawItem>& items,
             int noScreenSpace, int reflectClass) {  // noScreenSpace: enhScreenMode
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

void Renderer::cullWorld(SDL_GPUCommandBuffer* cmd, const Scene& scene, const Camera& cam, const Mat4& vp) {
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

void Renderer::draw(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, uint32_t w, uint32_t h, const Scene& scene, const Camera& cam,
          const std::vector<DrawItem>& items, const std::vector<Quad2D>& overlay, float blur) {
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

void Renderer::drawFrame(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* windowTarget, uint32_t tw, uint32_t th, const Scene& scene, const Camera& camIn,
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

SDL_GPUBuffer* Renderer::ensureOverlayIndices() {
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

void Renderer::drawOverlay(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const Scene& scene, const std::vector<Quad2D>& overlay, size_t nq) {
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

} // namespace iw2view
