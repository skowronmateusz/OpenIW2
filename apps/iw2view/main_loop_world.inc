// A part of iw2view's main() (frame loop: the world step, scripts, sounds, HUD events), included by main.cpp inside the function at this point.
// It is not a unit of its own: the code is lambdas over the locals of main(), so it only compiles in that scope.
// Split off from main.cpp to keep every source file small.
            if (world) {
                runConsoleCommands();
                syncWeapon();
                pweapon.grenadeCook = world->cvarFloat("iw2_grenadeCook", 1.0f) != 0; // openiw2 option (docs/debug-flags.md)
                game::PlayerWeapon::Input wi;
                // weapnext / weapprev (cgame 0x4b6fd0 / 0x4b7030 -> 0x4b7410): the weapon in the other of the two slots. Rounds do not
                // count (both commands pass 0). The walk over weapons outside the slots (0x4b72f0) finds nothing: only item, turret and
                // non-player classes have no slot, and no shipped SP script gives the player a turret or non-player weapon.
                if (const int cycle = input.takeWeaponCycle(); cycle && world->player() &&
                    game::weaponCycleAllowed(menuEnv.getCvar("cl_paused") == "1", world->playerControlsFrozen() ? 0x8000u : 0u, world->playerPmFlags(), world->timeMs(), lastWeaponCycleMs, // [server time]
                                             int(world->cvarFloat("cg_weaponCycleDelay", 0.0f)))) {
                    lastWeaponCycleMs = world->timeMs(); // [server time]
                    const game::Inventory& inv = world->inventory(*world->player());
                    const int cur = inv.slot[2] == weaponSelect ? 2 : 1;
                    const std::string& other = inv.slot[cur == 1 ? 2 : 1];
                    if (!other.empty()) weaponSelect = other;
                }
                wi.fire = (buttons & game::Button::Attack) != 0;
                // The aim fraction follows pm_flags 0x40 (0x4dd0d0), which pmove sets from the aim command (0x4dd020).
                wi.ads = walk && !inVehicle && !onTurret ? ps.ads : (buttons & game::Button::Ads) != 0;
                wi.reload = reloadPressed;
                wi.melee = (buttons & game::Button::Melee) != 0;
                wi.frag = (buttons & game::Button::Frag) != 0;
                wi.smoke = (buttons & game::Button::Smoke) != 0;
                // A new selected weapon ends the toggled aim unless it is the current weapon's altWeapon (cgame 0x4b8360).
                if (weaponSelect != prevSelect) {
                    if (!prevSelect.empty() && !(pweapon.name() == prevSelect && pweapon.field("altWeapon") == weaponSelect))
                        input.clearAds();
                    // Selecting a weapon (0x4b8360) stamps the weapon-change time 0xf796e4 and touches the weapon-info fade (0xf79a40, via 0x4a6130 case 4)
                    // at that moment, so the ammo and name displays (which follow the selection) show for their fade window from the key press.
                    if (!weaponSelect.empty()) hudFade.ammo = hudFade.weaponChange = cgNowMs();
                    prevSelect = weaponSelect;
                }
                wi.weapon = weaponSelect;
                wi.holster = game::moveLowersWeapon(ps, inVehicle); // 0x4de880: mantle, ladder (0x4de91b), vehicle
                wi.proneMoving = ps.stance == game::Stance::Prone && (input.forwardMove() != 0 || input.rightMove() != 0);
                wi.binoculars = (buttons & game::Button::Binoculars) != 0;
                wi.use = (buttons & (game::Button::Activate | game::Button::UseReload)) != 0;
                // PM_Weapon 0x4dfc30: pm_type >= 4 (dead, spectator, intermission) clears the weapon and does nothing else.
                // Following another client (the killcam): no prediction (0x4deae0), the view weapon is the followed one.
                {
                    const int pmt = netClient ? ps.pmType : mpSession == 2 ? 4 : mpSession == 3 ? 5 : 0;
                    wi.dead = game::weaponInputBlocked(playerDead, pmt, netClient && !netgame::RemoteView::ownWeaponRuns(netClient->latest()));
                }
                wi.inVehicle = inVehicle;
                wi.offhandBlocked = inVehicle; // eFlags 0x20300 (0x4df473); the turret skips PM_Weapon altogether (0x4dfc59)
                {
                    wi.damaged = world->playerDamageFeedback().event != binocDamageEvent;
                    const auto sx = world->cvars.find("player_scopeExitOnDamage");
                    wi.scopeExitOnDamage = sx != world->cvars.end() && std::atoi(sx->second.c_str()) != 0;
                    binocDamageEvent = world->playerDamageFeedback().event;
                }
                if (inVehicle) // the weapon fire mask excludes attack, melee, reload and the offhands in a vehicle (0x4df9b0: 0x30014)
                    wi.fire = wi.melee = wi.reload = wi.frag = wi.smoke = false;
                if (onTurret) pweapon.blockOffhand();
                // The weapon step of this frame's command (sent above), in the command's own time and pieces, as the server
                // runs it; the shots are the fire events to play (docs/spec/net.md section 10 "Predicted weapon"). The local
                // game has no commands: one step per frame, at most 100 ms.
                int shots = 0;
                const net::UserCmd* weaponCmd = netClient && world->player() ? netClient->lastCommand() : nullptr;
                // The own turret's fire, predicted on this command (cleared off a turret).
                // The gun is aimed by this frame's view (the command's), as it is drawn: its shots and their tracers leave
                // along the view, not along the aim of the newest snapshot.
                if (weaponCmd) {
                    const float gunAim[2] = {playerTurretPose ? playerTurretPose->first : 0.0f, playerTurretPose ? playerTurretPose->second : 0.0f};
                    netgame::RemoteView::predictTurret(*world, netPredictedTurret, weaponCmd->serverTime, (weaponCmd->buttons & 1) != 0, netClient->latest(),
                                                       onTurret && playerTurretPose ? gunAim : nullptr);
                }
                if (onTurret) {
                    if (weaponCmd) shots = netPredictedWeapon.idle(weaponCmd->serverTime);
                } else if (weaponCmd) {
                    const game::Inventory& inv = world->inventory(*world->player());
                    shots = netPredictedWeapon.command(weaponCmd->serverTime, wi, pweapon, inv.clip, inv.ammo);
                } else {
                    shots = pweapon.update(std::min(simDt, 0.1f), wi);
                }
                // The host's recorded view state (docs/spec/mp-hud.md "The recorded view state"): what its killcam shows.
                if (world->multiplayer() && !netClient) world->mpSetLocalViewState(game::mpViewStateOf(pweapon, ps));
                if (shots > 0) game::breathOnFire(ps, mp, pweapon.adsFrac(), breathWeapon); // 0x4dee18 -> 0x4dd2b0
                if (aimBlendWeapon != pweapon.name()) { aimBlendWeapon = pweapon.name(); aimBlend.reset(); }
                aimBlend.update(pweapon.viewAiming(), std::min(simDt, 0.1f));
                writeWeapon();
                {
                    // HUD fade touches. 0x4a6130(n) touches one HUD menu's fade time (menu flag +0xe8 |= 4): 0 Health (0xf79a3c),
                    // 1 weaponinfo (0xf79a40) + offhand, 2 Compass (0xf79a38), 3 stance (0xf79a44), 4 offhandinfo (0xf79a48),
                    // 5 objectiveinfo (0xf79200); the console command menu_show_notify <n> (0x4a70ff) calls it with n.
                    // Weapon change (0x4b76e8 / 0x4b839a): touch(4) + ammo display + weapon change time. Per frame 0x4be5f0:
                    //  - 0x4be520: attack (0x1), or reload / use-reload (0x30) while not mantling (pm_flags 4, 0xf708f4) and with
                    //    eFlags & 0x300 clear, touches offhand and weaponinfo (0x4be556) and touches the compass;
                    //  - 0x4be440: a change of the buttons 0x2300 touches stance and the compass, held ones touch stance only;
                    //  - the offhand buttons 0x30000 touch offhandinfo and the compass;
                    //  - the compass also for view angle / other button (0xffffd4ff) changes and movement.
                    // TODO(spec): the second reload condition (bit 2 of the dword at (0xf5bd24 -> previous snapshot) + 0x580, 0x4be545).
                    const int64_t nowMs = cgNowMs();
                    if (pweapon.name() != hudFade.weapon) {
                        if (!pweapon.name().empty()) hudFade.ammo = hudFade.weaponChange = hudFade.offhand = nowMs;
                        hudFade.weapon = pweapon.name();
                    }
                    // 0x4a6220 (called from 0x4bfa50 / 0x4bfbb7 while cl_paused && cg_drawpaused) re-touches the HUD fade timestamps every
                    // frame so the HUD stays visible in the pause menu. Wired: compass 0xf79a38, weaponinfo 0xf79a40, stance 0xf79a44,
                    // offhandinfo 0xf79a48. TODO(spec): [owner of the stamp unidentified] 0xf79a3c and the remaining stamps it writes (health bar owner unidentified).
                    if (menuEnv.getCvar("cl_paused") == "1" && menuEnv.getCvar("cg_drawpaused") != "0")
                        hudFade.compass = hudFade.ammo = hudFade.stance = hudFade.offhand = nowMs;
                    const bool turretBits = world && world->playerOnTurret(); // 0xf70964 & 0x300
                    const bool fireTouch = !turretBits && ((buttons & game::Button::Attack) != 0 || ((buttons & 0x30u) != 0 && !ps.mantling));
                    const bool viewMoved = cam.pitch != hudFade.pitch || cam.yaw != hudFade.yaw;
                    hudFade.pitch = cam.pitch, hudFade.yaw = cam.yaw;
                    if (fireTouch) hudFade.ammo = hudFade.offhand = nowMs;
                    const uint32_t changed = buttons ^ hudFade.buttons;
                    bool stanceTouch = false;
                    if ((changed & 0x2300u) != 0) hudFade.stance = nowMs, stanceTouch = true;
                    else if ((buttons & 0x2300u) != 0) hudFade.stance = nowMs;
                    if ((buttons & 0x30000u) != 0) hudFade.offhand = nowMs;
                    if (fireTouch || stanceTouch || viewMoved || input.forwardMove() != 0 || input.rightMove() != 0 ||
                        (changed & 0xffffd4ffu) != 0 || (buttons & 0x30000u))
                        hudFade.compass = nowMs;
                    hudFade.buttons = buttons;
                    if (std::getenv("IW2_STANCE_TRACE")) { // debug: stance and hold breath per frame, every 250 ms (docs/debug-flags.md)
                        static int64_t nextTrace = 0;
                        if (nowMs >= nextTrace) {
                            nextTrace = nowMs + 250;
                            log::Trace("stance") << "stancetrace t=" << nowMs << " menu=" << !frontStack.empty() << " buttons=0x" << std::hex << buttons << std::dec
                                      << " stance=" << int(ps.stance) << " ads=" << pweapon.adsFrac() << " breath=" << ps.holdingBreath
                                      << " breathScale=" << ps.breathScale << " net=" << (netClient != nullptr) << "\n";
                        }
                    }
                    if (std::getenv("IW2_POS_TRACE")) { // debug: where the player is, every 500 ms (docs/debug-flags.md)
                        static int64_t nextTrace = 0;
                        if (nowMs >= nextTrace) {
                            nextTrace = nowMs + 500;
                            log::Trace("pos") << "postrace t=" << nowMs << " pos=" << ps.origin[0] << "," << ps.origin[1] << "," << ps.origin[2] << " yaw=" << cam.yaw
                                      << " pitch=" << cam.pitch << " ladder=" << ps.onLadder << " ground=" << ps.onGround << "\n";
                        }
                    }
                    // +scores / -scores (0x4a4d40 / 0x4a4d20): each change of the objectives key stamps the touch time 0xf79200.
                    if (!std::getenv("IW2_SHOT_OBJECTIVES") && input.objectivesHeld() != hudFade.objectivesHeld) hudFade.objectivesHeld = input.objectivesHeld(), hudFade.objectives = nowMs;
                }
                for (const auto& pe : world->takePickupEvents()) { // events 0x90 / 0x91 for the local client (0x4bad52 -> 0x4ba680)
                    const int64_t nowMs = cgNowMs();
                    // The selected offhand 0xf79700 is only ever written with a weapon (0x4b8ba0), so "none" is the first pickup of a level;
                    // the primary state 0xf796e0 is weaponSelect.
                    switch (game::pickupHudAction(pe.itemClass, pe.offhand, !weaponSelect.empty(), !cgOffhand.empty())) {
                    case game::PickupHudAction::SelectPrimary: // 0x4b8360
                        weaponSelect = pe.weapon;
                        hudFade.ammo = hudFade.weaponChange = hudFade.offhand = nowMs;
                        break;
                    case game::PickupHudAction::TouchOffhand: hudFade.offhand = nowMs; break; // 0x4b8ba0
                    case game::PickupHudAction::None: break;
                    }
                }
                if (world->multiplayer() && !netClient) { // the host's offhand prepare event (entering state 13, 0x4df1b4)
                    if (pweapon.stateNumber() == 13 && hostWeaponStatePrev != 13) world->mpPushLocalClientEvent(game::mpev::kPrepOffhand, pweapon.viewWeaponName());
                    hostWeaponStatePrev = pweapon.stateNumber();
                }
                if (world->player()) cgOffhand = world->inventory(*world->player()).offhand;
                for (const auto& e : pweapon.takeEvents()) {
                    const game::Vec3 eye{cam.pos.x, cam.pos.y, cam.pos.z}, angles{cam.pitch, cam.yaw, 0};
                    if (world->multiplayer() && !netClient) { // the host's entity events (its puppet and its killcam replay)
                        if (e.kind == game::PlayerWeapon::Event::StateEvent) world->mpPushLocalClientEvent(e.code, e.weapon); // reload, rechamber, raise, put away
                        else if (e.kind == game::PlayerWeapon::Event::MeleeSwing) world->mpPushLocalClientEvent(game::mpev::kMeleeSwipe, e.weapon);
                        else if (e.kind == game::PlayerWeapon::Event::MeleeHit) world->mpPushLocalClientEvent(game::mpev::kFireMelee, e.weapon);
                        else if (e.kind == game::PlayerWeapon::Event::OffhandThrow) world->mpPushLocalClientEvent(game::mpev::kUseOffhand, e.weapon);
                    }
                    if (e.kind == game::PlayerWeapon::Event::ReloadBegin) { input.clearAds(); if (e.weapon.empty()) ps.ads = false; } // event 0x95 (0x4bafbc); 0x4dd090 (the empty-named ones) also clears pm_flags 0x40
                    else if (e.kind == game::PlayerWeapon::Event::EjectBrass) viewFlash->brassPending = true; // event 0xa2 (0x4bb113)
                    else if (e.kind == game::PlayerWeapon::Event::WeaponRaised) // aim spread on a weapon change (0x4dddd2 / 0x4ddecd / 0x4dde9f)
                        ps.aimSpread = e.alt ? std::max(ps.aimSpread, 128.0f) : 255.0f;
                    else if (e.kind >= game::PlayerWeapon::Event::BinocularEnter && e.kind <= game::PlayerWeapon::Event::BinocularDrop) {
                        static const char* const kBinocNotify[] = {"binocular_enter", "binocular_exit", "binocular_fire", "binocular_release",
                                                                   "binocular_drop"}; // 0xa8..0xac (ClientEvents 0x4e76e0..0x4e7740)
                        world->notifyPlayer(kBinocNotify[e.kind - game::PlayerWeapon::Event::BinocularEnter]);
                    }
                    else if (e.kind == game::PlayerWeapon::Event::OutOfAmmo && world->player()) { // event 0x92 (0x4baec1 -> 0x4b7090)
                        const std::string next = world->outOfAmmoSwitch(world->inventory(*world->player()), e.weapon);
                        if (!next.empty()) weaponSelect = next;
                    }
                    else if (e.kind == game::PlayerWeapon::Event::MeleeHit) world->playerMelee(eye, angles);
                    else if (e.kind == game::PlayerWeapon::Event::OffhandThrow)
                        world->playerThrowGrenade(e.weapon, eye, angles, ps.velocity, pweapon.takeFuseMs());
                    else if (e.kind == game::PlayerWeapon::Event::OffhandExplode && world->player()) // event 200 (0x4e775d)
                        world->playerGrenadeInHand(eye, e.weapon);
                    else if (e.kind == game::PlayerWeapon::Event::WeaponGone) { // the last round of a clipOnly weapon (0x4de4c0 -> 0x4dc8a0)
                        if (world->player() && !netClient) { // a network client's inventory is the server's
                            world->weaponExhausted(*world->player(), e.weapon);
                            pweapon.weaponTaken();
                        }
                    }
                    else if (e.kind == game::PlayerWeapon::Event::NoAmmo) setInvalidCmd(1, cgNowMs()); // event 0x92 (0x4baeb6)
                    else if (e.kind == game::PlayerWeapon::Event::NoOffhand) { // events 0x94 (touch offhand) + 0xc9 / 0xca (0x4baf06)
                        hudFade.offhand = cgNowMs();
                        setInvalidCmd(e.weapon == "Frag Grenade" ? 2 : 3, cgNowMs());
                    }
                }
                // OpenIW2 extension: the grenade cooked in the hand is dropped live if the player dies with it (World::dropCookedGrenade).
                if (world->player()) world->noteCooking(*world->player(), pweapon.viewWeaponName(), pweapon.cookedFuseMs());
                float shockRatio = 0;
                if (world)
                    if (const game::ShockRecord* rec = world->shellShockRecord()) {
                        const auto& ss = world->shellShock();
                        shockRatio = game::shellShockRatio(int(ss.startMs + ss.durationMs - cgNowMs()), rec->viewKickFadeMs);
                    }
                // Shell shock sounds (0x4b1f90): the loop (blended to its silent twin over the last loopFade ms) and the end sound.
                if (world) {
                    const game::ShockRecord* rec = world->shellShockRecord();
                    const auto& ss = world->shellShock();
                    if (!rec || int(ss.startMs) != clientSnd.shockSeenStart) {
                        if (clientSnd.shockLoop) mixer.stop(clientSnd.shockLoop), clientSnd.shockLoop = 0;
                        clientSnd.shockSeenStart = rec ? int(ss.startMs) : -1;
                    }
                    switch (shockEnd.update(rec && rec->sound, int(cgNowMs()), int(ss.startMs), rec ? game::shockEndSoundMs(*rec, ss.durationMs) : 0)) {
                    case game::ShockEndSound::Action::PlayEnd: { // started late by the overshoot; past the sample's length nothing plays
                        audio::PlayOptions po{0x7ff};
                        po.startOffsetMs = shockEnd.offsetMs();
                        mixer.play("shellshock_end", std::nullopt, nullptr, po);
                        break;
                    }
                    case game::ShockEndSound::Action::PlayAbort: mixer.play("shellshock_end_abort", std::nullopt, nullptr, audio::PlayOptions{0x7ff}); break; // null.wav, replaces the end sound (same owner + channel)
                    case game::ShockEndSound::Action::None: break;
                    }
                    {
                        // Channel volumes: the sound system keeps 5 volume slots (0x793a34, 0x88 bytes each) and uses the highest
                        // active one (0x793cdc; set 0x4431f0, clear 0x443390, fade 0 = 1 ms). Shell shock writes slot 4 (0x4b2237)
                        // while its record has cg_shock_sound and the fraction is > 0, else clears it (0x4b1fa0 / 0x4b1ffc); the
                        // hold-breath blend writes slot 2 (0x4b682a) and clears it at blend 0 (0x4b671d); none active = 1.
                        const int el = rec ? int(cgNowMs() - ss.startMs) : 0;
                        const float f = rec && rec->sound ? game::shockSoundFraction(*rec, el, ss.durationMs) : 0.0f;
                        const float bb = breathSnd.volumeBlend();
                        const float vb = volSlots.active[1] ? std::clamp(float(SDL_GetTicksNS() - victoryVol.startNs) * 1e-6f / float(victoryVol.ms), 0.0f, 1.0f) : 0.0f;
                        float sc[11];
                        if (volSlots.active[1]) {
                            for (int c = 0; c < 11; ++c) sc[c] = game::shockChannelVolume(victoryVol.rec, c, vb);
                            volSlots.set(1, sc);
                        }
                        if (bb != 0) {
                            for (int c = 0; c < 11; ++c) sc[c] = game::shockChannelVolume(holdBreathRec, c, bb);
                            volSlots.set(2, sc);
                        } else volSlots.clear(2);
                        if (f > 0) {
                            for (int c = 0; c < 11; ++c) sc[c] = game::shockChannelVolume(*rec, c, f);
                            volSlots.set(4, sc);
                        } else volSlots.clear(4);
                        volSlots.resolve(mixer.channelScale);
                        // The shock's room effect on environment-effects slot 2 (0x4b223c..0x4b225e; off at f <= 0, 0x4b2004).
                        if (const game::ShockReverb sr = game::shockReverb(rec, f); sr.on) mixer.reverbCommand(2, sr.room, sr.dry, sr.wet, 0.0f);
                        else mixer.deactivateReverbCommand(2, 0.0f);
                    }
                    if (rec && rec->sound) {
                        const int el = int(cgNowMs() - ss.startMs);
                        const float b = game::shockLoopBlend(*rec, el, ss.durationMs);
                        const audio::Vec3 at{cam.pos.x, cam.pos.y, cam.pos.z};
                        if (b >= 0 && !clientSnd.shockLoop) clientSnd.shockLoop = mixer.playBlend("shellshock_loop", "shellshock_loop_silent", b, at);
                        else if (b >= 0) mixer.setBlend(clientSnd.shockLoop, b, at);
                        else if (clientSnd.shockLoop) mixer.stop(clientSnd.shockLoop), clientSnd.shockLoop = 0;
                    }
                } else if (clientSnd.shockLoop) mixer.stop(clientSnd.shockLoop), clientSnd.shockLoop = 0;
                if (!onTurret && (pweapon.equipped() || pweapon.binocularsUp()) && (!inVehicle || (pweapon.stateNumber() >= 0x11 && pweapon.stateNumber() <= 0x16))) {
                    // Hold-breath sounds (0x4b6840 from the first-person weapon pass 0x4b69b0: a weapon, eFlags & 0x300 clear, in a
                    // vehicle only in weapon states 0x11-0x16). The heartbeat loop lives while it is played every frame.
                    const bool hb = breathSnd.update(ps.holdingBreath, int(std::min(simDt, 0.1f) * 1000.0f), game::BreathSoundParams{},
                                                     [&](const char* a) {
                                                         if (std::strcmp(a, "weap_sniper_heartbeat") == 0) {
                                                             if (!clientSnd.heartbeatLoop) clientSnd.heartbeatLoop = mixer.play(a);
                                                             return 0;
                                                         }
                                                         float len = 0;
                                                         mixer.play(a, std::nullopt, &len);
                                                         return int(len * 1000.0f);
                                                     });
                    if (!hb && clientSnd.heartbeatLoop) mixer.stop(clientSnd.heartbeatLoop), clientSnd.heartbeatLoop = 0;
                } else if (clientSnd.heartbeatLoop) mixer.stop(clientSnd.heartbeatLoop), clientSnd.heartbeatLoop = 0;
                vmMotion.update([&](const char* k) { return pweapon.number(k); }, int(std::min(simDt, 0.1f) * 1000.0f),
                                std::sqrt(ps.velocity[0] * ps.velocity[0] + ps.velocity[1] * ps.velocity[1]), 190.0f,
                                ps.viewHeight, pweapon.adsFrac(), ps.lean);
                {
                    const std::string ret = pweapon.field("adsOverlayReticle");
                    vmMotion.sway([&](const char* k) { return pweapon.number(k); }, int(std::min(simDt, 0.1f) * 1000.0f), cam.pitch, cam.yaw,
                                  pweapon.adsFrac(), ps.stance == game::Stance::Prone ? 2 : ps.stance == game::Stance::Crouch ? 1 : 0,
                                  !ret.empty() && ret != "none", shockRatio);
                }
                {
                    const std::string ret = pweapon.field("adsOverlayReticle");
                    gunBobAngles = game::gunBob(ps.bobCycle, std::sqrt(ps.velocity[0] * ps.velocity[0] + ps.velocity[1] * ps.velocity[1]),
                                                ps.viewHeightTarget, pweapon.adsFrac(), pweapon.number("adsBobFactor"),
                                                !ret.empty() && ret != "none");
                    rawGunBobPrev = rawGunBob;
                    rawGunBob = game::gunBob(ps.bobCycle, std::sqrt(ps.velocity[0] * ps.velocity[0] + ps.velocity[1] * ps.velocity[1]),
                                             ps.viewHeightTarget, pweapon.adsFrac(), pweapon.number("adsBobFactor"), false);
                }
                if (std::getenv("IW2_BOB_TRACE")) // debug: the movement inputs of the gun bob and offsets
                    log::Trace("bob") << "bob cycle " << ps.bobCycle << " xy " << std::sqrt(ps.velocity[0] * ps.velocity[0] + ps.velocity[1] * ps.velocity[1])
                              << " vht " << ps.viewHeightTarget << " ground " << ps.onGround << " gunBob " << gunBobAngles[0] << "," << gunBobAngles[1] << ","
                              << gunBobAngles[2] << " move " << vmMotion.move()[1] << "," << vmMotion.move()[2] << " anim " << pweapon.anim() << " dt " << simDt << "\n";
                recoil.update([&](const char* k) { return pweapon.number(k); }, int(std::min(simDt, 0.1f) * 1000.0f), true, pweapon.adsFrac());
                // On a turret the view fov is 55 (0x4ae8a8); the aim fraction is kept for after getting off.
                cam.fovX43 = game::playerViewFov(game::adsFov(world && !world->multiplayer() ? world->cgFov() : 80.0f, pweapon.number("adsZoomFov") > 0 ? pweapon.number("adsZoomFov") : 80.0f,
                                          pweapon.number("adsZoomInFrac"), pweapon.number("adsZoomOutFrac"), pweapon.adsFrac(),
                                          pweapon.adsZoomingIn()),
                                                 onTurret);
                for (const auto& snd : pweapon.takeSounds()) mixer.play(snd);
                if (killcamListener.liveUpdate()) { // in a killcam the listener follows the killcam camera (set with it, below)
                    const Vec3 f = cam.forward(), r = cam.right();
                    mixer.setListener({cam.pos.x, cam.pos.y, cam.pos.z}, {f.x, f.y, f.z}, {r.x, r.y, r.z});
                }
                // The gun pose of the command before this one (0x531b90; a vehicle shot keeps the view angles, 0x531bbc).
                const game::GunAim shotAim = gunAimDelay.step(drawnGunAim);
                Camera shotCam = cam;
                game::Vec3 shotOffset{0, 0, 0};
                if (shotAim.valid && !inVehicle) {
                    shotCam.pitch = shotAim.pitch;
                    shotCam.yaw = shotAim.yaw;
                    shotOffset = {shotAim.offset[0], shotAim.offset[1], shotAim.offset[2]};
                }
                const Vec3 f = shotCam.forward();
                {
                    game::HipSpread hs;
                    hs.fireAdd = pweapon.number("hipSpreadFireAdd");
                    for (int i = 0; i < shots; ++i) game::addFireSpread(ps, hs, pweapon.adsFrac()); // 0x4dece0
                }
                for (int i = 0; i < shots; ++i) recoil.fire([&](const char* k) { return pweapon.number(k); }, pweapon.adsFrac(), pweapon.reducedKick());
                if (shots) viewShot(); // EV_FIRE_WEAPON -> fire flag (0x4b7800)
                for (int i = 0; i < shots; ++i) {
                    const bool last = pweapon.clip() == 0 && i == shots - 1;
                    // A network client's shot: the server's own (net.md section 13).
                    const auto kick = weaponCmd
                        ? netgame::fireShot(*world, *world->player(), pweapon.name(), ps, netPredictor.shotAim(), weaponCmd->serverTime, i, last, pweapon.adsFrac(), true)
                        : world->playerFire({cam.pos.x, cam.pos.y, cam.pos.z}, {f.x, f.y, f.z}, last, world->weaponFireSpread(pweapon.name(), ps.viewHeight, aimSpreadBeforeCmd, pweapon.adsFrac()), shotOffset);
                    for (int k = 0; k < 3; ++k) ps.velocity[k] -= kick[k]; // 0x531b1b
                }
                if (weaponCmd && !wi.dead) netPredictor.noteAimSpread(weaponCmd->serverTime, ps.aimSpread); // kept for the command's reruns
                if (shots) std::cout << pweapon.name() << " " << pweapon.clip() << "/" << pweapon.stock() << "  hits " << world->stats.hits << " kills " << world->stats.kills << "\n";
                if (!inVehicle && !onTurret && !world->playerLinked()) {
                    world->setPlayerOrigin({ps.origin[0], ps.origin[1], ps.origin[2]}, {0, cam.yaw, 0});
                    world->playerPmEvents(ps.eventSeq, ps.events, ps.stance == game::Stance::Crouch); // G_ClientEvents
                }
                // time_slow: the frame scale moves linearly from `from` to `to` over the real time (0x4bee00).
                if (slowStartNs) {
                    slowmo = game::frameScaleAt(int64_t(slowStartNs / 1000), int64_t(slowEndNs / 1000), int64_t(SDL_GetTicksNS() / 1000), slowFrom, slowTo, slowmo);
                    if (SDL_GetTicksNS() >= slowEndNs) slowStartNs = slowEndNs = 0;
                }
                mixer.fadeStep(dt * 1000.0f);
                world->setRealTimeMs(int64_t(SDL_GetTicksNS() / 1000000ull));
                if (menuEnv.getCvar("cl_paused") != "1") gameClock += game::comFrameSeconds(dt, slowmo); // cl_paused freezes the simulation
                mixer.setPaused(menuEnv.getCvar("cl_paused") == "1"); // the sound update pauses the non-menu channels (0x442dc0)
                bool serverFrameRan = false;
                while (gameClock >= game::kServerFrameSeconds) {
                    serverFrameRan = true;
                    // The previous server frame's entity placement, for the client interpolation below.
                    levelCaches.bind(*world);
                    lerpPrev.clear();
                    const bool remotePuppets = world->mpRemote(); // a network client's other players are placed per rendered frame
                    for (const auto& e : world->entities()) {
                        // Network game: the puppets of the other players already stand at the drawn time (RemoteView::players
                        // interpolates the snapshots per rendered frame); lerping them again against a 50 ms old origin would
                        // move them in a sawtooth. TODO(spec): the models from the newest snapshot only (mpSetRemoteModels).
                        if (remotePuppets && (e->isPlayer || e->obj->get("$nettraj").truthy())) continue;
                        const script::Value o = e->obj->get("origin"), a = e->obj->get("angles");
                        if (o.isVector())
                            lerpPrev[e->number] = {o.asVector(), a.isVector() ? a.asVector() : script::Vec3{0, 0, 0}};
                    }
                    for (const auto& e : world->entities()) {
                        if (e->turret) prevTurret[e->number] = {e->turret->pitch, e->turret->yaw};
                        if (e->vehicle) prevTurret[e->number] = {e->vehicle->turretPitch, e->vehicle->turretYaw};
                        if (e->vehicle) prevTexScroll[e->number] = e->vehicle->texScroll;
                        if (!e->anim) continue;
                        prevAnim.erase(e->number);
                        prevAnim.emplace(e->number, *e->anim);
                    }
                    if (world->player()) prevPlayerO = world->player()->obj->get("origin").asVector();
                    haveTickBodyPrev = world->playerVehicleBodyAxis(tickBodyPrev);
                    if (!world->multiplayer()) world->clientMove = game::captureClientMove(ps, cam.pitch, cam.yaw); // for a save built in this frame
                    world->frame();
                    if (startTrace && traceFramesAfterLoad >= 0 && traceFramesAfterLoad < 3) trace("server frame run", world->timeMs()); // [server time]
                    gameClock -= game::kServerFrameSeconds;
                }
                lerpFrac = game::serverFrameLerp(gameClock);
                world->refreshSoundBlends(lerpFrac); // sound_blend voices follow the render fraction (0xf708d0)
                if (world->takePlayerNoInterp() && world->player()) { // dontinterpolate: no interpolation from the previous snapshot (0x4b9940)
                    prevPlayerO = world->player()->obj->get("origin").asVector();
                    lerpPrev.erase(world->player()->number);
                    linkView.clear();
                    linkView.flushHeld(cam.pitch, cam.yaw); // no interpolation: the look shows at once
                }
                if (camLinkLerp && world->player()) { // see prevPlayerO
                    const script::Vec3 po = world->player()->obj->get("origin").asVector();
                    cam.pos = {prevPlayerO[0] + (po[0] - prevPlayerO[0]) * lerpFrac, prevPlayerO[1] + (po[1] - prevPlayerO[1]) * lerpFrac,
                               prevPlayerO[2] + (po[2] - prevPlayerO[2]) * lerpFrac + camLinkHeight};
                }
                // Damage feedback (cgame 0x4ba2a0, MP 0x4dfee0, on a new damageEvent with a damage count; docs/spec/ui.md "Damage
                // feedback"): the view kick and the red flash (viewImp.damage; the kick scale is 0.6 in single player, 0.2 in
                // multiplayer), the health bar comes up (the "Health" menu's visible flag behind the stamp 0xf79a3c), and unless the
                // damage came from the world (pitch and yaw 255) the oldest of 8 icon slots gets the time, cg_hudDamageIconTime
                // and yaw = yaw byte / 255 · 360 + (rand / 32768 − 0.5) · 20, through a short angle. The aim spread scale
                // grows by the count.
                static const bool damageTrace = std::getenv("IW2_DAMAGE_TRACE") != nullptr; // debug (docs/debug-flags.md)
                if (world->takeDamageFeedbackReset()) { // the multiplayer respawn reset (MP 0x4e0190): kicks and icons cleared
                    if (damageTrace) log::tracef("damage", "damagetrace t=%lld reset\n", (long long)cgNowMs());
                    viewImp.clearDamage();
                    damageIcons = {};
                    lastDamageEvent = world->playerDamageFeedback().event;
                }
                if (const auto& df = world->playerDamageFeedback(); df.event != lastDamageEvent) {
                    lastDamageEvent = df.event;
                    if (damageTrace)
                        log::tracef("damage", "damagetrace t=%lld event=%d count=%d yaw=%d pitch=%d\n", (long long)cgNowMs(), df.event, df.count, df.yaw, df.pitch);
                    ps.aimSpread = std::min(255.0f, ps.aimSpread + float(df.count));
                    if (df.count != 0) { // 0x4ba1c3 / 0x4ba653: only with a damage count
                        if (hudFade.health < cgNowMs()) hudFade.health = cgNowMs(); // 0x4ba537: damage touches the health bar
                        const Vec3 f = cam.forward(), l = cam.right() * -1.0f; // viewaxis rows 0 and 1 (left)
                        viewImp.damage(df.yaw, df.pitch, df.count, {f.x, f.y, f.z}, {l.x, l.y, l.z}, cgNowMs(),
                                       world->multiplayer() ? game::ViewImpulses::kMpKickScale : game::ViewImpulses::kSpKickScale);
                        if (!(df.pitch == 0xff && df.yaw == 0xff)) {
                            size_t slot = 0;
                            for (size_t k = 1; k < damageIcons.size(); ++k)
                                if (damageIcons[k].start < damageIcons[slot].start) slot = k;
                            const float y = float(df.yaw) / 255.0f * 360.0f + (float(std::rand() % 32768) / 32768.0f - 0.5f) * 20.0f;
                            const int sh = int(y * (65536.0f / 360.0f)) & 0xffff;
                            damageIcons[slot] = {cgNowMs(), 2000, float(sh) * (360.0f / 65536.0f)};
                        }
                    }
                }
                if (const auto sp = world->takePlayerSpawn()) { // MP client spawn: the whole player state restarts (stance, view height, lean, aim)
                    const int64_t t = ps.timeMs;
                    ps = game::PlayerState{};
                    ps.origin = {(*sp)[0], (*sp)[1], (*sp)[2]};
                    ps.timeMs = t;
                    input.clearAds();
                }
                if (const auto tp = world->takePlayerTeleport()) { // setorigin
                    ps.origin = {(*tp)[0], (*tp)[1], (*tp)[2]};
                    ps.velocity = {0, 0, 0};
                    lerpPrev.erase(world->player()->number);
                }
                if (const auto va = world->takePlayerViewAngles()) { // setplayerangles
                    cam.pitch = std::remainder((*va)[0], 360.0f); // axisAngles gives [0,360): 355 would clamp to 89 (looking down)
                    cam.yaw = (*va)[1];
                }
                if (const auto lv = world->takePlayerLinkView()) {
                    linkView.dropHeld(); // the turn's target was built on the command angles, which carry the held look
                    linkView.push(lv->angles[0], lv->angles[1], cam.pitch, cam.yaw, lv->absolute, lv->angles[2]);
                } else if (serverFrameRan) {
                    linkView.releaseHeld();
                }
                if (!world->playerHasLinkParent()) {
                    linkView.flushHeld(cam.pitch, cam.yaw);
                    linkView.reset();
                } else {
                    linkView.step(lerpFrac, cam.pitch, cam.yaw);
                    if (!playerDead) cam.roll += linkView.roll; // an absolute link shows the tag's roll (0x4af097), the dead view keeps its own
                }
                if (const auto rel = world->takeTurretRelease()) {
                    // Off the turret (0x51b3d0): back where the player got on, in the stance it had (events 0x8c–0x8e).
                    ps.origin = {rel->origin[0], rel->origin[1], rel->origin[2]};
                    ps.velocity = {0, 0, 0};
                    if (rel->stance >= 0) input.setStance(rel->stance);
                }
                // MP obituaries (event 0xc6 -> 0x4e03f0, docs/spec/mp-hud.md).
                if (world->multiplayer())
                    for (const auto& ev : world->takeMpObituaries()) pushObituary(ev, SDL_GetTicksNS(), cgNowMs());
                for (const auto& cmd : world->takeClientCommands()) {
                    std::istringstream a(cmd.arg);
                    // iprintln / iprintlnbold: logged localized, as the message window shows it (0x496e80), not as the key.
                    if (cmd.name == "gm" || cmd.name == "gmb")
                        std::cout << "[" << cmd.name << "] " << logText(cmd.arg) << "\n";
                    if (cmd.name == "print") { // client command `print "%s"` (0x584038): console text, here stdout
                        std::cout << "[print] " << logText(game::printMessageText(cmd.arg)) << "\n";
                        // openiw2: shown for con_gamemessagetime in the game-message window (cheat toggles etc.), see screenmessages.h.
                        game::addScreenMessage(screenMessages, game::printMessageText(cmd.arg), false, SDL_GetTicksNS());
                    } else if (cmd.name == "popupopen" || cmd.name == "popupclose") {
                        menuCommand(cmd.name, cmd.arg);
                    } else if (cmd.name == "h" || cmd.name == "i") {
                        chatCommand(cmd.name, cmd.arg);
                    } else if (cmd.name == "openvictoryscreen") {
                        // Client 0x4a6d6a: the channel pause flags become "all but menu and music" (0x4429e0 with the 11-byte block at
                        // 0x4a6d7f), sound volume slot 1 is cleared (0x443390(1)), then 0x4022b0("victoryscreen") -> UI_SetActiveMenu(15)
                        // (0x4c679e: no close-all, cursor to (320, 448), UI key catcher) opens the menu, whose onOpen pauses the game.
                        // 0x4022b0 opens it only while the client is active (state 4) and not playing a timedemo.
                        for (int c = 0; c < 11; ++c) mixer.channelPausable[c] = c != 2 && c != 8;
                        volSlots.clear(1);
                        menuMx = 320.0f, menuMy = 448.0f;
                        frontStack.open("victoryscreen");
                        std::cout << "victory screen (next map " << world->storedNextMap() << ")\n";
                    } else if (cmd.name == "setchannelvol") { // setchannelvol <slot> <shock> <ms>: slot 1 takes the shock file's channel volumes
                        int slot = 0, ms = 0;
                        std::string shockName;
                        a >> slot >> shockName >> ms;
                        if (const auto f = vfs.read("shock/" + shockName + ".shock")) {
                            victoryVol.rec = game::parseShockFile(std::string(f->begin(), f->end()));
                            volSlots.active[1] = true;
                            victoryVol.startNs = SDL_GetTicksNS();
                            victoryVol.ms = std::max(ms, 1);
                        }
                    } else if (cmd.name == "obj_update" || cmd.name == "obj_complete" || cmd.name == "gm")
                        screenMessages.push_back({cmd.name == "gm" ? cmd.arg : "^2\x14" + cmd.arg, /* obj_*: formatted "^2%s" (0x57f6a0) */ SDL_GetTicksNS() + 5000000000ull, false, SDL_GetTicksNS(), SDL_GetTicksNS() + 5000000000ull}); // con_gamemessagetime 5 s (0x571118)
                    else if (cmd.name == "gmb")
                        screenMessages.push_back({cmd.arg, SDL_GetTicksNS() + 8000000000ull, true, SDL_GetTicksNS(), SDL_GetTicksNS() + 8000000000ull}); // con_boldgamemessagetime 8 s (0x571100)
                    else if (cmd.name == "opendeadscreen")
                        deadScreenMs = cgNowMs(); // cg.time (0x4a6d3c)
                    else if (cmd.name == "time_slow") { // time_slow <ms> <from> <to> (0x4a69a0 → 0x4bec20)
                        int ms = 0;
                        a >> ms >> slowFrom >> slowTo;
                        slowStartNs = SDL_GetTicksNS();
                        slowEndNs = slowStartNs + uint64_t(std::max(ms, 0)) * 1000000ull;
                    } else if (cmd.name == "mu_play") { // mu_play <alias> (0x4a6e2b -> 0x443030): the music slot; a new one replaces it
                        if (clientSnd.music) mixer.stop(clientSnd.music);
                        clientSnd.music = mixer.play(cmd.arg, std::nullopt, nullptr, {.dedicated = true, .music = true});
                    } else if (cmd.name == "ambient_play") { // ambient_play <alias> <fade ms> (client side of configstring 3, 0x443080)
                        std::string alias;
                        int ms = 0;
                        a >> alias >> ms;
                        clientSnd.playAmbient(mixer, alias, ms);
                    } else if (cmd.name == "ambient_stop") { // ambient_stop <fade ms>
                        int ms = 0;
                        a >> ms;
                        clientSnd.stopAmbient(mixer, ms);
                    } else if (cmd.name == "mu_stop") { // mu_stop <ms> (0x4a6e60 -> 0x442fb0): stop at once or fade out over ms
                        int ms = 0;
                        a >> ms;
                        if (clientSnd.music) mixer.fadeOut(clientSnd.music, ms);
                        clientSnd.music = 0;
                    } else if (cmd.name == "reverb") { // reverb <prio> "<room>" <dry> <wet> <fade s> (CG_ReverbCmd 0x4a6350)
                        int prio = 0;
                        std::string room;
                        float dry = 0, wet = 0, fadeS = 0;
                        a >> prio >> std::quoted(room) >> dry >> wet >> fadeS;
                        mixer.reverbCommand(prio, room, dry, wet, fadeS);
                    } else if (cmd.name == "deactivatereverb") { // deactivatereverb <prio> <fade s> (0x4a6500)
                        int prio = 0;
                        float fadeS = 0;
                        a >> prio >> fadeS;
                        mixer.deactivateReverbCommand(prio, fadeS);
                    } else if (cmd.name == "snd_fade") { // snd_fade <volume> <ms> (0x4a6ec4)
                        float vol = 1;
                        int ms = 0;
                        a >> vol >> ms;
                        mixer.fade(vol, ms);
                    }
                    else if (cmd.name == "fog") game::fogCommandApply(world->clientFog, cmd.arg, cgNowMs()); // fog <near> <far> <1> <r> <g> <b> <ms> (0x4a5770)
                    else if (cmd.name == "scr_fade") { // scr_fade <alpha> <start ms> <duration ms> (0x4a6f3c)
                        float alpha = 0;
                        int startMs = 0, durMs = 0;
                        a >> alpha >> startMs >> durMs;
                        screenFade.command(alpha, startMs, durMs, cgNowMs());
                    }
                    else if (cmd.name == "clear_blur")
                        screenBlur.clear();
                    else if (cmd.name == "scr_blur") { // scr_blur <ms> <radius> <realtime> <priority> (0x4beb80)
                        int ms = 0, rt = 0, prio = 0;
                        float radius = 0;
                        a >> ms >> radius >> rt >> prio;
                        const int64_t now = rt ? int64_t(SDL_GetTicks()) : cgNowMs();
                        // The original's real-time base is "ms since first use" (0x1cbaec4); only differences are used, so SDL ticks are equivalent.
                        screenBlur.command(ms, radius, rt != 0, prio, std::max<int64_t>(now, 1), screenBlur.composed());
                    }
                }
                // Saves the level produced this frame (0x44a230): written to save/<name>.svg; a save that is not internal
                // becomes sv_lastSaveGame (0x4e0554..0x4e0573, internal names 0x44a2f0).
                for (auto& f : world->takeSaveFiles()) {
                    const std::filesystem::path path = saveDir / (f.name + ".svg");
                    std::error_code ec;
                    std::filesystem::create_directories(path.parent_path(), ec);
                    std::ofstream of(path, std::ios::binary);
                    of.write(reinterpret_cast<const char*>(f.bytes.data()), std::streamsize(f.bytes.size()));
                    const bool ok = bool(of);
                    world->setSaveFailed(!ok);
                    std::cout << (ok ? "saved " : "save failed: ") << path.string() << "\n";
                    if (ok && !ui::saveNameInternal(f.name)) {
                        uiCvars["sv_lastSaveGame"] = f.name;
                        world->cvars["sv_lastSaveGame"] = f.name;
                        profileDirty = true; // archived dvar (flags 0x1001): goes into the profile's config.cfg
                    }
                    for (const char* r : {"vid_restart", "snd_restart"}) // 0x44a050 (exact names, 0x15 bytes compared)
                        if (ok && f.name == std::string("internal/") + r) {
                            std::cout << "Game saved for " << r << "\n";
                            execText(std::string("disconnect;") + r + ";loadgame internal/" + r);
                        }
                    saveRowsAt = 0;
                }
                // MP end of the map (docs/spec/mp.md "End of the map"): exitLevel queues the console command map_rotate, which
                // runs on the next command-buffer pass: "map <next>" from sv_mapRotation, or a restart of this map without one.
                // A fast restart (map_restart, sd rounds) rebuilds the level inside the same World: every entity is new, so the
                // client-side caches keyed by entity number and the view weapon start over as after a load (docs/spec/mp.md).
                static std::pair<int, int> seenRestarts{0, 0}; // (world generation, restart count): a new World may reuse the old one's address
                // A network client learns of it by the server command B / n (the persist flavour), which the server sends to every client.
                const bool netRestart = netRestartCommand != 0;
                netRestartCommand = 0;
                if (world->multiplayer() && ((seenRestarts.first == worldGeneration && seenRestarts.second != world->mpRestarts()) || netRestart)) {
                    std::cout << "fast restart " << world->mpRestarts() << " of " << currentMap << "\n";
                    if (netClient) log::Event("life") << "map_restart " << (netRestart ? "(server command) " : "") << world->mpRestarts() << " of " << currentMap; // a local server logs its own
                    // The cgame's restart (0x4d0f40) closes the open script menus unless the restart keeps the players' state: a network
                    // client does that where the command comes in (above), before the connect's team menu.
                    resetLevelBoundState(); // the same reset as a level change: the old level's data is gone or about to be
                    // The damage counters seen so far stay seen: the reset's 0 against the World's counter of the match before would be
                    // taken as new damage (the red flash and the view kick right after the restart).
                    if (netRestart) world->mpRemoteRestarted();
                    lastDamageEvent = world->playerDamageFeedback().event;
                    binocDamageEvent = world->playerDamageFeedback().event;
                }
                seenRestarts = {worldGeneration, world->mpRestarts()};
                // map_rotate runs once per exitLevel (per world generation and restart: a new World may reuse the old one's address,
                // and a fast restart builds a new level inside the same one).
                static std::pair<int, int> rotatedGeneration{0, 0};
                // The console text the game queued (a passed vote's command) and the bot number a vote set, one bot per server frame.
                if (world->multiplayer() && !netClient) {
                    for (const std::string& vl : world->mpTakeConsoleCommands()) {
                        std::cout << "vote command: " << vl << "\n";
                        log::Event("cmd") << "vote: " << vl;
                        serverConsoleText(vl);
                    }
                    if (const int64_t frameMs = world->timeMs(); listenBotTarget >= 0 && frameMs != listenBotStepMs) { // [server time] one bot per server frame
                        listenBotStepMs = frameMs;
                        if (!world->mpStepBotCount(listenBotTarget)) {
                            listenBotTarget = -1;
                            std::cout << "bots: " << world->mpBotCount() << "\n";
                        }
                    }
                }
                const bool rotateNow = consoleRotate && world->multiplayer() && !netClient; // the console command map_rotate
                consoleRotate = false;
                if (world->multiplayer() && ((world->mpState().exitRequested && rotatedGeneration != std::make_pair(worldGeneration, world->mpRestarts())) || rotateNow) && !pendingLevel) {
                    rotatedGeneration = {worldGeneration, world->mpRestarts()};
                    const game::MapRotateResult rot = game::mapRotate(menuEnv.getCvar, menuEnv.setCvar);
                    for (const std::string& l : rot.console) std::cout << l;
                    if (rot.kind == game::MapRotateResult::Kind::Restart)
                    { // the rotation's forced restart is the console command fast_restart (docs/spec/mp.md "Map rotation")
                        if (!restartInPlace()) pendingLevel = std::make_pair(currentMap, false);
                    }
                    else if (vfs.exists("maps/mp/" + rot.map + ".d3dbsp"))
                        pendingLevel = std::make_pair("mp/" + rot.map, false);
                    else
                        std::cout << "Can't find map " << rot.map << "\n"; // the "map" command refuses; the server stays as it is
                }
                if (auto change = world->takeDueLevelChange()) {
                    const std::string last = menuEnv.getCvar("sv_lastSaveGame");
                    if (change->loadContinue && !last.empty() && std::filesystem::exists(saveDir / (last + ".svg")))
                        pendingLoad = last, quickReload = true, continueRestart = true;
                    else if (change->victoryScreen) {} // the client command openvictoryscreen opens the menu; `nextlevel` loads the map
                    else pendingLevel = std::make_pair(change->map, change->failed), pendingPersistent = change->persistent && !change->failed;
                }
            }
