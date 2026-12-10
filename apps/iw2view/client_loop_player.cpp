// iw2view client: frame loop: frame timing, the player command, prediction, turret and cheats.
#include "client_state.h"

namespace iw2view {

void loopPlayer(ClientState& ctx, FrameState& fr) {
    auto& pendingF10 = ctx.opt.pendingF10;
    auto& pendingGod = ctx.opt.pendingGod;
    auto& pendingDemigod = ctx.opt.pendingDemigod;
    auto& pendingNotarget = ctx.opt.pendingNotarget;
    auto& pendingNoclip = ctx.opt.pendingNoclip;
    auto& pendingUfo = ctx.opt.pendingUfo;
    auto& renderer = ctx.opt.renderer;
    auto& netClient = ctx.opt.netClient;
    auto& netDrawnTime = ctx.opt.netDrawnTime;
    auto& dev = ctx.setup.dev;
    auto& input = ctx.setup.input;
    auto& netControlsFrozen = ctx.setup.netControlsFrozen;
    auto& mpIntermissionView = ctx.setup.mpIntermissionView;
    auto& uiCvars = ctx.setup.uiCvars;
    auto& world = ctx.setup.world;
    auto& scene = ctx.setup.scene;
    auto& slowmo = ctx.setup.slowmo;
    auto& lerpFrac = ctx.setup.lerpFrac;
    auto& presentModeDirty = ctx.setup.presentModeDirty;
    auto& playerTurretPose = ctx.setup.playerTurretPose;
    auto& followTurretPose = ctx.setup.followTurretPose;
    auto& hostFollowImp = ctx.items.hostFollowImp;
    auto& renderFrameNo = ctx.setup.renderFrameNo;
    auto& pweapon = ctx.items.pweapon;
    auto& recoil = ctx.items.recoil;
    auto& turretJitterSeed = ctx.items.turretJitterSeed;
    auto& viewImp = ctx.items.viewImp;
    auto& lastLandSeq = ctx.items.lastLandSeq;
    auto& lastEventSeq = ctx.items.lastEventSeq;
    auto& netDeltaApplied = ctx.items.netDeltaApplied;
    auto& netPredictor = ctx.items.netPredictor;
    auto& netPredictedWeapon = ctx.items.netPredictedWeapon;
    auto& netPredictedTurret = ctx.items.netPredictedTurret;
    auto& netWeaponSnapshot = ctx.items.netWeaponSnapshot;
    auto& netAdsReset = ctx.items.netAdsReset;
    auto& netPredictorFor = ctx.items.netPredictorFor;
    auto& netDrawNowMs = ctx.items.netDrawNowMs;
    auto& breathWeapon = ctx.items.breathWeapon;
    auto& weaponSelect = ctx.items.weaponSelect;
    auto& menuEnv = ctx.console.menuEnv;
    auto& frontStack = *ctx.frontend.frontStack;
    auto& mantleHint = ctx.commands.mantleHint;
    auto& hudAimSpread = ctx.commands.hudAimSpread;
    auto& hudViewHeight = ctx.commands.hudViewHeight;
    auto& aimSpreadBeforeCmd = ctx.commands.aimSpreadBeforeCmd;
    auto& netKick = ctx.commands.netKick;
    auto& fpsShown = ctx.hud.fpsShown;
    auto& pendingShot = ctx.hud.pendingShot;
    auto& cam = ctx.hud.cam;
    auto& window = ctx.window.window;
    auto& composition = ctx.window.composition;
    auto& last = ctx.window.last;
    auto& walk = ctx.window.walk;
    auto& prevButtons = ctx.window.prevButtons;
    auto& prevPlayerO = ctx.window.prevPlayerO;
    auto& linkView = ctx.window.linkView;
    auto& camLinkLerp = ctx.window.camLinkLerp;
    auto& camLinkHeight = ctx.window.camLinkHeight;
    auto& ps = ctx.window.ps;
    auto& playerWatch = ctx.window.playerWatch;
    auto& wasDead = ctx.window.wasDead;
    auto& bobAngles = ctx.window.bobAngles;
    auto& deadYaw = ctx.window.deadYaw;
    auto& deadPitch = ctx.window.deadPitch;
    auto& moveRecorder = ctx.window.moveRecorder;
    auto& fellOut = ctx.window.fellOut;
    auto& prevBody = ctx.window.prevBody;
    auto& havePrevBody = ctx.window.havePrevBody;
    auto& tickBodyPrev = ctx.window.tickBodyPrev;
    auto& haveTickBodyPrev = ctx.window.haveTickBodyPrev;
    const auto& mp = ctx.window.mp;
    auto& mantleAnims = ctx.window.mantleAnims;
    auto& frameDt = ctx.window.frameDt;
    auto& mouseAccX = ctx.window.mouseAccX;
    auto& mouseAccY = ctx.window.mouseAccY;
    auto& mousePrevX = ctx.window.mousePrevX;
    auto& mousePrevY = ctx.window.mousePrevY;
    auto& fpsSince = ctx.window.fpsSince;
    auto& fpsFrames = ctx.window.fpsFrames;
    auto& netFollow = fr.netFollow;
    auto& netFollowEye = fr.netFollowEye;
    auto& netFollowAngles = fr.netFollowAngles;
    [[maybe_unused]] const auto& now = fr.now = SDL_GetTicksNS();
    [[maybe_unused]] const auto& dt = fr.dt = float(now - last) * 1e-9f;
    frameDt = std::min(dt, 0.1f);
    if (const char* at = std::getenv("IW2_SCREENSHOT_AT")) { // debug: one screenshot command after that many seconds in the window
        static double shotClock = 0.0;
        static bool shotDone = false;
        shotClock += double(dt);
        if (!shotDone && shotClock >= std::atof(at)) shotDone = true, pendingShot = Shot::Png;
    }
    if (renderer.edrOut) // the EDR headroom follows the display brightness
        renderer.edrWhite = game::toneWhite(SDL_GetFloatProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 1.0f));
    if (presentModeDirty) {
        presentModeDirty = false;
        const bool vsync = std::atoi(menuEnv.getCvar("r_swapInterval").c_str()) != 0 || std::atoi(menuEnv.getCvar("r_swapinterval").c_str()) != 0;
        SDL_GPUPresentMode pm = SDL_GPU_PRESENTMODE_VSYNC;
        if (!vsync) {
            if (SDL_WindowSupportsGPUPresentMode(dev, window, SDL_GPU_PRESENTMODE_IMMEDIATE)) pm = SDL_GPU_PRESENTMODE_IMMEDIATE;
            else if (SDL_WindowSupportsGPUPresentMode(dev, window, SDL_GPU_PRESENTMODE_MAILBOX)) pm = SDL_GPU_PRESENTMODE_MAILBOX;
        }
        if (!SDL_SetGPUSwapchainParameters(dev, window, composition, pm))
            std::cerr << "present mode: " << SDL_GetError() << "\n";
        std::cout << "present mode: " << (pm == SDL_GPU_PRESENTMODE_VSYNC ? "vsync" : pm == SDL_GPU_PRESENTMODE_IMMEDIATE ? "immediate" : "mailbox") << "\n";
    }
    // CL_CreateCmd 0x409da0: CL_AdjustAngles (0x409400), the key move, then CL_MouseMove (0x409720).
    input.setMouseMove(0, 0);
    // While a script link carries the player the whole view angle is interpolated between server frames, the look included (linkview.h).
    // A driven vehicle places the view itself (0x20000).
    [[maybe_unused]] const auto& linkLook = fr.linkLook = world && !netClient && !world->multiplayer() && world->playerHasLinkParent() && !(world->playerPmFlags() & 0x20000);
    if (!linkLook) linkView.flushHeld(cam.pitch, cam.yaw);
    {
        const auto cvf = [&](const char* n, float def) {
            const std::string v = menuEnv.getCvar(n);
            return v.empty() ? def : float(std::atof(v.c_str()));
        };
        // CL_AdjustAngles: speed = frame msec * 0.001, times cl_anglespeedkey while the +speed button is held (0x409401); without
        // +strafe, +right / +left turn by speed * cl_yawspeed (0x40942c), and +lookup / +lookdown pitch by speed * cl_pitchspeed.
        // It runs for every command, with no frozen-controls test. TODO(spec): [server side not read] whether the server applies
        // keyboard-turned angles while pm_flags 0x8000 is set (the mouse path below is stopped on the client).
        if (world && frontStack.empty()) {
            const float sp = frameDt * (input.speedHeld() ? cvf("cl_anglespeedkey", 1.5f) : 1.0f);
            const float kyaw = input.strafeHeld() ? 0.0f : sp * cvf("cl_yawspeed", 140.0f) * (input.turnLeft() - input.turnRight());
            const float kpitch = sp * cvf("cl_pitchspeed", 140.0f) * (input.lookDown() - input.lookUp());
            if (linkLook) linkView.hold(kpitch, kyaw); // the whole view angle is interpolated while linked (linkview.h)
            else cam.yaw += kyaw, cam.pitch = std::clamp(cam.pitch + kpitch, -89.0f, 89.0f);
        }
        // centerview (0x409240), also -mlook without cl_freelook (0x408b20): the view pitch goes back to level.
        if (input.takeCenterView(cvf("cl_freelook", 1.0f) != 0.0f) && world) cam.pitch = 0.0f;
        // CL_MouseMove 0x409720: m_filter averages this frame's sum with the previous one (* 0.5), else this frame's alone.
        float mx = mouseAccX, my = mouseAccY;
        if (cvf("m_filter", 0.0f) != 0.0f) mx = (mouseAccX + mousePrevX) * 0.5f, my = (mouseAccY + mousePrevY) * 0.5f;
        mousePrevX = mouseAccX, mousePrevY = mouseAccY;
        mouseAccX = mouseAccY = 0.0f;
        if ((mx != 0.0f || my != 0.0f) && world) {
            // CG_CalcFov 0x4ae8c0: look sensitivity is scaled by zoomSens = fovX / cg_fov (World::cgFov in single player), linear in degrees (0xf791c8, applied in
            // CL_MouseMove 0x409720). The base 0.15 deg per SDL count is kept on purpose: the exe turns raw counts into degrees as
            // count · sensitivity · m_yaw (default 5 · 0.022 = 0.11), but SDL's xrel is in window points, not raw device counts, so the
            // constant is a feel calibration for the macOS port rather than a spec value.
            const float zoomSens = std::clamp(cam.fovX43 / (world->multiplayer() ? 80.0f : world->cgFov()), 0.01f, 1.0f);
            // CL_MouseMove: the pitch change is dy * m_pitch (cvar, default 0.022; negative = inverted, set by the invert menus);
            // the base 0.15 stands for the default.
            // The base 0.15 deg/count stands for the default sensitivity 5 (cvar sensitivity 1..30 from the options menu).
            const float lookSens = uiCvars.count("sensitivity") ? std::clamp(float(std::atof(uiCvars["sensitivity"].c_str())), 1.0f, 30.0f) / 5.0f : 1.0f;
            float pitchScale = 1.0f;
            if (world)
                if (const auto it = world->cvars.find("m_pitch"); it != world->cvars.end()) pitchScale = float(std::atof(it->second.c_str())) / 0.022f;
            // pm_flags 0x8000 (freezecontrols or an absolute playerlinkto): the client mouse function returns before applying the delta
            // (0x409871); the multiplayer intermission (pm_type 5) takes no look either.
            if (!(world && world->playerControlsFrozen()) && !netControlsFrozen && !mpIntermissionView) {
                float dyaw = mx * 0.15f * lookSens * zoomSens, dpitch = my * 0.15f * lookSens * zoomSens * pitchScale;
                // Shell shock mouse (0x4b22c0): sensitivity scale and per-frame speed limits (degrees per second).
                if (world)
                    if (const game::ShockRecord* rec = world->shellShockRecord(); rec && rec->mouse) {
                        const auto& ss = world->shellShock();
                        const game::ShockMouse m = game::shockMouse(*rec, game::elapsedMs(cgNowMs(ctx), ss.startMs), ss.durationMs);
                        dyaw *= m.sensitivityScale, dpitch *= m.sensitivityScale;
                        if (m.maxYawSpeed > 0) dyaw = std::clamp(dyaw, -m.maxYawSpeed * frameDt, m.maxYawSpeed * frameDt);
                        if (m.maxPitchSpeed > 0) dpitch = std::clamp(dpitch, -m.maxPitchSpeed * frameDt, m.maxPitchSpeed * frameDt);
                    }
                // +strafe held: the x motion is the side move (round(mx * m_side), 0x4098ed), else the yaw. The y motion pitches the
                // view while +mlook or cl_freelook is on and +strafe is not held (0x4099ba..0x4099db), else it is the forward move
                // (-round(my * m_forward), 0x409a71).
                int side = 0, fwd = 0;
                if (input.strafeHeld()) side = int(std::lround(mx * cvf("m_side", 0.25f)));
                else if (linkLook) linkView.hold(0.0f, -dyaw);
                else cam.yaw -= dyaw;
                if ((input.mlookHeld() || cvf("cl_freelook", 1.0f) != 0.0f) && !input.strafeHeld()) {
                    if (linkLook) linkView.hold(dpitch, 0.0f);
                    else cam.pitch = std::clamp(cam.pitch + dpitch, -89.0f, 89.0f);
                }
                else fwd = -int(std::lround(my * cvf("m_forward", 0.25f)));
                input.setMouseMove(side, fwd);
            }
        }
    }
    // The F12 counter shows the frames of the last half second, so that it stays readable.
    ++fpsFrames;
    if (now - fpsSince >= 500000000ull) {
        fpsShown = int(double(fpsFrames) * 1e9 / double(now - fpsSince) + 0.5);
        fpsFrames = 0, fpsSince = now;
    }
    // The frame scale (time_slow) scales every Com_Frame msec (0x42eb70): player movement, weapon and view run at it too.
    [[maybe_unused]] const auto& simDt = fr.simDt = game::scaledFrameTime(dt, slowmo);
    last = now;
    [[maybe_unused]] auto& keys = fr.keys = SDL_GetKeyboardState(nullptr);
    // MP session state of the local client (docs/spec/mp-spectate.md): 2 spectator (pm_type 4), 3 intermission (pm_type 5);
    // neither is dead, whatever the health of the entity.
    [[maybe_unused]] const auto& mpSession = fr.mpSession = world && world->multiplayer() && !netClient ? world->mpSessionState(world->mpLocalClient()) : 0;
    [[maybe_unused]] const auto& mpFollow = fr.mpFollow = mpSession == 2 ? world->mpFollowing(world->mpLocalClient()) : -1;
    if (mpFollow < 0) hostFollowImp.reset();
    netControlsFrozen = false;
    // A network client is dead for the view by its health and the server's movement type (netgame::netViewDead): a spectator's
    // health is 0 whatever it did before, and must not make the camera orbit the body of the death or stop the mouse look.
    int netPmFlags = 0, netPmType = -1;
    if (netClient)
        if (const net::ClientSnapshot* fs = netClient->latest()) {
            const netgame::PsFields nf = netgame::readPs(fs->ps);
            netControlsFrozen = (nf.pmFlags & 0x8000) != 0;
            netPmFlags = nf.pmFlags, netPmType = nf.pmType;
        }
    mpIntermissionView = netClient ? ps.pmType == 5 : mpSession == 3; // network client: the server's pm_type (prediction keeps it)
    [[maybe_unused]] const auto& playerDead = fr.playerDead = world && world->player() && world->player()->obj->get("health").isNumber() &&
                            world->player()->obj->get("health").asInt() <= 0 && mpSession != 2 && mpSession != 3 &&
                            (!netClient || netgame::netViewDead(world->player()->obj->get("health").asInt(), netPmType, netPmFlags));
    // MP: a dead client's command asks for standing (docs/spec/mp.md "Client spawn"): the spawn clears the player
    // state's stance, and a client stance still prone or crouched from the death would bring it back with the first
    // command after the spawn. TODO(spec): where the MP cgame resets its client stance.
    if (playerDead && world->multiplayer()) input.setStance(0);
    // In a vehicle (pm_flags 0x20000) the player does not move by itself; the command drives the vehicle.
    [[maybe_unused]] const auto& inVehicle = fr.inVehicle = world && (world->playerPmFlags() & 0x20000);
    // On a turret (eFlags & 0x300) PmoveSingle skips the movement and PM_Weapon (0x50c918) and the view stays
    // inside the turret's arcs (PM_UpdateViewAngles 0x50b120).
    [[maybe_unused]] const auto& onTurret = fr.onTurret = world && world->playerOnTurret();
    if (onTurret) world->clampPlayerView(cam.pitch, cam.yaw);
    if (log::eventsEnabled() && world && world->player()) { // event lines of the own player's transitions (docs/logging.md)
        const int ws = pweapon.stateNumber();
        const log::PlayerSample sample{!playerDead && ps.pmType < 4, int(ps.stance), ps.onLadder, ps.mantling, onTurret, pweapon.name(), ws == 5 || ws == 7};
        for (const auto& l : playerWatch.update(sample, int64_t(SDL_GetTicks()))) log::event("player", l);
    }
    // This frame's usercmd buttons from the bound commands (CL_CmdButtons); weapon states 0x13 / 0x14 force aim.
    // freezecontrols (client +0x8630 → pm_flags 0x8000) and an open menu: no movement or button commands.
    [[maybe_unused]] const auto& controlsBlocked = fr.controlsBlocked = (!frontStack.empty() && !menuBypassesInput(ctx)) || netControlsFrozen || (world && world->controlsFrozen());
    if (netClient && netClient->latest() && netAdsReset.update(netgame::readPs(netClient->latest()->ps).pmType)) input.clearAds();
    [[maybe_unused]] auto& buttons = fr.buttons = controlsBlocked ? input.stanceButtons() : input.buttons(inVehicle, pweapon.stateNumber() == 0x13 || pweapon.stateNumber() == 0x14);
    if (static const bool wt = std::getenv("IW2_WEAPON_TRACE") != nullptr; wt) { // debug: own weapon state changes (docs/debug-flags.md)
        static std::string lastWt;
        char line[512];
        std::snprintf(line, sizeof line, "weapon=%s view=%s state=%d anim=%s clip=%d stock=%d offhand=%d cook=%d fuse=%d ads=%d buttons=%x blocked=%d",
                      pweapon.name().c_str(), pweapon.viewWeaponName().c_str(), pweapon.stateNumber(), pweapon.anim().c_str(), pweapon.clip(),
                      pweapon.stock(), int(pweapon.offhandActive()), int(pweapon.cooking()), pweapon.fuseMs() > 0 ? 1 : 0, int(pweapon.adsHeld()),
                      unsigned(buttons), int(controlsBlocked));
        if (lastWt != line) {
            log::tracef("weapon", "weapontrace rt=%llu t=%lld %s\n", (unsigned long long)(SDL_GetTicksNS() / 1000000), (long long)(world ? world->timeMs() : -1), line); // [server time]
            lastWt = line;
        }
    }
    // IW2_DEBUG_THROW=<seconds>[,<seconds>...]: holds the frag key for 150 ms from each real time (docs/debug-flags.md).
    if (static const char* dt = std::getenv("IW2_DEBUG_THROW"); dt && !controlsBlocked) {
        const double realS = double(SDL_GetTicksNS()) * 1e-9;
        for (const char* c = dt; *c; ) {
            const double at = std::atof(c);
            if (realS >= at && realS < at + 0.15) buttons |= game::Button::Frag;
            c = std::strchr(c, ',');
            if (!c) break;
            ++c;
        }
    }
    [[maybe_unused]] const auto& reloadPressed = fr.reloadPressed = (buttons & game::Button::Reload) && !(prevButtons & game::Button::Reload);
    prevButtons = buttons;
    if (world) {
        game::World::PlayerCommand pc;
        pc.forward = controlsBlocked ? 0 : input.forwardMove();
        pc.right = controlsBlocked ? 0 : input.rightMove();
        pc.buttons = buttons;
        // freezecontrols blocks movement and firing (pm_flags 0x8000) but the script still sees the held buttons (briefing 'fire to skip').
        pc.rawButtons = (frontStack.empty() && world->controlsFrozen()) ? input.buttons(inVehicle, false) : 0u;
        pc.viewAngles = {linkView.cmdPitch(cam.pitch), linkView.cmdYaw(cam.yaw), 0};
        pc.stance = ps.stance == game::Stance::Prone ? 2 : ps.stance == game::Stance::Crouch ? 1 : 0;
        pc.viewHeight = ps.viewHeight;
        pc.onGround = ps.onGround;
        pc.weaponState = pweapon.stateNumber();
        pc.grenadeFuseMs = pweapon.fuseMs();
        pc.lean = ps.lean;
        pc.adsFrac = pweapon.adsFrac();
        world->setPlayerCommand(pc);
    }
    // Network game (docs/spec/net.md section 10): this frame's user command goes to the server; the view is the
    // newest snapshot's player state with the unacknowledged commands run again (prediction). On a turret the
    // command carries no move: the server aims and fires the turret from its angles and buttons.
    auto sendNetCommand = [&](float forward, float right) {
        if (!netClient || netClient->state() < net::ClientState::Primed) return;
        const int64_t nowNet = netNowMs();
        // The selected weapon as its number in the weapon list configstring (docs/spec/net.md section 13).
        int weaponByte = 0;
        for (int wi = 1; wi <= netgame::kWeaponConfigstringCount && !weaponSelect.empty(); ++wi)
            if (netgame::weaponNameFromList(netClient->configstrings, wi) == weaponSelect) {
                weaponByte = wi;
                break;
            }
        // The view the server set (delta_angles, docs/spec/net.md section 10 "View angles"): the drawn view is
        // the command's angles plus the delta, so a new delta turns the view by its change and the commands go
        // out without it.
        if (const net::ClientSnapshot* s0 = netClient->latest()) {
            const netgame::PsFields f0 = netgame::readPs(s0->ps);
            const int dp = int16_t((f0.deltaAngles[0] - netDeltaApplied[0]) & 0xffff);
            const int dy = int16_t((f0.deltaAngles[1] - netDeltaApplied[1]) & 0xffff);
            cam.pitch = std::clamp(cam.pitch + float(dp) * 360.0f / 65536.0f, -89.0f, 89.0f);
            cam.yaw += float(dy) * 360.0f / 65536.0f;
            for (int k = 0; k < 3; ++k) netDeltaApplied[k] = f0.deltaAngles[k];
        }
        const auto kv = netgame::kickedView(cam.pitch, cam.yaw, netKick = recoil.viewKick());
        net::UserCmd uc = netgame::makeUserCmd(netClient->commandTime(nowNet), buttons, forward, right, kv[0], kv[1], weaponByte);
        for (int k = 0; k < 3; ++k) uc.angles[k] = (uc.angles[k] - netDeltaApplied[k]) & 0xffff;
        netClient->sendCommand(uc, nowNet);
        if (const net::ClientSnapshot* snap = netClient->latest()) {
            const netgame::PsFields f = netgame::readPs(snap->ps);
            // The prediction runs the commands with this client's own weapon state, as the server does with its copy.
            const netgame::WeaponMove wm = netgame::weaponMoveOf(pweapon); // the same inputs the server uses
            // Following another client (killcam): its player state as sent, none of our commands run on it.
            // A new connection or gamestate (map change, restart): the prediction starts afresh with the new
            // level's commands, and so does the event sequence handled.
            if (netPredictorFor != std::make_pair<const net::GameClient*, int>(netClient.get(), int(netClient->gamestates))) {
                netPredictorFor = {netClient.get(), netClient->gamestates};
                netAdsReset.reset();
                netPredictor.reset();
                netPredictedWeapon.clear();
                netPredictedTurret.clear();
                netWeaponSnapshot = -1;
                lastEventSeq = 0;
            }
            // The weapon against the acknowledged player state, once per snapshot: rebuilt from the server's
            // state when the prediction differs (docs/spec/net.md section 10 "Predicted weapon").
            if (snap->messageNum != netWeaponSnapshot && world->player()) {
                netWeaponSnapshot = snap->messageNum;
                if (!netgame::RemoteView::following(*snap)) {
                    game::Inventory& inv = world->inventory(*world->player());
                    netPredictedWeapon.snapshot(f, netgame::weaponNameFromList(netClient->configstrings, f.weapon), pweapon, inv.clip, inv.ammo);
                }
            }
            // Every frame from the newest snapshot again (CG_PredictPlayerState, 0x4deae0): the same commands give
            // the same states and event numbers, so an event is handled once; a correction is drawn away.
            netDrawNowMs = nowNet;
            ps = netPredictor.predict(world->collision(), f,
                                      netgame::RemoteView::following(*snap) ? std::vector<net::UserCmd>{}
                                                                            : netClient->commandsAfter(f.commandTime),
                                      &wm, nowNet, world->player() ? world->player()->number : -1);
            if (netgame::viewInputIgnored(f.pmType)) cam.pitch = f.viewangles[0], cam.yaw = f.viewangles[1]; // the server's angles
        }
    };
    aimSpreadBeforeCmd = ps.aimSpread; // ClientThink keeps ps+0x5b0 / 255 at client +0x8670 (0x4e7c7d) before Pmove; the shot's spread reads that (0x531c85)
    // PmoveSingle drops the mantle hint flag at the start of every step, whatever the move type (MP 0x51aab5); only the
    // mantle check of the walking move sets it again, so a turret, a vehicle, a link or the free camera shows no hint.
    ps.mantleFlags &= ~8u;
    // The player-state events of the step just moved (ps+0x80 ring; only the last 4 are kept): sounds and fall damage, the view
    // step, the client stance of the events 0x8c..0x8e and the invalid-command hint of a blocked rise. One place for the
    // walking and the script-linked move, so a linked step leaves nothing in the ring for the first step after the unlink.
    auto handlePlayerEvents = [&]() {
        if (!world) return;
        game::forEachNewPlayerEvent(ps, lastEventSeq, [&](int ev, int parm) {
            world->applyPlayerEvent(ev, parm);
            if (ev == 0x8f) viewImp.step(parm, cgNowMs(ctx)); // CG_EntityEvent 0x4bac84
            if (ev >= 1 && ev <= 0x45) playerWatch.footstep(int(ps.stance)); // the footstep summary (docs/logging.md)
            input.stanceEvent(ev); // the wish follows the event, so a blocked rise or a forbidden stance is not asked for again
            // Events 0x8d / 0x8e with parm 1 / 2 (the blocked stance changes of 0x509d10): the hint states 4 / 5 (0x4ba880).
            if (const int hint = game::InvalidCmdHint::stateForStanceEvent(ev, parm)) setInvalidCmd(ctx, hint, cgNowMs(ctx));
            if (ev == 0x95) input.clearAds(); // 0x4dd090 (the prone aim cancel): the cgame clears the toggled aim (0x4bafbc)
        });
    };
    if (onTurret) {
        // The eye is the turret's tag_player (0x4e8b70); the turret code places the player behind it.
        game::Vec3 eye;
        const script::Vec3 po = world->player()->obj->get("origin").asVector();
        float tp = 0, ty = 0;
        playerTurretPose.reset();
        if (world->playerTurretAnglesFor({cam.pitch, cam.yaw, 0}, tp, ty)) {
            playerTurretPose = std::make_pair(tp, ty);
            if (world->playerTurretEyeAt(tp, ty, eye)) cam.pos = {eye[0], eye[1], eye[2]};
        } else if (world->playerTurretEye(eye)) {
            cam.pos = {eye[0], eye[1], eye[2]};
        }
        ps.origin = {po[0], po[1], po[2]};
        ps.velocity = {0, 0, 0};
        if (netClient) sendNetCommand(0.0f, 0.0f);
    } else if (inVehicle) {
        // The view turns with the vehicle's tag_body (cgame 0x4aeb60, cg_viewVehicleInfluence 1): the view axes
        // times Bprevᵀ·Bcur; the pitch always follows, the yaw only while pm_flags 0x40000 is set.
        std::array<game::Vec3, 3> body;
        if (world->playerVehicleBodyAxis(body)) {
            if (haveTickBodyPrev) { // the body axes between the last two server frames, re-orthonormalized
                for (size_t i = 0; i < 3; ++i)
                    for (size_t j = 0; j < 3; ++j) body[i][j] = tickBodyPrev[i][j] + (body[i][j] - tickBodyPrev[i][j]) * lerpFrac;
                auto norm = [](game::Vec3& v) {
                    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                    if (l > 0) v = {v[0] / l, v[1] / l, v[2] / l};
                };
                norm(body[0]);
                const float d = body[1][0] * body[0][0] + body[1][1] * body[0][1] + body[1][2] * body[0][2];
                body[1] = {body[1][0] - d * body[0][0], body[1][1] - d * body[0][1], body[1][2] - d * body[0][2]};
                norm(body[1]);
                body[2] = {body[0][1] * body[1][2] - body[0][2] * body[1][1], body[0][2] * body[1][0] - body[0][0] * body[1][2],
                           body[0][0] * body[1][1] - body[0][1] * body[1][0]};
            }
            if (!havePrevBody) prevBody = body;
            float d[3][3], v[3][3], m[3][3];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) {
                    d[i][j] = 0;
                    for (int k = 0; k < 3; ++k) d[i][j] += prevBody[size_t(k)][size_t(i)] * body[size_t(k)][size_t(j)];
                }
            const Vec3 f = cam.forward(), r = cam.right(), u = cross(r, f);
            const float rows[3][3] = {{f.x, f.y, f.z}, {-r.x, -r.y, -r.z}, {u.x, u.y, u.z}};
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) {
                    v[i][j] = rows[i][j];
                    m[i][j] = 0;
                }
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    for (int k = 0; k < 3; ++k) m[i][j] += v[i][k] * d[k][j];
            cam.pitch = std::clamp(-std::atan2(m[0][2], std::sqrt(m[0][0] * m[0][0] + m[0][1] * m[0][1])) * 180.0f / float(M_PI), -89.0f, 89.0f);
            if (world->playerPmFlags() & 0x40000) cam.yaw = std::atan2(m[0][1], m[0][0]) * 180.0f / float(M_PI);
            prevBody = body;
            havePrevBody = true;
        }
        const script::Vec3 po = world->player()->obj->get("origin").asVector();
        const script::Vec3 pl{prevPlayerO[0] + (po[0] - prevPlayerO[0]) * lerpFrac, prevPlayerO[1] + (po[1] - prevPlayerO[1]) * lerpFrac,
                              prevPlayerO[2] + (po[2] - prevPlayerO[2]) * lerpFrac};
        cam.pos = {pl[0], pl[1], pl[2] + 60.0f}; // stand view height 60 in a vehicle (0x509d10), at the interpolated origin
        camLinkLerp = true;
        camLinkHeight = 60.0f;
        ps.origin = {po[0], po[1], po[2]};
        ps.velocity = {0, 0, 0};
    } else if (world && world->playerHasLinkParent()) {
        // Linked by script (pm_type 1): the link places the player (src/game/playerlink.cpp); no own movement. PmoveSingle still
        // runs its linked branch (0x50c881): aim command and fraction, stance and view height, lean, hold breath (game::playerMove
        // with ps.pmType 1, docs/spec/pmove.md "Linked player").
        const script::Vec3 po = world->player()->obj->get("origin").asVector();
        ps.origin = {po[0], po[1], po[2]};
        ps.velocity = {0, 0, 0};
        havePrevBody = false;
        {
            game::PlayerInput in;
            in.stanceHeld = (buttons & game::Button::StanceHeld) != 0;
            in.stance = (buttons & game::Button::Prone) ? game::Stance::Prone
                        : (buttons & game::Button::Crouch) ? game::Stance::Crouch : game::Stance::Stand;
            in.leanLeft = (buttons & game::Button::LeanLeft) != 0 && !(world->playerPmFlags() & 0x2000000u);
            in.leanRight = (buttons & game::Button::LeanRight) != 0 && !(world->playerPmFlags() & 0x4000000u);
            in.yaw = cam.yaw;
            in.pitch = cam.pitch;
            in.dead = playerDead;
            ps.pmType = world->playerPmType();
            in.controlsFrozen = world->playerControlsFrozen();
            in.stanceDisallow = world->playerPmFlags() & game::kStanceDisallowMask; // allowstand / allowcrouch / allowprone(false)
            in.adsHeld = (buttons & game::Button::Ads) != 0;
            in.adsAllowed = pweapon.adsAllowed();
            in.adsFrac = pweapon.adsFrac();
            in.weaponState = pweapon.stateNumber();
            in.holdBreathHeld = !controlsBlocked && (buttons & game::Button::HoldBreath) != 0;
            {
                const std::string ret = pweapon.field("adsOverlayReticle");
                breathWeapon = pweapon.equipped() && !ret.empty() && ret != "none" && pweapon.field("weaponClass") != "item";
                in.breathWeapon = breathWeapon;
            }
            game::MoveParams lmp = mp;
            if (world->player()) lmp.passEntity = world->player()->number;
            if (pweapon.equipped()) {
                auto n = [&](const char* k) { return pweapon.number(k); };
                lmp.hipSpread = {n("hipSpreadStandMin"), n("hipSpreadDuckedMin"), n("hipSpreadProneMin"), n("hipSpreadMax"),
                                 n("hipSpreadDuckedMax"), n("hipSpreadProneMax"), n("hipSpreadDecayRate"), n("hipSpreadFireAdd"),
                                 n("hipSpreadTurnAdd"), n("hipSpreadMoveAdd"), n("hipSpreadDuckedDecay"), n("hipSpreadProneDecay")};
            }
            if (scene.collision) game::playerMove(world->collision(), ps, in, std::min(simDt, 0.1f), lmp);
            ps.origin = {po[0], po[1], po[2]}; // the link's placement, whatever the step did
            ps.velocity = {0, 0, 0};
            handlePlayerEvents(); // the 0x8c / 0x8d of a replaced stance request (a prone key while linked)
            world->setPlayerPmFlag(0x4000, ps.holdingBreath);
            world->setPlayerPmFlag(1, ps.stance == game::Stance::Prone);
            world->setPlayerPmFlag(2, ps.stance == game::Stance::Crouch);
        }
        cam.pos = {po[0], po[1], po[2] + ps.viewHeight};
        camLinkLerp = true;
        camLinkHeight = ps.viewHeight;
    } else if (walk && world) {
        camLinkLerp = false;
        if (havePrevBody) { // just got out: continue from where the vehicle code put the player (tag_detach)
            const script::Vec3 po = world->player()->obj->get("origin").asVector();
            ps.origin = {po[0], po[1], po[2]};
        }
        havePrevBody = false;
        game::PlayerInput in;
        in.forward = controlsBlocked ? 0.0f : float(input.forwardMove()) / 127.0f;
        if (const char* df = std::getenv("IW2_DEBUG_FORWARD"); df && !controlsBlocked) { // debug: "forward[,yaw deg/s]" holds forward and turns
            in.forward = float(std::atof(df));
            if (const char* c = std::strchr(df, ',')) cam.yaw += float(std::atof(c + 1)) * std::min(simDt, 0.1f);
        }
        in.right = controlsBlocked ? 0.0f : float(input.rightMove()) / 127.0f;
        in.jump = (buttons & game::Button::Jump) != 0;
        in.stanceHeld = (buttons & game::Button::StanceHeld) != 0; // 0x2000 (0x50a1f5)
        in.stance = (buttons & game::Button::Prone) ? game::Stance::Prone
                    : (buttons & game::Button::Crouch) ? game::Stance::Crouch : game::Stance::Stand;
        // allowleanleft/right(false) set pm_flags 0x2000000/0x4000000, which cancel the lean (0x50ae13).
        in.leanLeft = (buttons & game::Button::LeanLeft) != 0 && !(world->playerPmFlags() & 0x2000000u);
        in.leanRight = (buttons & game::Button::LeanRight) != 0 && !(world->playerPmFlags() & 0x4000000u);
        in.yaw = cam.yaw;
        in.dead = playerDead;
        // ps+4 (ClientThink 0x4e7bc0: noclip 2, ufo 3, linked 1, dead 4 + linked), ps+0xc & 0x8000 and ps+0x7c & 0x20300 for the lean gates (0x50ade0).
        ps.pmType = world->playerPmType(); // noclip 2, ufo 3, else by health and link: 0 / 1 / 4 / 5
        in.controlsFrozen = world->playerControlsFrozen();
        in.stanceDisallow = world->playerPmFlags() & game::kStanceDisallowMask; // allowstand / allowcrouch / allowprone(false)
        in.eFlagsNoLean = inVehicle || world->playerOnTurret();
        in.turretBits = world->playerTurretBits(); // the stance of the turret (0x509e12)
        in.adsHeld = (buttons & game::Button::Ads) != 0;
        in.adsAllowed = pweapon.adsAllowed();
        in.weaponState = pweapon.stateNumber();
        in.holdBreathHeld = !controlsBlocked && (buttons & game::Button::HoldBreath) != 0;
        {
            const std::string ret = pweapon.field("adsOverlayReticle");
            breathWeapon = pweapon.equipped() && !ret.empty() && ret != "none" && pweapon.field("weaponClass") != "item";
            in.breathWeapon = breathWeapon;
        }
        // Fixed 20 Hz-style substeps keep movement stable at any frame rate.
        float remaining = netClient ? 0.0f : std::min(simDt, 0.1f); // network game: predicted below
        // MP: intermission does not move; a following spectator shows the target's view (below); a free spectator flies with
        // the spectator move (pm_type 4), speed 400 with free look allowed, else 0, times player_spectateSpeedScale.
        if (mpSession == 3 || mpFollow >= 0) remaining = 0.0f;
        // With a running level the player clips against the world and its solid entities (brush models,
        // actors) like G_Trace in the original pmove (0x507b00 → 0x4db7f0 → 0x44bf00), skipping itself.
        // A multiplayer map moves with the MP dvar defaults (docs/spec/mp-pmove.md).
        game::MoveParams pmp = world && world->multiplayer() ? game::multiplayerMoveParams() : mp;
        if (world && world->player()) pmp.passEntity = world->player()->number;
        pmp.mantle = &mantleAnims;
        if (mpSession == 2) {
            pmp.mpSpectator = true;
            pmp.spectateSpeed = world->mpSpectateAllowed(world->mpLocalClient(), 4) ? 400.0f : 0.0f;
            const std::string sss = menuEnv.getCvar("player_spectateSpeedScale");
            pmp.spectateSpeedScale = sss.empty() ? 2.0f : std::clamp(float(std::atof(sss.c_str())), 0.0f, 20.0f);
            pmp.traceMask = 0x800811u;
        }
        // The weapon's moveSpeedScale (weapon def +0x264) scales the walk (0x508140).
        if (pweapon.equipped()) pmp.weaponSpeedScale = pweapon.number("moveSpeedScale");
        if (world && world->shellShockRecord()) { // usercmd 0x800 (0x409c82): cgame flag 0x621560 = shock running (0x4b24db)
            const auto& ss = world->shellShock();
            const int64_t el = world->timeMs() - ss.startMs; // [server time] pmove input, simulation
            pmp.shellShockSlow = ss.startMs != 0 && el >= 0 && el < ss.durationMs;
        }
        if (pweapon.equipped()) {
            auto n = [&](const char* k) { return pweapon.number(k); };
            pmp.hipSpread = {n("hipSpreadStandMin"), n("hipSpreadDuckedMin"), n("hipSpreadProneMin"), n("hipSpreadMax"),
                             n("hipSpreadDuckedMax"), n("hipSpreadProneMax"), n("hipSpreadDecayRate"), n("hipSpreadFireAdd"),
                             n("hipSpreadTurnAdd"), n("hipSpreadMoveAdd"), n("hipSpreadDuckedDecay"), n("hipSpreadProneDecay")};
        }
        in.pitch = cam.pitch;
        in.adsFrac = pweapon.adsFrac();
        const game::CollisionWorld& pcw = world ? world->collision() : *scene.collision; // null reference only in the front end, where it is unused
        float pmoveChunkLeft = 0; // Pmove (0x50cc10) runs one PmoveSingle per usercmd of up to 66 ms: the dead move's fixed speed drop (0x508a10) is per such step
        while (remaining > 0 && scene.collision) {
            const float step = std::min(remaining, 1.0f / 60.0f);
            pmp.deadSpeedStep = pmoveChunkLeft <= 0;
            if (pmp.deadSpeedStep) pmoveChunkLeft = 0.066f;
            pmoveChunkLeft -= step;
            game::RecordedMove rec{ps, {}, in, step, pmp, pcw.entityClips()};
            game::playerMove(pcw, ps, in, step, pmp);
            // Mantle stance events (0x8d crouch, 0x8c stand) set the client stance.
            if (ps.stanceEvent >= 0) input.setStance(ps.stanceEvent);
            rec.after = ps;
            moveRecorder.add(std::move(rec));
            remaining -= step;
        }
        sendNetCommand(in.forward, in.right);
        if (world) {
            for (const game::KnockbackHit& hit : world->takePlayerKnockbacks()) game::applyKnockback(ps, hit, world->cvarFloat("g_knockback", 1000.0f));
            world->setPlayerPmFlag(0x4000, ps.holdingBreath); // hold breath, read by the HUD hint
            // Stance bits the HUD stance icon reads (pm_flags & 3, 0x4a80f0): 1 prone, 2 ducked.
            world->setPlayerPmFlag(1, ps.stance == game::Stance::Prone);
            world->setPlayerPmFlag(2, ps.stance == game::Stance::Crouch);
        }
        // The step's player-state events (footsteps, landings, stance events).
        handlePlayerEvents();
        // Nothing under the player for 4000 units: it fell out of the world. Keep the moves that led there.
        if (!fellOut && (world || scene.collision)) {
            const game::TraceResult under = pcw.trace(ps.origin, {ps.origin[0], ps.origin[1], ps.origin[2] - 4000}, {0, 0, 0},
                                                      {0, 0, 0}, pmp.traceMask, pmp.passEntity);
            if (under.fraction == 1 && !under.startSolid) {
                fellOut = true;
                if (moveRecorder.write("pmove_replay.bin"))
                    std::cout << "player fell out of the world; wrote pmove_replay.bin (iw2game <main> <map> --replay pmove_replay.bin)\n";
            }
        }
        // PM_Weapon (0x4dfce0): crawling or meleeing keeps the aim spread at its maximum.
        if ((ps.stance == game::Stance::Prone && (in.forward != 0 || in.right != 0)) || pweapon.stateNumber() == 10 ||
            pweapon.stateNumber() == 11)
            ps.aimSpread = 255.0f;
        cam.yaw = game::mantleClampYaw(ps, cam.yaw); // the view yaw cap while mantling (0x525b60)
        // The prone cap's view turn (viewYawCorrection) belongs to the view; a network game moves it into delta_angles
        // on the server, and the prediction starts each frame without it.
        if (!netClient) cam.yaw += ps.viewYawCorrection;
        ps.viewYawCorrection = 0;
        cam.yaw = game::proneClampYaw(ps, cam.yaw); // the prone view yaw cap (bg_prone_yawcap, docs/spec/mp-pmove.md "Prone body")
        cam.pos = {ps.origin[0], ps.origin[1], ps.origin[2] + ps.viewHeight};
        if (netClient && netClient->latest()) { // the remaining part of a prediction correction (cg_errorDecay)
            const game::Vec o = netPredictor.drawOrigin(netDrawNowMs);
            cam.pos = {o[0], o[1], o[2] + ps.viewHeight};
            // IW2_PRED_TRACE=1: the own player's prediction per rendered frame (docs/debug-flags.md).
            if (static const bool predTrace = std::getenv("IW2_PRED_TRACE") != nullptr; predTrace) {
                static int64_t lastRealMs = 0;
                const int64_t realMs = int64_t(SDL_GetTicksNS() / 1000000);
                const net::ClientSnapshot& sn = *netClient->latest();
                const netgame::PsFields sf = netgame::readPs(sn.ps);
                const net::UserCmd* lc = netClient->lastCommand();
                const net::ClientSnapshot *ia = nullptr, *ib = nullptr;
                float ifrac = 0;
                const int rtime = int(netDrawnTime);
                const bool interp = netClient->interpolation(netDrawnTime, ia, ib, ifrac);
                const std::vector<net::UserCmd> replay = netClient->commandsAfter(sf.commandTime);
                log::tracef("pred", "predtrace rt=%lld dt=%lld now=%lld cmd=%d snap=%d msg=%d ack=%d srv=%.2f,%.2f,%.2f pred=%.2f,%.2f,%.2f "
                            "miss=%.2f draw=%.2f,%.2f,%.2f render=%d frac=%.2f replay=%d first=%d fwd=%d snaps=%d dropped=%d yaw=%.1f pitch=%.1f%s\n",
                            (long long)realMs, (long long)(lastRealMs ? realMs - lastRealMs : 0), (long long)netDrawNowMs,
                            lc ? lc->serverTime : 0, sn.serverTime, sn.messageNum, sf.commandTime, double(sf.origin[0]),
                            double(sf.origin[1]), double(sf.origin[2]), double(ps.origin[0]), double(ps.origin[1]),
                            double(ps.origin[2]), double(netPredictor.lastMiss()), double(o[0]), double(o[1]), double(o[2]),
                            rtime, double(ifrac), int(replay.size()), replay.empty() ? 0 : replay.front().serverTime,
                            lc ? int(lc->forwardmove) : 0, netClient->snapshots, netClient->droppedSnapshots,
                            double(cam.yaw), double(cam.pitch),
                            interp ? "" : " nointerp");
                lastRealMs = realMs;
            }
        }
        if (netFollow) { // network killcam: the followed client's view the server sent (0x80f6916)
            cam.pos = {netFollowEye[0], netFollowEye[1], netFollowEye[2]};
            cam.pitch = netFollowAngles[0];
            cam.yaw = netFollowAngles[1];
        }
        if (mpFollow >= 0) { // following: the target's view (its player state is copied over the spectator's, 0x80f6916)
            script::Vec3 eye, ang;
            if (world->mpClientViewLerp(mpFollow, lerpFrac, eye, ang)) { // between server frames on the render time
                cam.pos = {eye[0], eye[1], eye[2]};
                cam.pitch = ang[0];
                cam.yaw = ang[1];
                // On a map turret: the gun is aimed by this view and the view jitters while it fires, as in the
                // followed client's own view (docs/spec/mp-spectate.md "The view of a turret user").
                // The followed state's first-person offsets (MP 0x4cee10, as for the network follower's camera in
                // killcamCamera): its bob, landing dip and step offset, lean and eye floor, from its view state between
                // the two frames (0x4de7c0) and its player state's events. Not on a turret (0x4cee2c).
                game::MpViewState fvs;
                game::MpEventRing fring;
                int fspawn = 0;
                if (world->mpClientViewStateLerp(mpFollow, lerpFrac, fvs, fring, &fspawn) && !world->mpClientTurretView(mpFollow, ang).valid) {
                    const std::string& vw = fvs.viewWeapon.empty() ? fvs.weapon : fvs.viewWeapon;
                    const float xy = std::sqrt(fvs.velocity[0] * fvs.velocity[0] + fvs.velocity[1] * fvs.velocity[1]);
                    const auto vb = game::viewBob(fvs.bobCycle, xy, fvs.viewHeightTarget, fvs.adsFrac,
                                                  vw.empty() ? 0.0f : killcamNumber(ctx, vw, "adsViewBobMult"));
                    bobAngles = {vb[2], vb[3]};
                    cam.pos = cam.pos + Vec3{0, 0, vb[0]} + cam.right() * vb[1];
                    const game::MoveParams mpm = game::multiplayerMoveParams();
                    hostFollowImp.update(mpFollow, fspawn, fring.sequence, fring.events, fring.parms, cgNowMs(ctx), mpm.fallDamageMinHeight,
                                         mpm.fallDamageMaxHeight);
                    const float dz = hostFollowImp.zOffset(cgNowMs(ctx));
                    cam.pos.z += dz;
                    const Vec3 beforeLean = cam.pos;
                    const auto lp = game::followViewLean({cam.pos.x, cam.pos.y, cam.pos.z}, cam.yaw, fvs.lean, eye[2] - fvs.viewHeight);
                    cam.pos = {lp[0], lp[1], lp[2]};
                    static const bool offTrace = std::getenv("IW2_FOLLOW_TRACE") != nullptr; // tests/iw2view_followcam.sh
                    if (offTrace)
                        log::tracef("follow", "fwoff net=0 bob=%.3f,%.3f impulse=%.3f lean=%.3f\n", double(vb[0]), double(vb[1]), double(dz),
                                    double(std::hypot(cam.pos.x - beforeLean.x, cam.pos.y - beforeLean.y)));
                } else {
                    bobAngles = {0, 0};
                }
                if (const auto tv = world->mpClientTurretView(mpFollow, ang); tv.valid) {
                    cam.pos = {tv.origin[0], tv.origin[1], tv.origin[2]};
                    followTurretPose = {tv.turretEntity, tv.aim[0], tv.aim[1], renderFrameNo};
                    if (tv.firing && menuEnv.getCvar("cl_paused") != "1") {
                        const game::V3 j = game::turretViewJitter(tv.vertJitter, tv.horizJitter, turretJitterSeed);
                        cam.pitch += j[0];
                        cam.yaw += j[1];
                    }
                }
                static const bool followTrace = std::getenv("IW2_FOLLOW_TRACE") != nullptr; // tests/iw2view_followsmooth.sh
                if (followTrace)
                    log::tracef("follow", "fwtrace frame=%lld t=%lld lerp=%.3f client=%d pos=%.3f,%.3f,%.3f ang=%.3f,%.3f turret=%d aim=%.3f,%.3f\n",
                                static_cast<long long>(renderFrameNo), static_cast<long long>(world->timeMs()), double(lerpFrac), mpFollow, // [server time]
                                double(cam.pos.x), double(cam.pos.y), double(cam.pos.z), double(cam.pitch), double(cam.yaw),
                                followTurretPose.frame == renderFrameNo ? followTurretPose.entity : -1,
                                double(followTurretPose.pitch), double(followTurretPose.yaw));
            }
        }
        // Dead view (cgame 0x4ae2f5: pm_type ≥ 4): pitch −15, roll 40, yaw the player state's dead yaw (ps+0x10c, read at
        // 0x4ae314 as snapshot +0x114). The writer is LookAtKiller (0x527cd0, from player death): the yaw towards the killer, truncated
        // (World::playerDeadYaw, tests/test_deadyaw.cpp).
        // The command's view angles are not applied while dead (0x50b12b), so the yaw stays where it was.
        // MP instead: a dead movement type (6 / 7) turns the third-person view on (0x4cfcb0 in the MP executable) and the
        // camera orbits behind the body (applied below, after the lean; docs/spec/mp-spectate.md "Dead view").
        const bool mpDeadThirdPerson = playerDead && world && world->multiplayer();
        if (playerDead) {
            if (!wasDead) deadYaw = world->playerDeadYaw() ? *world->playerDeadYaw() : cam.yaw; // ps+0x10c (0x4ae314)
            if (!wasDead) deadPitch = cam.pitch; // the view angles stay those of the death (0x50b12b)
            if (!mpDeadThirdPerson) {
                cam.yaw = deadYaw;
                cam.pitch = -15.0f;
                cam.roll = 40.0f;
            } else {
                cam.roll = 0;
            }
        } else {
            cam.roll = 0;
        }
        wasDead = playerDead;
        // Camera bob (0x4ae290): up by the bob wave, sideways along the right vector (pitch/yaw/roll of the view).
        // Landing dip (0xf790a0, viewImp.land), step offset and the minimum eye height (origin z + 8, 0x592010; applied below)
        // are implemented; the damage kick is applied to the view angles further down (0x4ae371).
        // While dead the minimum does not apply: the pm_type >= 4 branch (0x4ae2fa) returns right after setting the dead view (0x4ae31a), before 0x4ae775.
        // A host that follows another client got that client's offsets above; its own spectator state adds none.
        if (!playerDead && mpFollow < 0) {
            const float xy = std::sqrt(ps.velocity[0] * ps.velocity[0] + ps.velocity[1] * ps.velocity[1]);
            const auto vb = game::viewBob(ps.bobCycle, xy, ps.viewHeightTarget, pweapon.adsFrac(), pweapon.number("adsViewBobMult"));
            bobAngles = {vb[2], vb[3]};
            const Vec3 rgt = cam.right();
            cam.pos = cam.pos + Vec3{0, 0, vb[0]} + rgt * vb[1];
            if (world) {
                if (ps.landSeq != lastLandSeq) { // a landing (cgame 0x4bab6e / 0x4bab15: the own client's fall event)
                    lastLandSeq = ps.landSeq;
                    const game::MoveParams lp = world->multiplayer() ? game::multiplayerMoveParams() : game::MoveParams{};
                    viewImp.land(ps.landHeight, ps.landDamage, cgNowMs(ctx), lp.fallDamageMinHeight, lp.fallDamageMaxHeight);
                }
                cam.pos.z += viewImp.landOffset(cgNowMs(ctx)); // 0x4ae6c7
                cam.pos.z -= viewImp.stepOffset(cgNowMs(ctx)); // 0x4addb0 (step event 0x8f)
            }
        }
        // Lean moves the view origin sideways and down (0x4ae770); the view itself does not roll.
        if (mpFollow < 0) {
            const game::Vec lo = game::leanOffset(cam.yaw, ps.lean);
            cam.pos = cam.pos + Vec3{lo[0], lo[1], lo[2]};
            if (!playerDead) cam.pos.z = std::max(cam.pos.z, game::ViewImpulses::minEyeZ(ps.origin[2])); // 0x4ae775
        }
        if (mpDeadThirdPerson) { // MP 0x4ce890: cg_thirdPersonRange 120, cg_thirdPersonAngle 0, box +-4, mask 0x811
            const int pass = pmp.passEntity;
            const game::ThirdPersonView tv = game::thirdPersonView(
                {cam.pos.x, cam.pos.y, cam.pos.z}, deadPitch, deadYaw, 0.0f, deadYaw, 120.0f, 0.0f,
                [&](const game::Vec& a, const game::Vec& b, const game::Vec& mn, const game::Vec& mx) {
                    return pcw.trace(a, b, mn, mx, game::kThirdPersonMask, pass);
                });
            cam.pos = {tv.origin[0], tv.origin[1], tv.origin[2]};
            cam.pitch = tv.pitch, cam.yaw = tv.yaw, cam.roll = tv.roll;
        }
    } else {
        const float speed = (keys[SDL_SCANCODE_LSHIFT] ? 1200.0f : 350.0f) * dt;
        Vec3 move;
        if (keys[SDL_SCANCODE_W]) move = move + cam.forward();
        if (keys[SDL_SCANCODE_S]) move = move + cam.forward() * -1.0f;
        if (keys[SDL_SCANCODE_D]) move = move + cam.right();
        if (keys[SDL_SCANCODE_A]) move = move + cam.right() * -1.0f;
        if (keys[SDL_SCANCODE_SPACE]) move = move + Vec3{0, 0, 1};
        if (keys[SDL_SCANCODE_C]) move = move + Vec3{0, 0, -1};
        cam.pos = cam.pos + normalize(move) * speed;
    }
    mantleHint = (ps.mantleFlags & 8) != 0;

    hudAimSpread = ps.aimSpread; // on every branch: the crosshair of a linked player too
    hudViewHeight = ps.viewHeight;
    if (world && world->player() && pendingF10) {
        pendingF10 = false;
        world->cheatGodCycle(); // god on -> demigod on -> off
    }
    if (world && world->player() && (pendingGod || pendingDemigod || pendingNotarget)) {
        if (pendingGod) world->cheatGod();
        if (pendingDemigod) world->cheatDemigod();
        if (pendingNotarget) world->cheatNotarget();
        pendingGod = pendingDemigod = pendingNotarget = false;
    }
    if (world && world->player() && (pendingNoclip || pendingUfo)) { // cheat commands noclip / ufo (0x4ea9b1 / 0x4ea9d8)
        if (pendingNoclip) world->cheatNoclip();
        if (pendingUfo) world->cheatUfo();
        pendingNoclip = pendingUfo = false;
    }
}

} // namespace iw2view
