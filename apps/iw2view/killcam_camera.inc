// The killcam / follow camera of iw2view (the rig step and the camera of a rendered frame), included by main.cpp inside its
// main function at this point; it is a part of main.cpp (same translation unit), split off to keep that file under the
// repository's size limit.
        // Steps the rig to this frame's view (the record of the followed client) at the camera it is drawn from.
        auto killcamRigStep = [&](const game::World::MpKillcamView& v) {
            KillcamRig& r = killcamRig;
            const int64_t ticks = int64_t(SDL_GetTicks());
            const int dtMs = r.active && r.lastTicks >= 0 ? int(std::clamp<int64_t>(ticks - r.lastTicks, 0, 100)) : 16;
            r.lastTicks = ticks;
            const game::MpViewState& vs = v.view;
            const std::string& vw = vs.viewWeapon.empty() ? v.weapon : vs.viewWeapon;
            auto num = [&](const char* k) { return killcamNumber(vw, k); };
            const std::string ret = killcamField(vw, "adsOverlayReticle");
            const bool reticle = !ret.empty() && ret != "none";
            if (!r.active || r.weapon != v.weapon || r.viewWeapon != vw) { // a new killcam or another weapon in hand
                r.aim.reset();
                r.recoil.reset();
                r.motion = game::ViewWeaponMotion{};
                r.weapon = v.weapon;
                r.viewWeapon = vw;
                r.fireCount = r.active ? r.fireCount : v.fireCount; // the shots before this killcam are not kicked
                r.animKey.clear();
            }
            // The animation clock: the view state is interpolated between the two records around the drawn time
            // (lerpMpViewState, as CG_InterpolatePlayerState 0x4de7c0 interpolates the followed player state), so its
            // animation time already advances with every rendered frame; a record naming another animation restarts it.
            if (vs.animKey != r.animKey) r.animKey = vs.animKey;
            r.animMs = float(vs.animMs);
            r.animMsSeen = vs.animMs;
            // Aiming for the aim layers (0x4b2918-0x4b2969): the aim flag, not in the offhand states or a reload.
            const bool offhand = vs.weaponState >= 12 && vs.weaponState <= 16;
            const bool aiming = vs.adsHeld && !offhand && vs.weaponState != 5 && vs.weaponState != 7;
            r.aim.update(aiming, float(dtMs) * 0.001f);
            const float xySpeed = std::sqrt(vs.velocity[0] * vs.velocity[0] + vs.velocity[1] * vs.velocity[1]);
            const int stance = vs.viewHeightTarget <= 11 ? 2 : vs.viewHeightTarget <= 40 ? 1 : 0;
            r.motion.update(num, dtMs, xySpeed, 190.0f, vs.viewHeight, vs.adsFrac, vs.lean);
            r.motion.sway(num, dtMs, v.angles[0], v.angles[1], vs.adsFrac, stance, reticle, 0.0f);
            r.gunBob = game::gunBob(vs.bobCycle, xySpeed, vs.viewHeightTarget, vs.adsFrac, num("adsBobFactor"), reticle);
            r.rawGunBobPrev = r.rawGunBob;
            r.rawGunBob = game::gunBob(vs.bobCycle, xySpeed, vs.viewHeightTarget, vs.adsFrac, num("adsBobFactor"), false);
            const auto vb = game::viewBob(vs.bobCycle, xySpeed, vs.viewHeightTarget, vs.adsFrac, num("adsViewBobMult"));
            r.bobAngles = {vb[2], vb[3]};
            // The recoil (0x4dfea0 per fire event, the springs 0x4ade00 / 0x4b5d10) and the muzzle flash of each new shot.
            if (r.fireCount >= 0 && v.fireCount > r.fireCount) {
                for (int i = r.fireCount; i < v.fireCount; ++i) r.recoil.fire(num, vs.adsFrac, false);
                r.flash->pending = true;
                if (num("boltAction") == 0) r.flash->brassPending = true;
            }
            r.fireCount = v.fireCount;
            r.recoil.update(num, dtMs, !v.weapon.empty(), vs.adsFrac);
            r.view = v;
            r.active = true;
            return std::array<float, 4>{vb[0], vb[1], vb[2], vb[3]};
        };
        auto killcamCamera = [&](Camera& c, float frac) -> std::optional<game::World::MpKillcamView> {
            if (!world || !world->multiplayer()) { killcamRig.active = false; return std::nullopt; }
            const auto v = world->mpKillcamView(frac).active ? world->mpKillcamView(frac) : netKillcam;
            if (log::eventsEnabled()) { // event lines (docs/logging.md): the drawn killcam's start / end, the followed weapon's shots
                static bool kcLogged = false;
                static int kcFire = 0;
                static std::string kcWeapon;
                if (kcLogged != v.active) {
                    kcLogged = v.active;
                    if (v.active) log::Event("life") << "killcam start, following client " << v.client << ", weapon " << v.weapon;
                    else log::event("life", "killcam end");
                    kcFire = v.fireCount, kcWeapon = v.weapon;
                } else if (v.active) {
                    if (v.weapon != kcWeapon) log::Event("killcam") << "weapon " << kcWeapon << " -> " << v.weapon;
                    if (v.fireCount != kcFire) log::Event("killcam") << "fire, " << v.fireCount - kcFire << " shot(s), frame " << v.frame << ", clip " << v.clip;
                    kcFire = v.fireCount, kcWeapon = v.weapon;
                }
            }
            if (!v.active) {
                killcamRig.active = false;
                killcamRig.flash->valid = false; // the bolted flash particles of an ended killcam end with it
                return std::nullopt;
            }
            const auto vb = killcamRigStep(v);
            const KillcamRig& r = killcamRig;
            const game::MpViewState& vs = v.view;
            const std::string& vw = vs.viewWeapon.empty() ? v.weapon : vs.viewWeapon;
            auto num = [&](const char* k) { return killcamNumber(vw, k); };
            c.pos = {v.eye[0], v.eye[1], v.eye[2]};
            c.pitch = v.angles[0];
            c.yaw = v.angles[1];
            c.roll = 0;
            // A followed turret user: the view origin is the turret's tag_player (the turret aimed as in the shown frame),
            // and the first-person offsets (view height, bob) are left out, as for the own turret use (VAs in the patch 1.3
            // MP executable 0x4cf5a0, 0x4cee2c; docs/spec/mp-spectate.md "The view of a turret user").
            // The turret is aimed by the shown view's angles, so the gun keeps its place in the picture between two server
            // frames (0x4cc40f); while the shown player state's viewLockMode is 2 the view jitters (0x4cf620), and nothing else
            // of the hand weapon (its view kick 0x4ceee0 is part of the offsets left out) moves it.
            const game::World::MpTurretView tv = world->mpKillcamTurretView(v);
            const bool turretView = v.onTurret();
            if (tv.valid) {
                c.pos = {tv.origin[0], tv.origin[1], tv.origin[2]};
                followTurretPose = {tv.turretEntity, tv.aim[0], tv.aim[1], renderFrameNo};
                if (tv.firing) {
                    const game::V3 j = game::turretViewJitter(tv.vertJitter, tv.horizJitter, turretJitterSeed);
                    c.pitch += j[0];
                    c.yaw += j[1];
                }
            }
            // The view bob (0x4ae290): up by the bob wave, sideways along the right vector; the aim bob turns the view.
            if (!turretView) {
                const Vec3 rgt = c.right();
                c.pos = c.pos + Vec3{0, 0, vb[0]} + rgt * vb[1];
            }
            // The view kick spring (0x4ae327), unless the recorded view angles already hold the client's own kick (a
            // network client's record, docs/spec/mp-hud.md "The recorded view state").
            if (!turretView && !v.kickInView) {
                c.pitch += r.recoil.viewKick()[0];
                c.yaw += r.recoil.viewKick()[1];
            }
            c.pitch += followShake[0]; // the screen shake (0x4cb330 in the MP executable, after the offsets), at this view's origin
            c.yaw += followShake[1];
            c.roll += followShake[2];
            const std::string ret = killcamField(vw, "adsOverlayReticle");
            const bool reticle = !ret.empty() && ret != "none";
            if (vs.adsFrac != 0 && !turretView) { // scoped view bob (0x4ae210)
                const game::V3 svb = game::scopedViewBob(r.rawGunBobPrev, vs.adsFrac, reticle);
                c.pitch += svb[0];
                c.yaw += svb[1];
                c.roll += svb[2];
            }
            if (!turretView) {
                c.pitch += r.bobAngles[0]; // ADS view bob (0x4ae4a9)
                c.yaw += r.bobAngles[1];
            }
            // The aim zoom (0x4ae7d9) from the recorded aim fraction and its direction.
            c.fovX43 = game::adsFov(80.0f, num("adsZoomFov") > 0 ? num("adsZoomFov") : 80.0f, num("adsZoomInFrac"), num("adsZoomOutFrac"),
                                    vs.adsFrac, vs.adsHeld);
            // A followed turret user (eFlags 0x300 in the copied player state): the turret's fov (0x4ae8a8..0x4ae8b4).
            c.fovX43 = game::playerViewFov(c.fovX43, v.onTurret());
            static const bool trace = std::getenv("IW2_KILLCAM_TRACE") != nullptr;
            if (trace)
                log::tracef("killcam", "kctrace view t=%lld lerp=%.2f frame=%lld ft=%lld killer=%d eye=%.1f,%.1f,%.1f ang=%.1f,%.1f fire=%d fireAge=%d clip=%d ads=%.2f state=%d anim=%s/%d cam=%.3f,%.3f,%.3f\n",
                            static_cast<long long>(world->timeMs()), double(frac), static_cast<long long>(v.frame), static_cast<long long>(v.frameTimeMs), // [server time]
                            v.killer, double(v.eye[0]), double(v.eye[1]), double(v.eye[2]), double(v.angles[0]), double(v.angles[1]), v.fireCount,
                            v.fireAgeMs, v.clip, double(vs.adsFrac), vs.weaponState, vs.animKey.c_str(), vs.animMs, double(c.pitch), double(c.yaw), double(c.roll));
            return v;
        };
