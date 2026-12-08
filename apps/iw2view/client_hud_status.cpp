// iw2view client: HUD status: health, stance, tank, compass.
#include "client_hud.h"

namespace iw2view {

// HUD: the low-health overlay and the health bar.
void hudHealth(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    auto& netClient = ctx.opt.netClient;
    auto& hudFade = ctx.setup.hudFade;
    auto& world = ctx.setup.world;
    auto& healthOverlay = ctx.items.healthOverlay;
    auto& healthOverlayPm = ctx.items.healthOverlayPm;
    auto& healthOverlayResets = ctx.items.healthOverlayResets;
    auto& hudMenus = *ctx.console.hudMenus;
    auto& hudMenusMp = *ctx.console.hudMenusMp;
    auto& hudMenusMpLoaded = ctx.console.hudMenusMpLoaded;
    auto& menuEnv = ctx.console.menuEnv;
    auto& hudKillcam = ctx.hud.hudKillcam;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    // Health bar (menu "Health": back + cross = ownerdraw 95 (0x4a8ab0), bar = ownerdraw 79 (0x4a8800)). Fade: hud_fade_healthbar
    // (2 s, touch 0xf79a3c, touched by a damage event 0x4ba537). Fraction (0x4a8790) = health / maxhealth clamped to 0..1 (1 when
    // either is 0). Bar: item rect with width * fraction, texcoords s 0..fraction, item colour with alpha = fade, adjusted by
    // the fraction c: c > 0.5 -> r and b scaled by 2 * (1 - c); else g = (c + 0.2) * g + 0.3. A red (1 0 0) trail (0xf796a8)
    // covers fraction..trail: it follows the fraction up at once and falls by 0.0012 per ms (0x592080) after a damage frame.
    // Back (95): background drawn with the item colour and the fade alpha; below hud_health_startpulse_injured (1.0) the same
    // background is drawn again in (0.89 0.18 0.01) with alpha (timer - now + period) / period, capped by the fade, period =
    // hud_health_pulserate_injured (1.0 s), below hud_health_startpulse_critical (0.33) pulserate_critical (0.5 s).
    // Both ownerdraws draw nothing unless the bool dvar cg_drawHealth (0xf48cf8, registered at 0x4a125d with default 0, flags
    // 0x1080; no shipped default.cfg / config sets it, only developer cfgs) is on, so the stock SP HUD has no health bar.
    // Fraction (0x4a8790): health / maxhealth (cg snapshot ps +0x108 / +0x110 = copies of the entity's health /
    // maxhealth, world.h) clamped to 0..1, and 0 (not 1) when either is 0 or pm_type is 4 (spectator; the port
    // has no pm_type 4 for the player). Per-frame touch (0x4be720): below hud_health_startpulse_injured (1.0)
    // the health fade is touched whenever its touch time is older than now (and the Health menu flagged), at
    // full health, once hud_fade_healthbar (2 s) has passed since the touch, the touch is cleared. The trail
    // quad (0x4a8a0f) spans x = fraction .. trail with texcoords s fraction .. trail, t 0 .. 1, colour (1, 0, 0,
    // fade alpha) as implemented.
    // Multiplayer low-health overlay (menu "Low Health", ownerdraw CG_PLAYER_LOW_HEALTH_OVERLAY 109, MP 0x4c5250; docs/spec/mp-hud.md
    // "Low-health overlay"): the item's background over the full screen with the pulse alpha of the health fraction
    // (the network client's from its player state, the host's from its entity). A spawn starts it afresh (0x4e0190).
    if (world && world->multiplayer() && !hudMenusMpLoaded) {
        hudMenusMpLoaded = true;
        hudMenusMp.loadList("ui_mp/hud.txt");
    }
    if (const ui::Menu* lm = world && world->multiplayer() && world->player() ? hudMenusMp.find("Low Health") : nullptr) {
        auto dv = [&](const char* n, float d) {
            const std::string v = menuEnv.getCvar(n);
            return v.empty() ? d : float(std::atof(v.c_str()));
        };
        game::HealthOverlayParams hp;
        hp.pulseStart = dv("hud_healthOverlay_pulseStart", hp.pulseStart);
        hp.regenPauseTime = int(dv("hud_healthOverlay_regenPauseTime", float(hp.regenPauseTime)));
        hp.phaseOneDuration = int(dv("hud_healthOverlay_phaseOne_pulseDuration", float(hp.phaseOneDuration)));
        hp.phaseTwoMultiplier = dv("hud_healthOverlay_phaseTwo_toAlphaMultiplier", hp.phaseTwoMultiplier);
        hp.phaseTwoDuration = int(dv("hud_healthOverlay_phaseTwo_pulseDuration", float(hp.phaseTwoDuration)));
        hp.phaseThreeMultiplier = dv("hud_healthOverlay_phaseThree_toAlphaMultiplier", hp.phaseThreeMultiplier);
        hp.phaseThreeDuration = int(dv("hud_healthOverlay_phaseThree_pulseDuration", float(hp.phaseThreeDuration)));
        hp.endAlpha = dv("hud_healthOverlay_phaseEnd_toAlpha", hp.endAlpha);
        hp.endDuration = int(dv("hud_healthOverlay_phaseEnd_pulseDuration", float(hp.endDuration)));
        const net::ClientSnapshot* ls = netClient ? netClient->latest() : nullptr;
        const auto lh = world->player()->obj->get("health");
        const int pm = ls ? netgame::readPs(ls->ps).pmType : lh.isNumber() && lh.asFloat() <= 0 ? 6 : 0;
        // The respawn reset (0x4e0190) runs on a spawn and on every change of the player state's identity, the start and
        // end of a killcam included, so the killer's low health shown in a killcam leaves nothing after the respawn.
        if (game::healthOverlayResetDue(healthOverlayPm, pm, std::exchange(healthOverlayResets, world->mpRespawnResets()), world->mpRespawnResets()))
            healthOverlay.reset(hp);
        healthOverlayPm = pm;
        const auto hv = world->player()->obj->get("health"), mv = world->player()->obj->get("maxhealth");
        const float frac = game::healthOverlayFraction(hv.isNumber() ? hv.asInt() : 0, mv.isNumber() ? mv.asInt() : 100, pm);
        const float oa = healthOverlay.frame(frac, cgNowMs(ctx), hp);
        const bool overlayHidden = hudKillcam && hudKillcam->replay; // openiw2 leaves it out of a killcam only
        // Debug: IW2_FOLLOW_TRACE, whether the overlay may be drawn in a followed view (tests/iw2view_follow.sh).
        if (static const bool trace = std::getenv("IW2_FOLLOW_TRACE") != nullptr; trace && hudKillcam)
            log::tracef("follow", "fwoverlay killcam=%d allowed=%d\n", int(hudKillcam->replay), int(!overlayHidden));
        if (oa > 0.0f && !overlayHidden)
            for (const auto& itp : lm->items)
                if (itp->ownerDraw == 109 && !itp->background.empty()) {
                    Quad2D q{0, 0, float(w), float(h)}; // HORIZONTAL_ALIGN_FULLSCREEN / VERTICAL_ALIGN_FULLSCREEN
                    for (int k = 0; k < 3; ++k) q.rgba[k] = uint8_t(std::clamp(itp->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
                    q.rgba[3] = uint8_t(std::clamp(oa * itp->foreColor[3], 0.0f, 1.0f) * 255.0f);
                    q.texture = materialTexture(ctx, itp->background);
                    out.push_back(q);
                }
    }
    if (const ui::Menu* hm = hudMenus.find("Health"); hm && world && world->player() && std::atof(menuEnv.getCvar("cg_drawHealth").c_str()) != 0.0) {
        const int64_t now = cgNowMs(ctx);
        const int dtMs = hudFade.lastHudMs > 0 && now > hudFade.lastHudMs ? int(now - hudFade.lastHudMs) : 0;
        hudFade.lastHudMs = now;
        const auto hv = world->player()->obj->get("health"), mv = world->player()->obj->get("maxhealth");
        int hp = hv.isNumber() ? hv.asInt() : 0, maxHp = mv.isNumber() ? mv.asInt() : 100; // entity maxhealth (+0x140)
        if (hudKillcam) hp = hudKillcam->health, maxHp = hudKillcam->maxHealth; // the followed player state's copies
        const float frac = game::hudHealthFraction(hp, maxHp); // 0x4a8790
        if (frac < 1.0f) {
            if (hudFade.health < now) hudFade.health = now;
        } else if (hudFade.health != 0 && now - hudFade.health > 2000) {
            hudFade.health = 0; // hud_fade_healthbar 2.0 s (0x4a7300)
        }
        const float fa = hudFadeAlpha(ctx, hf, hudFade.health, 2.0f, 2000);
        if (fa > 0.0f) {
            // trail state machine (0x4a8988..0x4a8a00)
            if (frac >= hudFade.healthTrail) {
                hudFade.healthTrail = frac;
                hudFade.healthTrailTimer = 1;
            } else if (hudFade.healthTrailTimer != 0) {
                hudFade.healthTrailTimer -= dtMs;
                if (hudFade.healthTrailTimer < 0) hudFade.healthTrailTimer = 0;
            } else {
                hudFade.healthTrail = std::max(frac, hudFade.healthTrail - float(dtMs) * 0.0012f);
            }
            for (const auto& itp : hm->items) {
                const ui::Item& it = *itp;
                if (it.ownerDraw != 79 && it.ownerDraw != 95) continue;
                const float rx = float(w) + (hm->rect.x + it.rect.x) * sc, ry = float(h) + (hm->rect.y + it.rect.y) * sc;
                const float rw = it.rect.w * sc, rh = it.rect.h * sc;
                float col[4] = {it.foreColor[0], it.foreColor[1], it.foreColor[2], fa};
                auto put = [&](float x0, float x1, float s0, float s1, const float* cl, const std::string& mat) {
                    Quad2D q{x0, ry, x1, ry + rh};
                    q.s0 = s0, q.s1 = s1;
                    for (int k = 0; k < 4; ++k) q.rgba[k] = uint8_t(std::clamp(cl[k], 0.0f, 1.0f) * 255.0f);
                    q.texture = materialTexture(ctx, mat);
                    out.push_back(q);
                };
                if (it.ownerDraw == 95) {
                    if (it.background.empty()) continue;
                    put(rx, rx + rw, 0, 1, col, it.background);
                    if (frac == 0.0f) continue;
                    int period = 0;
                    if (frac < 0.33f) period = int(0.5f * 1000.0f + 0.5f);       // hud_health_startpulse_critical / pulserate_critical
                    else if (frac < 1.0f) period = int(1.0f * 1000.0f + 0.5f);   // hud_health_startpulse_injured / pulserate_injured
                    if (period == 0) continue;
                    if (hudFade.healthPulse > now || hudFade.healthPulse + period < now) hudFade.healthPulse = now;
                    const float pa = float(hudFade.healthPulse - now + period) / float(period);
                    const float pc[4] = {0.89f, 0.18f, 0.01f, std::min(pa, fa)};
                    put(rx, rx + rw, 0, 1, pc, it.background);
                } else if (frac > 0.0f && !it.background.empty()) {
                    if (frac > 0.5f) { col[0] = 2.0f * (1.0f - frac) * col[0]; col[2] = 2.0f * (1.0f - frac) * col[2]; }
                    else col[1] = (frac + 0.2f) * col[1] + 0.3f;
                    put(rx, rx + rw * frac, 0, frac, col, it.background);
                    if (hudFade.healthTrail > frac) {
                        const float tc[4] = {1.0f, 0.0f, 0.0f, fa};
                        put(rx + rw * frac, rx + rw * hudFade.healthTrail, frac, hudFade.healthTrail, tc, it.background);
                    }
                }
            }
        }
    }
}

// HUD: the stance icon.
void hudStance(ClientState& ctx, HudFrame& hf) {
    const uint32_t h = hf.h;
    auto& hudFade = ctx.setup.hudFade;
    auto& world = ctx.setup.world;
    auto& hudMenus = *ctx.console.hudMenus;
    auto& menuEnv = ctx.console.menuEnv;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    // Stance (menu "stance", ownerdraw 20, 0x4a81e0): alpha = fade of hud_fade_stance (default 1.7 s, 0x10438e4, ticks = dvar * 1000,
    // touch 0xf79a44); nothing while the alpha is 0, nor in a vehicle (pm_flags 0x20000 without 0x80000). The stance change
    // time (0xf796c8) is set to now when it lies in the future or the stance (pm_flags & 3) differs from the stored one
    // (0xf796c4). Icon: bit 0 stance_prone, else bit 1 stance_crouch, else stance_stand; then, for 1000 ms after the change,
    // the stance_flash overlay with the cg_hudStanceFlash colour (default white) and alpha (changeTime + 1000 - now) * 0.001 * 0.8
    // (0x591e30, 0x591f94) capped by the fade alpha. Rect: menu 90 -70 LEFT / BOTTOM + item 60x60.
    // TODO(spec): [scale constants not read] the cg_hudStanceHintPrints text lines (default 0, 0xf569c0), the position scale factors (0xf5bcc8, 0x591f30) and
    // the bool dvar 0x1040c4c checked in the fade.
    if (const ui::Menu* sm = hudMenus.find("stance"); sm && world) {
        const int64_t now = cgNowMs(ctx);
        const uint32_t st = world->playerPmFlags() & 3u;
        if (hudFade.stanceChange > now || hudFade.stanceState != st) hudFade.stanceChange = now;
        hudFade.stanceState = st;
        const float sa = hudFadeAlpha(ctx, hf, hudFade.stance, 1.7f, 1700);
        const bool stanceInVeh = (world->playerPmFlags() & 0x20000) && !(world->playerPmFlags() & 0x80000);
        if (sa > 0.0f && !stanceInVeh)
            for (const auto& itp : sm->items) {
                if (itp->ownerDraw != 20) continue;
                const auto& r = itp->rect;
                Quad2D q{(sm->rect.x + r.x) * sc, float(h) + (sm->rect.y + r.y) * sc, 0, 0};
                q.x1 = q.x0 + r.w * sc;
                q.y1 = q.y0 + r.h * sc;
                for (int k = 0; k < 4; ++k) q.rgba[k] = uint8_t(std::clamp(itp->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
                q.rgba[3] = uint8_t(std::clamp(sa, 0.0f, 1.0f) * 255.0f);
                q.texture = materialTexture(ctx, (st & 1u) ? "stance_prone" : (st & 2u) ? "stance_crouch" : "stance_stand");
                out.push_back(q);
                if (hudFade.stanceChange + 1000 > now) {
                    const float fa = std::min(sa, float(hudFade.stanceChange + 1000 - now) * 0.001f * 0.8f);
                    Quad2D f = q;
                    // Colour: the dvar cg_hudStanceFlash (default 1 1 1 1); its rgb, the alpha from the fade above.
                    float flash[4] = {1, 1, 1, 1};
                    if (const std::string fs = menuEnv.getCvar("cg_hudStanceFlash"); !fs.empty())
                        std::sscanf(fs.c_str(), "%f %f %f %f", &flash[0], &flash[1], &flash[2], &flash[3]);
                    for (int k = 0; k < 3; ++k) f.rgba[k] = uint8_t(std::clamp(flash[k], 0.0f, 1.0f) * 255.0f);
                    f.rgba[3] = uint8_t(std::clamp(fa, 0.0f, 1.0f) * 255.0f);
                    f.texture = materialTexture(ctx, "stance_flash");
                    out.push_back(f);
                }
            }
    }
}

// HUD: the tank status.
void hudTank(ClientState& ctx, HudFrame& hf) {
    const uint32_t h = hf.h;
    const Camera& c = hf.c;
    auto& world = ctx.setup.world;
    auto& hudMenus = *ctx.console.hudMenus;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    // Tank status (menu "tankstatus", ownerdraws 90 body 0x4aa1b0 / 91 barrel 0x4aa360): only in a vehicle (pm_flags 0x20000, not
    // 0x80000). Both are LEFT / BOTTOM aligned like the stance icon. angle = wrap180(view yaw (0xf79194) - yaw), yaw = the
    // vehicle's angles[1] (centity +0x158) for the body, the tag_barrel forward yaw (0x4ab9e0) for the barrel. The body quad
    // turns about its centre (0x4b0310); the barrel quad (x ± w/2, y - 0.75 h .. y + 0.25 h; constants 0x591e38, 0x591fe0) turns
    // about the item's top-left corner (0x4b0490), which is the body's centre. The x offset (cg_hudCompassSize - 1) * 0xf5bcc8 * 0.7
    // is 0 at the default size 1. The centity needs eFlags & 0x10000 (set at vehicle spawn for info type 1, "tank", see
    // World::playerVehicleHudYaws). The quad draw 0x617b68 queues render command 0x12 (cgame 0x10021940, handler
    // 0x1002f280): its four corners get texcoords (0,0) (1,0) (1,1) (0,1) in the order given.
    if (const ui::Menu* tm = hudMenus.find("tankstatus"); tm && world) {
        float bodyYaw = 0, barrelYaw = 0;
        bool hasBarrel = false;
        if (!(world->playerPmFlags() & 0x80000) && world->playerVehicleHudYaws(bodyYaw, barrelYaw, hasBarrel))
            for (const auto& itp : tm->items) {
                if (itp->ownerDraw != 90 && itp->ownerDraw != 91) continue;
                if (itp->ownerDraw == 91 && !hasBarrel) continue;
                const auto& r = itp->rect;
                float dlt = c.yaw - (itp->ownerDraw == 90 ? bodyYaw : barrelYaw);
                while (dlt > 180.0f) dlt -= 360.0f;
                while (dlt < -180.0f) dlt += 360.0f;
                const float x = (tm->rect.x + r.x) * sc, y = float(h) + (tm->rect.y + r.y) * sc, rw = r.w * sc, rh = r.h * sc;
                Quad2D q{x, y, x + rw, y + rh};
                for (int k = 0; k < 4; ++k) q.rgba[k] = uint8_t(std::clamp(itp->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
                q.texture = materialTexture(ctx, itp->background);
                if (itp->ownerDraw == 90) {
                    q.rotDeg = dlt;
                } else {
                    const float px[4] = {rw * 0.5f, -rw * 0.5f, -rw * 0.5f, rw * 0.5f};
                    const float py[4] = {-rh * 0.75f, -rh * 0.75f, rh * 0.25f, rh * 0.25f};
                    const float ang = dlt * float(M_PI) / 180.0f, cs = std::cos(ang), sn = std::sin(ang);
                    q.free = true;
                    for (int k = 0; k < 4; ++k) {
                        q.qx[k] = cs * px[k] - sn * py[k] + x;
                        q.qy[k] = sn * px[k] + cs * py[k] + y;
                    }
                }
                out.push_back(q);
            }
    }
}

// HUD: the compass.
void hudCompass(ClientState& ctx, HudFrame& hf) {
    const uint32_t h = hf.h;
    const Camera& c = hf.c;
    auto& compassSpring = ctx.setup.compassSpring;
    auto& pointerSpring = ctx.setup.pointerSpring;
    auto& hudFade = ctx.setup.hudFade;
    auto& world = ctx.setup.world;
    auto& menuEnv = ctx.console.menuEnv;
    auto& compassMenu = ctx.hud.compassMenu;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    const auto& mpHud = hf.mpHud;
    // Compass (ownerdraw 85/84/86, exe 4a91f0 / 4a90b0 / 4a9310). LEFT/BOTTOM alignment is relative to the window
    // edges (0x440e60), like the ammo counter. The compass fade (0x4a90f3, 0x4a9375: hud_fade_compass default 8 s, touch
    // 0xf79a38, CG_FadeColor 0x4b0900 with a 700 ms span) is written into the item colour alpha; the touches are spawn
    // (0x4a6220), the console command → 0x4a6130 case 2 and the objective ring below.
    // Objective ring pulse touch (0x4a9775..0x4a97b8): while a pointer's ring is active (cg_hudObjectiveNumRings 10 > 0,
    // cg_hudObjectiveRingTime 10000 > 0, start >= 0, start + time > now) the compass is touched every frame.
    constexpr int ringNum = 10, ringTime = 10000;
    auto ringElapsed = [&](const game::Objective& ob) -> int64_t {
        if (!world || ob.state != 4 || ob.ringStartMs < 0 || ob.ringStartMs + ringTime <= cgNowMs(ctx)) return -1;
        return cgNowMs(ctx) - ob.ringStartMs;
    };
    if (world)
        for (const auto& ob : world->objectives())
            if (ringElapsed(ob) >= 0 && ob.positions[0] != std::array<float, 3>{0, 0, 0}) hudFade.compass = cgNowMs(ctx);
    const float compassAlpha = hudFadeAlpha(ctx, hf, hudFade.compass, game::hudFadeDefaultSeconds(game::HudFadeDvar::Compass, mpHud), 8000);
    if (compassMenu && world && compassAlpha > 0.0f) {
        // Compass dvars from the world's dvar table (maps set cg_hudCompassMaxRange with setsavedcvar: demolition 700/400,
        // downtown_assault 1000, moscow 900, libya 7000), else the exe defaults: cg_hudCompassSize 1 (0x1040c38),
        // MaxRange 1500 (0xf48b54), MinRange 0 (0xf569dc), MinRadius 0 (0x1040b8c), SoundPingFadeTime 2 s (0xf48ce4).
        auto compassDvar = [&](const char* n, float def) {
            const auto it = world->cvars.find(n);
            return it == world->cvars.end() || it->second.empty() ? def : float(std::atof(it->second.c_str()));
        };
        const float csize = compassDvar("cg_hudCompassSize", 1.0f);
        const float cMaxRange = compassDvar("cg_hudCompassMaxRange", 1500.0f), cMinRange = compassDvar("cg_hudCompassMinRange", 0.0f);
        const float cMinRadius = compassDvar("cg_hudCompassMinRadius", 0.0f), pingFade = compassDvar("cg_hudCompassSoundPingFadeTime", 2.0f);
        // Radius factor of an actor / tank at horizontal distance d (0x4c1148..0x4c11e4): d clamped to MaxRange (beyond it
        // on the rim, no culling), t = (d - MinRange) / (MaxRange - MinRange), r = (1 - MinRadius) * t + MinRadius.
        auto compassRadius = [&](float d) {
            const float t = (std::min(d, cMaxRange) - cMinRange) / (cMaxRange - cMinRange);
            return (1.0f - cMinRadius) * t + cMinRadius;
        };
        const float cyaw = c.yaw, north = world->northYaw();
        auto wrap360 = [](float a) { a = std::fmod(a, 360.0f); return a < 0 ? a + 360.0f : a; };
        const auto& mr = compassMenu->rect;
        for (const auto& itp : compassMenu->items) {
            const ui::Item& it = *itp;
            if (it.ownerDraw != 84 && it.ownerDraw != 85 && it.ownerDraw != 86 && it.ownerDraw != 87 && it.ownerDraw != 88) continue;
            const float rx = mr.x + it.rect.x, ry = mr.y + it.rect.y, rw = it.rect.w, rh = it.rect.h;
            const float bx = rx * sc;                                  // LEFT: window left edge
            const float by = float(h) + (ry - (csize - 1.0f) * rh) * sc; // BOTTOM: window bottom edge
            const float qw = rw * csize * sc, qh = rh * csize * sc;
            uint8_t col[4];
            for (int k = 0; k < 4; ++k) col[k] = uint8_t(std::clamp(it.foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
            col[3] = uint8_t(std::clamp(compassAlpha, 0.0f, 1.0f) * 255.0f);
            if (it.ownerDraw == 87 || it.ownerDraw == 88) {
                // Friendly actors (4c0f20): R = size * r * 43.75 (double @0x591e90), icon size*10 (0x591e8c), r from
                // compassRadius; placed at the compass centre - icon/2 - (sin, cos)(th) * R with th = yaw to the actor -
                // view yaw; the arrow turns by (view yaw - actor yaw). 88 tanks (4c1700): the same formulas over the vehicles
                // with addvehicletocompass, icon 16 (0x591e84). Entry age: an entry is drawn while its stamp >= now - 800 ms (0x4c10e8;
                // refreshed each frame for snapshot actors, so only a removed actor would linger 800 ms: not implemented). The springy
                // yaw (cg_hudCompassSpringyPointers, 0xf569ac, default 0) swaps the view yaw for the 0x4b0ce0 spring state 0xf79a30;
                // implemented below as pyaw.
                if (it.background.empty()) continue;
                const bool tanks = it.ownerDraw == 88;
                // 0x4b0ce0 (run at 4c1056): with cg_hudCompassSpringyPointers set the placement angle is the spring state
                // (0xf79a30) fed by the view yaw instead of the raw yaw; the arrow rotation (4c1265) keeps the raw yaw.
                // The spring is the 0x4b09a0 algorithm (5 ms steps, 500 ms reset) with its own angle/velocity; the exe shares
                // the time word 0xf79a20 between both springs (not reproduced).
                const float pyaw = std::atof(menuEnv.getCvar("cg_hudCompassSpringyPointers").c_str()) != 0.0 ? pointerSpring.update(int(cgNowMs(ctx)), cyaw) : cyaw;
                const float ccx = bx + qw * 0.5f, ccy = by + qh * 0.5f, icon = (tanks ? 16.0f : 10.0f) * csize * sc;
                auto place = [&](float px, float py, float& ix, float& iy) {
                    const float dx = px - c.pos.x, dy = py - c.pos.y;
                    const float th = wrap360(std::atan2(dy, dx) * 180.0f / float(M_PI) - pyaw) * 0.0174532925f;
                    const float rad = csize * compassRadius(std::sqrt(dx * dx + dy * dy)) * 43.75f * sc;
                    ix = ccx - icon * 0.5f - std::sin(th) * rad, iy = ccy - icon * 0.5f - std::cos(th) * rad;
                };
                const int tex = materialTexture(ctx, it.background);
                const int64_t now = cgNowMs(ctx);
                for (const auto& m : tanks ? world->compassVehicles() : world->compassFriendlies()) {
                    float ix, iy;
                    place(m.pos[0], m.pos[1], ix, iy);
                    // Friendly sound ping (0x4c1279..0x4c1371): while active, alpha = min(ping alpha, compass alpha); at full
                    // ping alpha the arrow itself is skipped, otherwise drawn first; then compassping_friendlyfiring
                    // (0xf5bca0) in the same rotated rect with the item colour and the ping alpha. Tanks (4c1700) have none.
                    const float pa = tanks ? -1.0f : game::compassPingAlpha(m.pingEndMs, now, pingFade);
                    const float pingA = std::min(pa, compassAlpha);
                    const float rot = wrap360(cyaw - m.yaw);
                    if (pa < 0.0f || pingA != 1.0f) {
                        Quad2D q{ix, iy, ix + icon, iy + icon};
                        std::memcpy(q.rgba, col, 4);
                        // Quick-message ping (0x4db641..0x4db67b): the arrow blinks with objective_friendly_chat.
                        q.texture = !tanks && game::mpCompassPingBlinkOn(m.chatPingEndMs, now) ? materialTexture(ctx, "objective_friendly_chat") : tex;
                        q.rotDeg = rot;
                        out.push_back(q);
                    }
                    if (pa >= 0.0f) {
                        Quad2D q{ix, iy, ix + icon, iy + icon};
                        std::memcpy(q.rgba, col, 4);
                        q.rgba[3] = uint8_t(std::clamp(pingA, 0.0f, 1.0f) * 255.0f);
                        q.texture = materialTexture(ctx, "compassping_friendlyfiring");
                        q.rotDeg = rot;
                        out.push_back(q);
                    }
                }
                // Enemy sound pings (second pass 0x4c1480..0x4c16e6, ownerdraw 87 only): every entry with the enemy byte and an
                // active ping, at the position stored by the shot, icon size*10, alpha = min(ping alpha, compass alpha), item
                // colour, material compassping_enemyfiring (0xf5bca8, a red dot), drawn unrotated (0x4d4790).
                if (!tanks)
                    for (const auto& p : world->compassPings().activeEnemyPings(now, pingFade)) {
                        float ix, iy;
                        place(p.pos[0], p.pos[1], ix, iy);
                        Quad2D q{ix, iy, ix + icon, iy + icon};
                        std::memcpy(q.rgba, col, 4);
                        const float ea = std::min(game::compassPingAlpha(p.endMs, now, pingFade), compassAlpha);
                        q.rgba[3] = uint8_t(std::clamp(ea, 0.0f, 1.0f) * 255.0f);
                        q.texture = materialTexture(ctx, "compassping_enemyfiring");
                        out.push_back(q);
                    }
                continue;
            }
            if (it.ownerDraw != 86) {
                if (it.background.empty()) continue;
                Quad2D q{bx, by, bx + qw, by + qh};
                std::memcpy(q.rgba, col, 4);
                q.texture = materialTexture(ctx, it.background);
                if (it.ownerDraw == 84) q.rotDeg = compassSpring.update(int(cgNowMs(ctx)), wrap360(cyaw - north)); // 0x4b09a0
                out.push_back(q);
                continue;
            }
            // Pointers: centre (x + w*size/2, y + h*size/2 - (size-1)*h); K = 43.75 (double @0x591e90); icon 16*size.
            const float ccx = bx + qw * 0.5f, ccy = by + qh * 0.5f;
            const float maxR = cMaxRange, minR = cMinRange, minRad = cMinRadius;
            const float objMax = compassDvar("cg_hudObjectiveMaxRange", 2048.0f), minAlpha = compassDvar("cg_hudObjectiveMinAlpha", 1.0f);
            const float icon = 16.0f * csize * sc;
            for (const auto& ob : world->objectives()) {
                // An objective without an icon uses the default material "objective" (0xf5b6cc, registered at 0x4a2d62
                // from the string 0x57e3f4; used at 0x4a96da when the icon lookup 0x4a8fc0 fails): the star on the compass.
                if (ob.state != 4) continue;
                for (const auto& p : ob.positions) {
                    if (p[0] == 0 && p[1] == 0 && p[2] == 0) continue;
                    const float dx = p[0] - c.pos.x, dy = p[1] - c.pos.y, d = std::sqrt(dx * dx + dy * dy);
                    const float a = wrap360(std::atan2(dy, dx) * 180.0f / float(M_PI) - cyaw) * 0.0174532925f;
                    // Pointer alpha (0x4a953f..0x4a958c): d clamped to at most objMax then at least maxR; 0 when the two
                    // are equal. The drawn alpha is the smaller of it and the compass fade (0x4a96e0), not the product.
                    float alpha = 0.0f;
                    if (objMax != maxR) {
                        const float dc = std::max(std::min(d, objMax), maxR);
                        alpha = (minAlpha - 1.0f) * ((dc - maxR) / (objMax - maxR)) + 1.0f;
                    }
                    const float ptrAlpha = std::min(compassAlpha, alpha);
                    const float t = (std::clamp(d, minR, maxR) - minR) / (maxR - minR);
                    const float rad = csize * ((1.0f - minRad) * t + minRad) * 43.75f * sc;
                    const float ix = ccx - icon * 0.5f - std::sin(a) * rad, iy = ccy - icon * 0.5f - std::cos(a) * rad;
                    Quad2D q{ix, iy, ix + icon, iy + icon};
                    std::memcpy(q.rgba, col, 4);
                    q.rgba[3] = uint8_t(std::clamp(ptrAlpha, 0.0f, 1.0f) * 255.0f);
                    q.texture = materialTexture(ctx, ob.icon.empty() ? std::string("objective") : ob.icon);
                    out.push_back(q);
                    // Ring pulse (0x4a9748..0x4a9915): period = RingTime / NumRings; phase = (elapsed mod period) / period;
                    // alpha = triangle(phase) clamped to the pointer alpha; size = phase * cg_hudObjectiveRingSize (64) *
                    // compass size, halved once a full period has passed; material "objective_ring", or the icon when the
                    // objective has one.
                    if (const int64_t el = ringElapsed(ob); el >= 0) {
                        const float period = float(ringTime) / float(ringNum);
                        float rem = float(el);
                        bool later = false;
                        while (rem > period) { rem -= period; later = true; }
                        const float ph = rem / period;
                        const float tri = ph > 0.5f ? 1.0f - (ph - 0.5f) * 2.0f : ph * 2.0f;
                        float rs = ph * 64.0f * (later ? 0.5f : 1.0f) * csize * sc;
                        const float rx2 = ccx - rs * 0.5f - std::sin(a) * rad, ry2 = ccy - rs * 0.5f - std::cos(a) * rad;
                        Quad2D rq{rx2, ry2, rx2 + rs, ry2 + rs};
                        std::memcpy(rq.rgba, col, 4);
                        rq.rgba[3] = uint8_t(std::clamp(std::min(tri, compassAlpha) /* 0x4a981f: the ring is limited by the fade only */, 0.0f, 1.0f) * 255.0f);
                        rq.texture = materialTexture(ctx, ob.icon.empty() ? std::string("objective_ring") : ob.icon);
                        out.push_back(rq);
                    }
                }
            }
        }
    }
}

} // namespace iw2view
