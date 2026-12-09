// iw2view client: frame loop: view effects, the render submit and the present.
#include "client_state.h"

namespace iw2view {

void loopRender(ClientState& ctx, FrameState& fr) {
    auto& width = ctx.opt.width;
    auto& height = ctx.opt.height;
    auto& forcedBlur = ctx.opt.forcedBlur;
    auto& renderer = ctx.opt.renderer;
    auto& netClient = ctx.opt.netClient;
    auto& netTracePrevWaitUs = ctx.opt.netTracePrevWaitUs;
    auto& netTracePrevFrameUs = ctx.opt.netTracePrevFrameUs;
    auto& netKillcam = ctx.opt.netKillcam;
    auto& mixer = *ctx.setup.mixer;
    auto& dev = ctx.setup.dev;
    auto& mpIntermissionView = ctx.setup.mpIntermissionView;
    auto& uiCvars = ctx.setup.uiCvars;
    auto& firstFramePending = ctx.setup.firstFramePending;
    auto& traceFramesAfterLoad = ctx.setup.traceFramesAfterLoad;
    auto& world = ctx.setup.world;
    auto& scene = ctx.setup.scene;
    auto& screenBlur = ctx.setup.screenBlur;
    auto& fxSystem = ctx.setup.fxSystem;
    auto& fxRight = ctx.setup.fxRight;
    auto& fxUp = ctx.setup.fxUp;
    auto& viewFlash = ctx.setup.viewFlash;
    auto& lerpFrac = ctx.setup.lerpFrac;
    auto& followShake = ctx.setup.followShake;
    auto& pweapon = ctx.items.pweapon;
    auto& vmMotion = ctx.items.vmMotion;
    auto& recoil = ctx.items.recoil;
    auto& turretJitterSeed = ctx.items.turretJitterSeed;
    auto& viewShake = ctx.items.viewShake;
    auto& viewImp = ctx.items.viewImp;
    auto& rawGunBob = ctx.items.rawGunBob;
    auto& rawGunBobPrev = ctx.items.rawGunBobPrev;
    auto& killcamListener = ctx.items.killcamListener;
    auto& pendingShotPng = ctx.console.pendingShotPng;
    auto& menuEnv = ctx.console.menuEnv;
    auto& frontStack = *ctx.frontend.frontStack;
    auto& netKick = ctx.commands.netKick;
    auto& drawnGunAim = ctx.commands.drawnGunAim;
    auto& hudKillcam = ctx.hud.hudKillcam;
    auto& pendingShot = ctx.hud.pendingShot;
    auto& cam = ctx.hud.cam;
    auto& window = ctx.window.window;
    auto& last = ctx.window.last;
    auto& ps = ctx.window.ps;
    auto& bobAngles = ctx.window.bobAngles;
    auto& profWater = ctx.window.profWater;
    auto& profDraw = ctx.window.profDraw;
    auto& profFrame = ctx.window.profFrame;
    auto& profWait = ctx.window.profWait;
    const auto& profFrameStart = fr.profFrameStart;
    const auto& simDt = fr.simDt;
    const auto& playerDead = fr.playerDead;
    const auto& onTurret = fr.onTurret;
    {   // The cursor is shown while menus are open (relative mouse look otherwise).
        const bool wantCursor = !frontStack.empty() && !menuBypassesInput(ctx);
        if (wantCursor == SDL_GetWindowRelativeMouseMode(window)) SDL_SetWindowRelativeMouseMode(window, !wantCursor);
    }
    [[maybe_unused]] const auto& camBase = fr.camBase = cam;
    [[maybe_unused]] auto& vk = *(fr.vk = &(netClient ? netKick : recoil.viewKick())); // view kick spring (0x4ae327)
    cam.pitch += vk[0];
    cam.yaw += vk[1];
    if (world && onTurret && menuEnv.getCvar("cl_paused") != "1") { // turret view jitter (0x4aee10) while the turret fires
        float vj = 0, hj = 0;
        if (world->playerTurretFireJitter(vj, hj)) {
            const game::V3 j = game::turretViewJitter(vj, hj, turretJitterSeed);
            cam.pitch += j[0];
            cam.yaw += j[1];
        }
    }
    if (world) { // screen shake (0x4bf700, after the view offsets): pitch, yaw, roll
        game::V3 eye{cam.pos.x, cam.pos.y, cam.pos.z};
        // In a killcam the shake is felt where the shown view is, and is added to that view (killcamCamera).
        if (world->multiplayer())
            if (const auto kv = world->mpKillcamView(lerpFrac).active ? world->mpKillcamView(lerpFrac) : netKillcam; kv.active) {
                const game::Vec3 ko = world->mpKillcamViewOrigin(kv);
                eye = {ko[0], ko[1], ko[2]};
            }
        for (const auto& ev : world->takeShakeEvents())
            viewShake.add({ev.origin[0], ev.origin[1], ev.origin[2]}, ev.scale, ev.durationMs, ev.radius, ev.startMs, eye);
        const game::V3 sh = viewShake.update(cgNowMs(ctx), eye);
        followShake = sh;
        cam.pitch += sh[0];
        cam.yaw += sh[1];
        cam.roll += sh[2];
    }
    if (world)
        if (const game::ShockRecord* rec = world->shellShockRecord()) { // shell shock view kick (0x4b2380), render only
            const auto& ss = world->shellShock();
            const game::ShockKick k = game::shockViewKick(*rec, game::elapsedMs(cgNowMs(ctx), ss.startMs), ss.durationMs);
            cam.yaw += std::atan(k.x) * 57.29578f;
            cam.pitch -= std::atan(k.y) * 57.29578f;
        }
    if (!onTurret && !playerDead && (pweapon.equipped() || pweapon.binocularsUp()) && pweapon.adsFrac() != 0) { // scope sway of the view (0x4ae060)
        const std::string ret = pweapon.field("adsOverlayReticle");
        const auto ss = vmMotion.scopeSway([&](const char* k) { return pweapon.number(k); }, int(std::min(simDt, 0.1f) * 1000.0f),
                                           pweapon.adsFrac(), ps.stance == game::Stance::Prone ? 2 : ps.stance == game::Stance::Crouch ? 1 : 0,
                                           ps.breathScale, !ret.empty() && ret != "none");
        cam.pitch += ss[0];
        cam.yaw += ss[1];
        const game::V3 vb = game::scopedViewBob(rawGunBobPrev, pweapon.adsFrac(), !ret.empty() && ret != "none"); // 0x4ae210
        cam.pitch += vb[0];
        cam.yaw += vb[1];
        cam.roll += vb[2];
    }
    cam.pitch += bobAngles[0]; // ADS view bob (0x4ae4a9)
    cam.yaw += bobAngles[1];
    if (world && !onTurret) { // damage kick (0x4ae371): pitch and roll
        const std::string ret = pweapon.field("adsOverlayReticle");
        const auto dk = viewImp.damageKick(cgNowMs(ctx), pweapon.adsFrac(), !ret.empty() && ret != "none");
        cam.pitch += dk[0];
        cam.roll += dk[1];
    }
    if (!game::viewOffsetsApply(mpIntermissionView ? 5 : 0)) cam.pitch = camBase.pitch, cam.yaw = camBase.yaw, cam.roll = camBase.roll; // pm_type 5
    // Killcam: the killer's archived view replaces the camera for this frame (restored with the live view at the end).
    [[maybe_unused]] const auto& killcamLivePos = fr.killcamLivePos = cam.pos;
    [[maybe_unused]] const auto& killcamLiveFov = fr.killcamLiveFov = cam.fovX43;
    [[maybe_unused]] const auto& killcamView = fr.killcamView = killcamCamera(ctx, cam, lerpFrac);
    // The drawn follow camera of every rendered frame, host and network client (tests/iw2view_followcam.sh): with the
    // newest server time it was drawn from.
    static const bool camTrace = std::getenv("IW2_FOLLOW_TRACE") != nullptr;
    if (camTrace && world && (fr.netFollow || fr.mpFollow >= 0)) {
        const net::ClientSnapshot* ls = netClient ? netClient->latest() : nullptr;
        log::tracef("follow", "fwcam net=%d killcam=%d frame=%lld t=%lld pos=%.3f,%.3f,%.3f ang=%.3f,%.3f\n", netClient ? 1 : 0,
                    killcamView && killcamView->replay ? 1 : 0, static_cast<long long>(ctx.setup.renderFrameNo),
                    ls ? static_cast<long long>(ls->serverTime) : static_cast<long long>(world->timeMs()), // [server time]
                    double(cam.pos.x), double(cam.pos.y), double(cam.pos.z), double(cam.pitch), double(cam.yaw));
    }
    // The sound listener is the drawn view (MP 0x4d005b..0x4d0072 passes the refdef's origin and axis to 0x44c6a0 after the
    // view is set up): in a killcam the killer's eye, set every rendered frame; the next live frame puts it back (above).
    // On the first live frame after it the listener comes back to the live view here as well.
    if (killcamListener.cameraUpdate(killcamView.has_value())) {
        const Vec3 f = cam.forward(), r = cam.right();
        mixer.setListener({cam.pos.x, cam.pos.y, cam.pos.z}, {f.x, f.y, f.z}, {r.x, r.y, r.z});
    }
    fxRight = cam.right();
    fxUp = cross(cam.right(), cam.forward());
    // The per-element spawnRange / cullrange gate (0x485300): view origin and tan(40 deg) / tan(fovX / 2) (0x486dd0).
    fxSystem.viewOrigin = {cam.pos.x, cam.pos.y, cam.pos.z};
    fxSystem.setViewFov(cam.fovX43);
    fxSystem.viewValid = true;
    setFxFrustum(fxSystem, cam, float(width) / float(height));
    setFxFar(fxSystem, cam, (world ? world->clientFog.current(cgNowMs(ctx)) : game::FogParams{}), world ? world->cullDist() : 0.0f);
    setFxFar(fxSystem, cam, (world ? world->clientFog.current(cgNowMs(ctx)) : game::FogParams{}), world ? world->cullDist() : 0.0f);
    // The gun pose of this frame (cgame 0x4b6d40, after the view offsets), read by the next command. The pass stops, keeping the last
    // pose, with pm_type 2 or 3, on a turret, and in a vehicle outside the binocular weapon states (0x4b6d54..0x4b6db9).
    if (const int gs = pweapon.stateNumber(); world && ps.pmType != 2 && ps.pmType != 3 && !world->playerOnTurret() &&
                                              !((world->playerPmFlags() & 0x20000) && !(gs >= 0x11 && gs <= 0x16))) {
        game::GunAimPose gp;
        gp.viewAngles = {cam.pitch, cam.yaw, cam.roll};
        if (pweapon.equipped() || pweapon.binocularsUp()) { // no weapon: the view angles and no offset (0x4b6ede)
            const std::string ret = pweapon.field("adsOverlayReticle");
            const bool reticle = !ret.empty() && ret != "none";
            const auto dk = viewImp.gunDamageKick(cgNowMs(ctx), pweapon.adsFrac(), reticle);
            gp.adsWeapon = pweapon.number("aimDownSight") != 0;
            gp.adsFrac = pweapon.adsFrac();
            gp.overlay = scopeAlpha(ctx) > 0;
            gp.moveBeforeLag = vmMotion.moveBeforeLag();
            gp.rawBob = rawGunBob;
            gp.lagSide = vmMotion.lagSide();
            gp.lagUp = vmMotion.lagUp();
            gp.gunAngles = gunRelativeAngles(ctx);
            gp.gunAngles[0] += pweapon.number("adsAimPitch") * gp.adsFrac + dk[0]; // 0x4b5b6c, the damage kick
            gp.gunAngles[1] += dk[1];
            gp.gunAngles[2] += dk[2];
            gp.landZ = viewImp.gunLandOffset(cgNowMs(ctx));
        }
        drawnGunAim = game::computeGunAim(gp);
    }
    // The view model is posed (and its flash / brass played) before the effects are drawn: the exe adds the view weapon
    // (0x4b026f) before the effect draw, and the bolted particles re-read tag_flash / tag_brass through 0x47fcd0 ->
    // 0x48abb0 once per frame stamp 0x6221a8 (bumped at the frame start, 0x4afca3), i.e. this frame's gun pose. Posing it
    // after gatherItems left the particles on the previous frame's tag (the flash trailed the gun while turning).
    [[maybe_unused]] auto& vmItems = fr.vmItems;
    // No view model on a turret (cgame 0x4b6d40 returns with eFlags & 0x300); in a vehicle only in the
    // binocular weapon states 0x11–0x16.
    [[maybe_unused]] const auto& wstate = fr.wstate = pweapon.stateNumber();
    if (!(world && world->playerOnTurret()) &&
        !(world && (world->playerPmFlags() & 0x20000) && !(wstate >= 0x11 && wstate <= 0x16)))
        // Network client: no view weapon for the server's pm_type 4 / 5 (spectator, intermission), whatever weapon
        // the player state still carries (docs/spec/mp-spectate.md).
        if (!(world && world->playerDeadWeaponless()) && !(netClient && netgame::RemoteView::viewWeaponHidden(ps.pmType))) { // dead: entity weapon 0 (0x4b6a0a)
            if (!(world && scopeAlpha(ctx) > 0)) addViewModel(ctx, vmItems, cam);
            else if (viewFlash->pending || viewFlash->brassPending) { // scope overlay (0x4b6d7c): posed, not drawn; the flash is consumed unplayed
                std::vector<DrawItem> scratch;
                addViewModel(ctx, scratch, cam, false);
            }
        }
    if (killcamView) {
        vmItems.clear();
        addKillcamViewModel(ctx, vmItems, cam, *killcamView);
    }
    [[maybe_unused]] auto& items = fr.items = killcamView ? gatherKillcamItems(ctx, cam, lerpFrac) : gatherItems(ctx, cam);
    items.insert(items.end(), vmItems.begin(), vmItems.end());
    renderer.temporalHold = game::metalFxHold(menuEnv.getCvar("cl_paused") == "1", world != nullptr && world->multiplayer());
    { // r_enhPlayerShadow: the shadow-only body at the eye's ground point (none in the killcam, dead or spectating)
        ShadowBodyInput sb;
        sb.ground = {cam.pos.x, cam.pos.y, cam.pos.z - ps.viewHeight};
        sb.yaw = cam.yaw, sb.pitch = cam.pitch, sb.vx = ps.velocity[0], sb.vy = ps.velocity[1], sb.viewHeightTarget = ps.viewHeightTarget;
        sb.renderMs = cgNowMs(ctx);
        sb.excluded = killcamView || ps.pmType >= 4 || playerDead;
        addShadowBody(ctx, sb);
    }
    [[maybe_unused]] auto& cmd = fr.cmd = SDL_AcquireGPUCommandBuffer(dev);
    [[maybe_unused]] auto& swap = fr.swap = nullptr;
    [[maybe_unused]] auto& w = fr.w = 0;
    [[maybe_unused]] auto& h = fr.h = 0;
    [[maybe_unused]] const auto& profA = fr.profA = SDL_GetTicksNS();
    // IW2_OFFSCREEN=WxH (docs/debug-flags.md): live play drawn into an offscreen image of that size instead of the window, so a
    // soak does not depend on the display (asleep, locked or the window hidden, the system hands out no window images).
    static const game::OffscreenSize offscreen = game::parseOffscreenSize(std::getenv("IW2_OFFSCREEN"));
    static SDL_GPUTexture* offscreenTex = nullptr;
    if (offscreen.on && !offscreenTex) {
        SDL_GPUTextureCreateInfo oi{};
        oi.type = SDL_GPU_TEXTURETYPE_2D, oi.format = SDL_GetGPUSwapchainTextureFormat(dev, window);
        oi.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        oi.width = offscreen.w, oi.height = offscreen.h, oi.layer_count_or_depth = 1, oi.num_levels = 1;
        offscreenTex = SDL_CreateGPUTexture(dev, &oi);
        if (!offscreenTex) sdlFail("offscreen image");
        std::cout << "offscreen: " << offscreen.w << "x" << offscreen.h << ", nothing is shown in the window\n";
    }
    if (offscreen.on) swap = offscreenTex, w = offscreen.w, h = offscreen.h;
    [[maybe_unused]] const auto& gotSwap = fr.gotSwap = offscreen.on || SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &swap, &w, &h);
    profWait += double(SDL_GetTicksNS() - profA) * 1e-6;
    netTracePrevWaitUs = (SDL_GetTicksNS() - profA) / 1000;
    if (gotSwap && swap)
    {
        renderer.fog = (world ? world->clientFog.consts(cgNowMs(ctx)) : game::FogConsts{});
        renderer.farDist = rendererFarDist(ctx);
        applyTextureFilter(renderer);
        renderer.dlights.clear(); for (const auto& d : selectDlights(fxSystem.lights(), cam.pos, dlightLimitFrom(uiCvars), fxSystem.viewPlanes)) renderer.dlights.push_back({{d[0], d[1], d[2]}, d[3], {d[4], d[5], d[6]}});
        screenBlur.update(cgNowMs(ctx), int64_t(SDL_GetTicks()));
        const float blur = std::max(game::composeSceneBlur(worldMenuBlur(ctx), screenBlur.composed()), forcedBlur);
        { // shell shock screen blend (0x4b16b0): blendMs scaled by the remaining time; elapsed = real time since the last capture
            static int64_t lastGhostTicks = 0;
            const int64_t nowTicks = int64_t(SDL_GetTicks());
            renderer.ghostActive = false;
            if (world)
                if (const game::ShockRecord* rec = world->shellShockRecord()) {
                    const auto& ss = world->shellShock();
                    const int remaining = int(ss.startMs + ss.durationMs - cgNowMs(ctx));
                    if (ss.startMs != 0 && ss.durationMs != 0 && remaining > 0) {
                        renderer.ghostActive = true;
                        renderer.ghostBlendMs = float(game::shockBlendMs(*rec, remaining));
                        renderer.ghostElapsedMs = float(nowTicks - lastGhostTicks);
                    }
                }
            lastGhostTicks = nowTicks;
        }
        const uint64_t profB = SDL_GetTicksNS();
        updateWaterMaps(scene, dev, world ? float(cgNowMs(ctx)) / 1000.0f : float(SDL_GetTicks()) / 1000.0f);
        const uint64_t profC = SDL_GetTicksNS();
        renderer.gameTimeSeconds = float(((world ? cgNowMs(ctx) : int64_t(SDL_GetTicks())) % 1000) / 1000.0); // gameTime.z = frac(t)
        renderer.renderTimeMs = world ? cgNowMs(ctx) : int64_t(SDL_GetTicks()); // client render time, not the 20 Hz world time
        renderer.adsFrac = world ? pweapon.adsFrac() : 0.0f; // enhanced depth of field while aiming
        if (renderer.enh.enabled) // the Enhanced graphics menu page, applied at once (docs/render-enhanced.md "Menu")
            renderer.applyEnhancedLive(game::enhancedSettings([&](const char* n) { return menuEnv.getCvar(n); }));
        hudKillcam = killcamView;
        const std::vector<Quad2D> hud = buildHud(ctx, w, h, cam);
        hudKillcam.reset();
        renderer.gamma = gammaFrom(uiCvars), renderer.zFeather = zFeatherFrom(uiCvars), lodDvarsFrom(uiCvars, renderer.lodScaleDvar, renderer.lodBiasDvar);
        pollRebake(dev, scene, false);
        { // dynamic resolution: the newest frame GPU time moves the render scale (docs/render-enhanced.md "Dynamic resolution")
            static float displayHz = 0.0f;
            static uint64_t hzFrame = 0;
            if (hzFrame++ % 120 == 0)
                if (const SDL_DisplayMode* dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window))) displayHz = dm->refresh_rate;
            renderer.dynResTick(displayHz);
        }
        renderer.draw(cmd, swap, w, h, scene, cam, items, hud, blur);
        // debug token shot:<file.png> (IW2_MENU_KEYS): the same frame rendered once more into a PNG
        if (!pendingShotPng.empty()) screenshot(dev, renderer, scene, cam, w, h, std::exchange(pendingShotPng, std::string()), items, hud, blur);
        // debug: IW2_CAPTURE=<dir>[,every[,div]] renders every Nth presented frame of live play (size / div) into <dir>/frame_NNNNN.png
        if (const char* capEnv = std::getenv("IW2_CAPTURE"); capEnv && world) {
            static uint64_t capFrame = 0;
            std::string dir = capEnv;
            int every = 1, div = 1;
            if (const size_t cm = dir.find(','); cm != std::string::npos) {
                std::sscanf(dir.c_str() + cm + 1, "%d,%d", &every, &div);
                every = std::max(1, every), div = std::clamp(div, 1, 8);
                dir.resize(cm);
            }
            if (capFrame++ % uint64_t(every) == 0) {
                { std::error_code ec; std::filesystem::create_directories(dir, ec); }
                char name[32];
                std::snprintf(name, sizeof name, "/frame_%05llu.png", static_cast<unsigned long long>(capFrame / uint64_t(every)));
                std::cout << "capture t=" << world->timeMs() << " anim=" << pweapon.anim() << " weapon=" << pweapon.name() << " fog=" << game::fogSummary(renderer.fog) << "\n"; // [server time]
                hudKillcam = killcamView; // the capture's HUD is the killcam HUD too (killer's weapon and ammo)
                screenshot(dev, renderer, scene, cam, w / uint32_t(div), h / uint32_t(div), dir + name, items, buildHud(ctx, w / uint32_t(div), h / uint32_t(div), cam), blur);
                hudKillcam.reset();
            }
        }
        profWater += double(profC - profB) * 1e-6;
        profDraw += double(SDL_GetTicksNS() - profC) * 1e-6;
        // screenshotJpeg / screenshot: the same frame drawn again into an offscreen target (the swapchain texture
        // cannot be read back), so the file holds the frame as displayed.
        if (pendingShot != Shot::None)
            takeShot(ctx, std::exchange(pendingShot, Shot::None), captureRgba(dev, renderer, scene, cam, w, h, items, hud, blur), w, h);
    }
    if (offscreen.on) { // no window image paces the loop: wait for the frame, so frames do not pile up on the GPU
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        SDL_WaitForGPUFences(dev, true, &fence, 1);
        SDL_ReleaseGPUFence(dev, fence);
    } else
    SDL_SubmitGPUCommandBuffer(cmd);
    if (static const bool gpuTrace = std::getenv("IW2_GPU_TRACE") != nullptr; gpuTrace) { // debug: the GPU's state every 5 s
        static uint64_t traceNs = SDL_GetTicksNS(), traceFrames = 0;
        ++traceFrames;
        if (const uint64_t nowNs = SDL_GetTicksNS(); nowNs - traceNs >= 5000000000ull) {
            const metal::GpuErrors ge = metal::gpuErrors();
            std::cout << "gputrace fps " << double(traceFrames) / (double(nowNs - traceNs) * 1e-9) << " gpu max ms " << ge.maxGpuMs << " slow " << ge.slow
                      << " errors " << ge.count << " nan resets " << renderer.nanResets << " rt items/frame "
                      << double(renderer.rtTraceItems) / double(traceFrames) << " extent deforming " << renderer.rtTraceMaxDef << " rigid "
                      << renderer.rtTraceMaxRigid << " paused " << (menuEnv.getCvar("cl_paused") == "1") << "\n";
            renderer.rtTraceItems = 0, renderer.rtTraceMaxDef = renderer.rtTraceMaxRigid = renderer.rtTraceMaxT = 0.0f;
            traceNs = nowNs, traceFrames = 0;
        }
    }
    if (std::exchange(firstFramePending, false)) last = SDL_GetTicksNS(); // see endLoad
    if (traceFramesAfterLoad >= 0 && traceFramesAfterLoad < 3) {
        std::string what = "frame presented #" + std::to_string(++traceFramesAfterLoad);
        if (traceFramesAfterLoad == 1)
            for (const std::string& v : mixer.describeVoices())
                if (!v.empty()) what += " [" + v + "]"; // the opening dialogue's remaining length
        trace(ctx, what, world ? world->timeMs() : 0); // [server time]
    }
    profFrame += double(SDL_GetTicksNS() - profFrameStart) * 1e-6;
    netTracePrevFrameUs = (SDL_GetTicksNS() - profFrameStart) / 1000;
    if (killcamView) {
        cam.pos = killcamLivePos;
        cam.fovX43 = killcamLiveFov;
    }
    cam.pitch = camBase.pitch; // the ADS bob turns only the drawn view
    cam.yaw = camBase.yaw;
    cam.roll = camBase.roll;
}

} // namespace iw2view
