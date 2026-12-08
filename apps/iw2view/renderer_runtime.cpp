// Renderer: what follows the running game: dynamic resolution, GPU errors and the ray tracing scene.
#include "renderer.h"

namespace iw2view {

void Renderer::dynResTick(float displayHz) {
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

void Renderer::gpuErrorReport() {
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

void Renderer::prepareSceneRT(SDL_GPUCommandBuffer* cmd, const Scene& scene, const std::vector<DrawItem>& items) {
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

void Renderer::forgetSceneItems() {
    rtExtraItems.clear();
    shadowOnlyItems.clear();
    sceneRT.clearStatic(); // its acceleration structures and the per-model caches (keyed by the models' addresses)
    sceneRTFor = 0;
    giLastFrame = ~0ull; // no GI history across levels
    envFor = nullptr;    // keyed by the sky texture's address, which the next level's sky may reuse
}

} // namespace iw2view
