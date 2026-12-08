// iw2view client: HUD around the weapon: overlays, hints, crosshair, ammo.
#include "client_hud.h"

namespace iw2view {

// HUD: the scope and binocular overlay.
void hudScopeOverlay(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    auto& world = ctx.setup.world;
    auto& pweapon = ctx.items.pweapon;
    auto& killcamRig = ctx.items.killcamRig;
    auto& scopeQuads = hf.scopeQuads;
    const auto& sc = hf.sc;
    const auto& left43 = hf.left43;
    // Scope overlay (0x4bcdd0 → 0x4bca90): the weapon's adsOverlayShader, white with the overlay alpha. Wider than
    // 320 or taller than 240 (adsOverlayWidth / Height, virtual units): one quad of that size centred on the
    // view; else four quads of that size around the centre, mirrored (u and/or v flipped) towards the right and
    // bottom. Outside it (0x4bc980) the rest of the screen is filled with the same material: left and right
    // strips with u = 0 (t 0..1), top and bottom with v = 0 (s 0..1). The centre is the screen centre: 0x4bcdd0 draws only while the overlay test
    // 0x4bc8a0 holds, and then the gun angles of 0x4b60e0 are the final view angles, so the projection 0x4bc6e0 of their direction
    // onto the view is (0, 0) (docs/spec/weapons.md "Scope overlay centre"); the sway is already in the view angles. TODO(spec):
    // adsOverlayReticle drawing.
    // On a turret 0x4bd760 draws only the turret reticle, so the overlay is not drawn (the aim state is kept).
    if (const float sa = world ? game::scopeOverlayDrawAlpha(scopeAlpha(ctx), world->playerOnTurret()) : 0.0f; sa > 0) {
        // The overlay's weapon: the client's own, or in a killcam the followed client's recorded view weapon.
        auto overlayField = [&](const char* k) -> std::string {
            if (!killcamRig.active) return pweapon.field(k);
            const game::MpViewState& vs = killcamRig.view.view;
            return killcamField(ctx, vs.viewWeapon.empty() ? killcamRig.view.weapon : vs.viewWeapon, k);
        };
        const std::string shader = overlayField("adsOverlayShader");
        const int tex = shader.empty() ? -1 : materialTexture(ctx, shader);
        if (tex >= 0) {
            const float ow = float(std::atof(overlayField("adsOverlayWidth").c_str())), oh = float(std::atof(overlayField("adsOverlayHeight").c_str()));
            const float cx = left43 + 320.0f * sc, cy = 240.0f * sc;
            const uint8_t col[4] = {255, 255, 255, uint8_t(sa * 255.0f)};
            auto quad = [&](float x0, float y0, float x1, float y1, float s0, float t0, float s1, float t1) {
                Quad2D q{x0, y0, x1, y1, s0, t0, s1, t1};
                std::memcpy(q.rgba, col, 4);
                q.texture = tex;
                scopeQuads.push_back(q);
            };
            float l, r, t, b;
            if (ow > 320.0f || oh > 240.0f) {
                l = cx - ow * 0.5f * sc; t = cy - oh * 0.5f * sc; r = l + ow * sc; b = t + oh * sc;
                quad(l, t, r, b, 0, 0, 1, 1);
            } else {
                l = cx - ow * sc; t = cy - oh * sc; r = cx + ow * sc; b = cy + oh * sc;
                quad(l, t, cx, cy, 0, 0, 1, 1);
                quad(cx, t, r, cy, 1, 0, 0, 1);
                quad(l, cy, cx, b, 0, 1, 1, 0);
                quad(cx, cy, r, b, 1, 1, 0, 0);
            }
            const float sw = float(w), sh = float(h);
            if (l > 0) quad(0, 0, l, sh, 0, 0, 0, 1);
            if (r < sw) quad(r, 0, sw, sh, 0, 0, 0, 1);
            if (t > 0) quad(l, 0, r, t, 0, 0, 1, 0);
            if (b < sh) quad(l, b, r, sh, 0, 0, 1, 0);
        }
    }
}

// HUD: the cursor hint.
void hudCursorHint(ClientState& ctx, HudFrame& hf) {
    const uint32_t h = hf.h;
    auto& input = ctx.setup.input;
    auto& cursorHint = ctx.setup.cursorHint;
    auto& world = ctx.setup.world;
    auto& loc = ctx.items.loc;
    auto& cursorHintItem = ctx.hud.cursorHintItem;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    const auto& left43 = hf.left43;
    // Cursor hint (ownerdraw CG_CURSORHINT, 0x4a9b50) for what the use key would use. Icon (0xf5b4a8 by hint,
    // registered at 0x4a2ca6…): 2 gfx/icons/hint_usable, 3 hint_health, 4 hint_friendly, a weapon hint the
    // weapon's hudIcon (else hint_usable, 0x4b3cb7), twice as wide with wideListIcon. Text: the hint string
    // localized ("Hint String", 0x4a9ac0) with &&1 = the key bound to +activate (else KEY_USE); weapon hints
    // only for turret-class weapons. Rect: menu "Cursorhints" "0 70 40 40" centred → (320, 310) virtual.
    // With text: x = rect.x − (icon width + text width)/2, text baseline rect.y + text height/2, icon right of
    // it at y = rect.y − h/2; without: icon at x = rect.x − icon width/2, y = rect.y. cg_cursorHints default
    // 3 (no pulse; registered 0x4a1123 with 3, 0, 4). Fade (0x4a9b50 → 0x4b0900 with 100 ms): while a hint is
    // set (0x4a9960) its start time is the current time and the duration cg_hintFadeTime (int, default 100 ms,
    // 0 .. INT_MAX, registered 0x4a1163); once it is gone the last hint stays for that duration and its
    // colour alpha is remaining / 100 (1 while more than 100 ms remain), then the hint is cleared. The colour
    // (1, 1, 1, alpha) goes to the icon draw (0x4d4790 colour argument); the text takes it too (assumed, the
    // 0x4c3790 colour argument was not traced). HINT_HEALTH without a string index (0x4a9cc1..0x4a9ce5) uses the localized
    // PLATFORM_PICKUPHEALTH with the +activate key substituted (same path as a hint string).
    float hintFade = 1.0f;
    if (world) {
        const auto& cur = world->playerUseHint();
        hintFade = cursorHint.update({cur.hint, cur.weapon, cur.text}, cgNowMs(ctx));
        if (static const bool hintLog = std::getenv("IW2_HINT_LOG") != nullptr; hintLog) { // debug: one line per change of the drawn hint
            static std::string lastLine;
            const std::string line = hintFade < 0 ? std::string("none") : "hint " + std::to_string(cursorHint.held().hint) + " weapon '" + cursorHint.held().weapon +
                                     "' text '" + cursorHint.held().text + "'" + (cur.hint != 0 || !cur.weapon.empty() ? "" : " (fading)");
            if (line != lastLine) log::Trace("hint") << "[hint] t=" << cgNowMs(ctx) << " " << line << "\n";
            lastLine = line;
        }
    } else cursorHint.reset();
    // On a turret the hint is the gun's drop hint (its icon and dropHintString): the draw has no turret test.
    if (world && cursorHintItem && hintFade >= 0.0f) {
        const auto& uh = cursorHint.held();
        std::string text = uh.text;
        if (text.empty() && uh.weapon.empty() && uh.hint == 3 && loc.find("PLATFORM_PICKUPHEALTH")) text = "PLATFORM_PICKUPHEALTH";
        const game::CursorHintIcon hintIcon = game::cursorHintIcon(uh, uh.weapon.empty() ? nullptr : world->weapon(uh.weapon));
        const std::string& icon = hintIcon.material;
        const bool wide = hintIcon.wide;
        if (!icon.empty()) {
            const float rx = 320.0f, ry = 310.0f, rw = 40.0f, rh = 40.0f;
            const float iw = (wide ? 2.0f : 1.0f) * rw;
            const uint8_t white[4] = {255, 255, 255, uint8_t(hintFade * 255.0f)};
            float ix = rx - iw * 0.5f, iy = ry;
            if (!text.empty()) {
                text = game::localizeTextMessage(text, [&](const std::string& k) { return loc.find(k); }); // 0x14 / 0x15 pieces (0x4eb9b0)
                auto keys = input.keysFor("+activate");
                std::string key = keys.empty() ? std::string() : keys.front();
                if (key.empty()) { const std::string* k = loc.find("KEY_USE"); key = k ? *k : "KEY_USE"; }
                if (const auto at = text.find("&&1"); at != std::string::npos) text = text.substr(0, at) + key + text.substr(at + 3);
                const float ts = cursorHintItem->textScale;
                const float fs = ts * float(h) / 480.0f;
                if (const assets::Font* f = font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
                    const float gs = ts * 48.0f / float(f->pixelHeight);
                    float tw = 0;
                    for (unsigned char ch : text)
                        if (const auto* g = f->find(ch)) tw += float(g->dx) * gs;
                    const float textH = float(int(ts * 48.0f));
                    const float x0 = rx - (iw + tw) * 0.5f;
                    hudText(ctx, out, text, left43 + x0 * sc, (textH * 0.5f + ry) * sc, gs * sc, *f, white, 0.0f, 1.0f,
                            cursorHintItem->textStyle); // style: the item's (0x4a9d38)
                    ix = x0 + tw;
                    iy = ry - rh * 0.5f;
                }
            }
            Quad2D q{left43 + ix * sc, iy * sc, 0, 0};
            q.x1 = q.x0 + iw * sc;
            q.y1 = q.y0 + rh * sc;
            std::memcpy(q.rgba, white, 4);
            q.texture = materialTexture(ctx, icon);
            out.push_back(q);
        }
    }
}

// HUD: the damage flash and direction icons.
void hudDamage(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    const Camera& c = hf.c;
    auto& world = ctx.setup.world;
    auto& viewImp = ctx.items.viewImp;
    auto& damageIcons = ctx.commands.damageIcons;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    const auto& left43 = hf.left43;
    // Damage direction icons (0x4bdcb0): for each slot alive (0 < elapsed < cg_hudDamageIconTime 2000), the
    // material hit_direction as a quad of cg_hudDamageIconWidth 128 × cg_hudDamageIconHeight 64 screen pixels,
    // cg_hudDamageIconOffset 128 below the screen centre, turned clockwise by view yaw − icon yaw about the
    // centre (0x4b0490); alpha 2 − 2 · elapsed / duration, at most 1. Not under a scope overlay
    // (cg_hudDamageIconInScope 0). The corner-to-UV order of the gfx quad draw (0x617b68, render command 0x12, handler
    // 0x1002f280) is (0,0) (1,0) (1,1) (0,1) for the corners in the order given.
    // The red damage flash (0x4bdbe0, MP 0x4c99f0; docs/spec/ui.md "Damage feedback"), right before the direction icons:
    // the whole screen (from −10, 10 past the size) in (0.2, 0, 0) with the flash alpha.
    if (world) {
        if (const float fa = viewImp.damageFlashAlpha(cgNowMs(ctx)); fa > 0) {
            if (static const bool tr = std::getenv("IW2_DAMAGE_TRACE") != nullptr; tr)
                log::tracef("damage", "damagetrace t=%lld flash=%.3f\n", (long long)cgNowMs(ctx), double(fa));
            Quad2D q{-10.0f, -10.0f, float(w) + 10.0f, float(h) + 10.0f};
            q.rgba[0] = uint8_t(game::ViewImpulses::kDamageFlashRgb[0] * 255.0f);
            q.rgba[1] = q.rgba[2] = 0;
            q.rgba[3] = uint8_t(std::clamp(fa, 0.0f, 1.0f) * 255.0f);
            out.push_back(q);
        }
    }
    if (world && !(scopeAlpha(ctx) > 0)) {
        const int64_t nowMs = cgNowMs(ctx);
        const float W = 128.0f, H = 64.0f, O = 128.0f;
        const float px[4] = {W * 0.5f, -W * 0.5f, -W * 0.5f, W * 0.5f}, py[4] = {O + H, O + H, O, O};
        const float cxs = left43 + 320.0f * sc, cys = 240.0f * sc;
        for (const auto& di : damageIcons) {
            const int64_t el = nowMs - di.start;
            if (!(el > 0 && el < di.duration)) continue;
            float a = 2.0f - float(el + el) / float(di.duration);
            if (a - 1.0f >= 0) a = 1.0f;
            const float ang = (c.yaw - di.yaw) * float(M_PI) / 180.0f, cs = std::cos(ang), sn = std::sin(ang);
            Quad2D q{0, 0, 0, 0};
            q.free = true;
            for (int k = 0; k < 4; ++k) {
                q.qx[k] = cs * px[k] + cxs - sn * py[k];
                q.qy[k] = cs * py[k] + sn * px[k] + cys;
            }
            q.rgba[3] = uint8_t(std::clamp(a, 0.0f, 1.0f) * 255.0f);
            q.texture = materialTexture(ctx, "hit_direction");
            out.push_back(q);
        }
    }
}

// HUD: the mantle, hold-breath and invalid-command hints.
void hudUseHints(ClientState& ctx, HudFrame& hf) {
    const uint32_t h = hf.h;
    auto& input = ctx.setup.input;
    auto& world = ctx.setup.world;
    auto& pweapon = ctx.items.pweapon;
    auto& loc = ctx.items.loc;
    auto& mantleHintItem = ctx.console.mantleHintItem;
    auto& invalidCmdItem = ctx.console.invalidCmdItem;
    auto& invalidCmd = ctx.console.invalidCmd;
    auto& holdBreathItem = ctx.console.holdBreathItem;
    auto& menuEnv = ctx.console.menuEnv;
    auto& mantleHint = ctx.commands.mantleHint;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    const auto& left43 = hf.left43;
    // Mantle hint (ownerdraw CG_MANTLE_HINT, 0x4a9f90): PLATFORM_MANTLE with &&1 = the key bound to +gostand (else
    // +moveup, 0x4cdbf0), then the hint_mantle icon right of it; both centred on the item rect's x. The rect is
    // the menu's "0 130 40 40" with HORIZONTAL_ALIGN_CENTER / VERTICAL_ALIGN_CENTER: (320, 370) virtual, 40×40.
    // Text at x = rect.x − (text width + rect.w)/2 with its baseline at rect.y + text height/2; the icon at
    // (that x + text width, rect.y − rect.h/2). The item's textstyle goes to the text draw (see hudText).
    // Gate (0x4a9f90): cg_drawMantleHint (0x1040c2c, bool default 1, registered 0x4a1282) and cg_drawpaused are on,
    // +scores is not held, cl_paused (0x104309c) is 0, and the player state's mantle hint bit 8 (0xf70e8c) is set.
    if (world && mantleHint && mantleHintItem && !input.objectivesHeld() && menuEnv.getCvar("cg_drawMantleHint") != "0" &&
        menuEnv.getCvar("cg_drawpaused") != "0" /* 0x4a9fb1 */ && std::atoi(menuEnv.getCvar("cl_paused").c_str()) == 0) { // 0xf791fc (+scores held, 0x4a4d40) hides it (0x4a9fc2)
        const float ts = mantleHintItem->textScale;
        const float fs = ts * float(h) / 480.0f;
        const assets::Font* f = font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont");
        const std::string* t = loc.find("PLATFORM_MANTLE");
        std::string text = t ? *t : "PLATFORM_MANTLE";
        auto keys = input.keysFor("+gostand");
        if (keys.empty()) keys = input.keysFor("+moveup");
        if (const auto at = text.find("&&1"); at != std::string::npos)
            text = text.substr(0, at) + (keys.empty() ? std::string() : keys.front()) + text.substr(at + 3);
        if (f) {
            const float gs = ts * 48.0f / float(f->pixelHeight);
            float tw = 0;
            for (unsigned char ch : text)
                if (const auto* g = f->find(ch)) tw += float(g->dx) * gs;
            const float textH = float(int(ts * 48.0f));
            const float rx = 320.0f, ry = 370.0f, rw = 40.0f, rh = 40.0f;
            const float x0 = rx - (tw + rw) * 0.5f;
            const uint8_t white[4] = {255, 255, 255, 255};
            hudText(ctx, out, text, left43 + x0 * sc, (textH * 0.5f + ry) * sc, gs * sc, *f, white, 0.0f, 1.0f,
                    mantleHintItem->textStyle); // style: the item's (0x4aa05b)
            Quad2D q{left43 + (x0 + tw) * sc, (ry - rh * 0.5f) * sc, 0, 0};
            q.x1 = q.x0 + rw * sc;
            q.y1 = q.y0 + rh * sc;
            std::memcpy(q.rgba, white, 4);
            q.texture = materialTexture(ctx, "hint_mantle");
            out.push_back(q);
        }
    }
    // Hold-breath hint (ownerdraw CG_HOLD_BREATH_HINT 71, 0x4a9e30; menu "HoldBreathHint" "0 -130 0 0" centred =
    // (320, 110) virtual): shown with cg_drawBreathHint (default 1), the 2D hud on, no objectives screen, not paused,
    // pm_flags 0x4000 clear, the current weapon's weaponClass != item (9) with an adsOverlayReticle (def +0x278 != 0)
    // and the aim fraction (0xf709a0) exactly 1.0. Text PLATFORM_HOLD_BREATH with &&1 = the key bound to +holdbreath,
    // else +melee_breath, else +breath_binoculars (0x4cdbf0), white, the item's textscale / textstyle; x = rect.x −
    // int(width / 2), baseline y = rect.y (no half-height offset, unlike the mantle hint). Hidden in a vehicle
    // (the weapon lookup 0x4dc6a0 -> 0x4dc660 then finds a turret-type weapon only). pm_flags 0x4000 is the
    // hold-breath flag of PM_UpdateHoldBreath 0x4dd350 (PlayerState::holdingBreath): the hint is hidden while it is set.
    if (world && world->player() && holdBreathItem && !input.objectivesHeld() /* 0xf791fc, 0x4a9e5d */ && menuEnv.getCvar("cg_drawpaused") != "0" /* 0x4a9e4c */ && menuEnv.getCvar("cl_paused") != "1" /* 0x104309c */ && !(world->playerPmFlags() & 0x20000) && !(world->playerPmFlags() & 0x4000) && pweapon.adsFrac() == 1.0f) {
        const std::string reticle = pweapon.field("adsOverlayReticle");
        if (!reticle.empty() && reticle != "none" && pweapon.field("weaponClass") != "item") {
            const float ts = holdBreathItem->textScale;
            const float fs = ts * float(h) / 480.0f;
            if (const assets::Font* f = font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
                const std::string* t = loc.find("PLATFORM_HOLD_BREATH");
                std::string text = t ? *t : "PLATFORM_HOLD_BREATH";
                auto keys = input.keysFor("+holdbreath");
                if (keys.empty()) keys = input.keysFor("+melee_breath");
                if (keys.empty()) keys = input.keysFor("+breath_binoculars");
                if (const auto at = text.find("&&1"); at != std::string::npos)
                    text = text.substr(0, at) + (keys.empty() ? std::string() : keys.front()) + text.substr(at + 3);
                const float gs = ts * 48.0f / float(f->pixelHeight);
                float tw = 0;
                for (unsigned char ch : text)
                    if (const auto* g = f->find(ch)) tw += float(g->dx) * gs;
                const uint8_t white[4] = {255, 255, 255, 255};
                hudText(ctx, out, text, left43 + (320.0f - float(int(tw * 0.5f))) * sc, 110.0f * sc, gs * sc, *f, white, 0.0f, 1.0f,
                        holdBreathItem->textStyle);
            }
        }
    }
    // Invalid-command hint (ownerdraw CG_INVALID_CMD_HINT 110, 0x4aa550; menu "InvalidCmdHint" "0 -130 0 0" centred =
    // (320, 110), textscale .35 shadowed): state 0xf79694 set by 0x4ba860 (restarts the time 0xf79698 only on a change) is
    // reset to 0 once cg_invalidCmdHintDuration (0xf56984, default 1800 ms) has passed. 1 WEAPON_NO_AMMO, 2
    // WEAPON_NO_FRAG_GRENADE, 3 WEAPON_NO_SMOKE_GRENADE, 4 GAME_STAND_BLOCKED, 5 GAME_CROUCH_BLOCKED (localized). Alpha =
    // (elapsed mod b) / b with b = cg_invalidCmdHintBlinkInterval (0xf5bcdc, default 600 ms, min 1): a sawtooth, written into
    // the item colour's alpha. Text x = rect.x - round(int(width) / 2), baseline y = rect.y. Set by player events 0xc9 / 0xca
    // (no offhand of the class, 0x4baf57 / 0x4baf7f), 0x92 (the weapon ran dry: an empty non-grenade weapon fired
    // (0x4deb70) or the last round of a clipOnly weapon (0x4de4c0); the handler 0x4baeb6 acts for the local client only)
    // and 0x8d / 0x8e with parm 1 / 2 (game::InvalidCmdHint, tests/test_invalidcmdhint.cpp).
    if (world && invalidCmdItem && invalidCmd.state != 0) {
        const int64_t nowMs = cgNowMs(ctx);
        if (invalidCmd.update(nowMs)) {
            const std::string key = game::InvalidCmdHint::key(invalidCmd.state);
            const std::string* t = loc.find(key);
            const std::string text = t ? *t : key;
            const float ts = invalidCmdItem->textScale;
            const float fs = ts * float(h) / 480.0f;
            if (const assets::Font* f = font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
                const float alpha = invalidCmd.alpha(nowMs);
                const float gs = ts * 48.0f / float(f->pixelHeight);
                float tw = 0;
                for (unsigned char ch : text)
                    if (const auto* g = f->find(ch)) tw += float(g->dx) * gs;
                const float half = std::nearbyint(float(int(tw)) * 0.5f + 9.3e-10f);
                uint8_t col[4];
                for (int k = 0; k < 3; ++k) col[k] = uint8_t(std::clamp(invalidCmdItem->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
                col[3] = uint8_t(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
                hudText(ctx, out, text, left43 + (320.0f - half) * sc, 110.0f * sc, gs * sc, *f, col, 0.0f, 1.0f, invalidCmdItem->textStyle);
            }
        }
    }
}

// HUD: the crosshair and the turret / vehicle reticles.
void hudCrosshair(ClientState& ctx, HudFrame& hf) {
    const Camera& c = hf.c;
    auto& world = ctx.setup.world;
    auto& pweapon = ctx.items.pweapon;
    auto& killcamRig = ctx.items.killcamRig;
    auto& menuEnv = ctx.console.menuEnv;
    auto& hudAimSpread = ctx.commands.hudAimSpread;
    auto& hudViewHeight = ctx.commands.hudViewHeight;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    const auto& left43 = hf.left43;
    // Crosshair (cgame 0x4bd760). On a turret (eFlags & 0x300) only the turret's: with cg_drawTurretCrosshair (1)
    // and cg_crosshairAlpha (1) ≥ 0.01, its weapon's reticleCenter, reticleCenterSize virtual units square,
    // centred (0x4bcef0). In a vehicle the vehicle's turret weapon (0x4bd000). Otherwise the hand weapon's
    // with alpha (1 − scope overlay alpha) · cg_crosshairAlpha (0x4bce70) when ≥ 0.01, not at full aim
    // (cg_drawGun 1), and not in weapon states 1, 2, 5, 10, 11 (0x4bd110, cg_drawCrosshair 1).
    // The colours (0x4bce70, verified): see below. The sway projection (0x4bc6e0) is (0, 0) except with
    // cg_crosshairDynamic 1 or cg_drawGun 0, so nothing to draw by default.
    // In a killcam the copied player state's turret bits decide (the followed client's turret use, not the own one).
    const bool killcamTurret = killcamRig.active && killcamRig.view.onTurret();
    const bool onTurretHud = world && (killcamRig.active ? killcamTurret : world->playerOnTurret());
    const bool inVehicleHud = world && (world->playerPmFlags() & 0x20000) && !(world->playerPmFlags() & 0x80000);
    // Paused with cg_drawpaused set hides the turret reticle (0x4bcef0, 0x4bcf03..0x4bcf1b) and the hand crosshair (0x4bd110,
    // 0x4bd11c); the vehicle weapon reticle (0x4bd000) has no such test.
    const bool pausedHide = menuEnv.getCvar("cl_paused") == "1" && menuEnv.getCvar("cg_drawpaused") != "0";
    if ((onTurretHud && !pausedHide) || (inVehicleHud && !onTurretHud)) {
        // 0x4bd000: the vehicle's weapon reticle, drawn unconditionally (the 0x4bd110 conditions are not checked there).
        std::string tw = onTurretHud ? world->playerTurretWeapon() : world->playerVehicleTurretWeapon();
        if (killcamTurret) { // the followed client's turret (viewLockEntity)
            tw.clear();
            for (const auto& te : world->entities())
                if (te->number == killcamRig.view.turretEntity && te->turret) tw = te->turret->weapon;
        }
        const auto* td = tw.empty() ? nullptr : world->weapon(tw);
        const std::string reticle = td && td->count("reticlecenter") ? td->at("reticlecenter") : std::string();
        const float size = td && td->count("reticlecentersize") ? float(std::atof(td->at("reticlecentersize").c_str())) : 0.0f;
        if (!reticle.empty() && size > 0) {
            Quad2D q{left43 + (320.0f - size * 0.5f) * sc, (240.0f - size * 0.5f) * sc, 0, 0};
            q.x1 = q.x0 + size * sc;
            q.y1 = q.y0 + size * sc;
            // The crosshair colour (the turret's 0x4bcf7c and the vehicle weapon's 0x4bd07f -> 0x4bce70; MP 0x4c8e1e ->
            // 0x4c8d50, the friendly case only): green on a friendly, single player red on an enemy.
            const std::array<float, 3> tint = game::crosshairRgb(world->playerCrosshairFlags(), !world->multiplayer());
            for (int k = 0; k < 3; ++k) q.rgba[k] = uint8_t(tint[size_t(k)] * 255.0f);
            q.texture = materialTexture(ctx, reticle);
            out.push_back(q);
        }
    }
    // The weapon the crosshair reads: the client's own, or in a killcam the followed client's recorded one (the copied
    // player state's weapon, state and aim fraction; docs/spec/mp-hud.md "The recorded view state").
    struct HudWeapon {
        bool equipped = false;
        std::string name;
        int state = 0;
        float adsFrac = 0, aimSpread = 255, viewHeight = 60;
        bool zoomingIn = true, cooking = false;
        int fuseMs = 0;
        std::function<std::string(const char*)> field;
    } hw;
    if (killcamRig.active) {
        const game::MpViewState& vs = killcamRig.view.view;
        const std::string vw = vs.viewWeapon.empty() ? killcamRig.view.weapon : vs.viewWeapon;
        hw.equipped = !vw.empty() && world && world->weapon(vw);
        hw.name = vw;
        hw.state = vs.weaponState;
        hw.adsFrac = vs.adsFrac;
        hw.aimSpread = vs.aimSpread;
        hw.viewHeight = vs.viewHeight;
        hw.zoomingIn = vs.adsHeld;
        hw.field = [&, vw](const char* k) { return killcamField(ctx, vw, k); };
    } else {
        hw.equipped = pweapon.equipped();
        hw.name = pweapon.name();
        hw.state = pweapon.stateNumber();
        hw.adsFrac = pweapon.adsFrac();
        hw.aimSpread = hudAimSpread;
        hw.viewHeight = hudViewHeight;
        hw.zoomingIn = pweapon.adsZoomingIn();
        hw.cooking = pweapon.cooking();
        hw.fuseMs = pweapon.fuseMs();
        hw.field = [&](const char* k) { return pweapon.field(k); };
    }
    const int wst = hw.state;
    const float crossAlpha = 1.0f - (world ? scopeAlpha(ctx) : 0.0f);
    // cg_drawCrosshair (bool, default 1; 0x4bd129) off: no hand crosshair (the turret and vehicle reticles do not test it).
    const bool crossOn = menuEnv.getCvar("cg_drawCrosshair") != "0" && menuEnv.getCvar("cg_drawcrosshair") != "0";
    const bool drawCross = crossOn && !pausedHide && !onTurretHud && !inVehicleHud && crossAlpha >= 0.01f && hw.adsFrac != 1.0f &&
                           wst != 1 && wst != 2 && wst != 5 && wst != 10 && wst != 11;
    // Look (0x4bd760 → 0x4bd2c0 centre, 0x4bd520 sides). Aiming (0x4bd230, fraction past 1 − adsCrosshairInFrac
    // while zooming in, adsCrosshairOutFrac out): scale 1 − f/2 and the centre moved down by 480 / fov_y ·
    // adsAimPitch · f. cg_crosshairDynamic (0) keeps it otherwise at the screen centre. Alpha (0x4bd450):
    // (1 − aim spread / 255) · cg_crosshairAlpha (1) · (1 − scope alpha), at least cg_crosshairAlphaMin (0).
    // Centre: reticleCenter, reticleCenterSize · scale (+ fuse % 1000 · 0.01 while cooking a cookOffHold
    // grenade). Sides: reticleSide, reticleSideSize · scale square, at d = max(reticleMinOfs,
    // tan(spread · scale) / tan(fov_y / 2) · 240) − hipReticleSidePos · size from the centre, spread = hip min
    // + (max − min) · aim spread / 255 (0x4bd3a0, 0x4dceb0); top 0°, right 90°, bottom 180°, left 270°, with
    // the 0.125 · size placement terms of 0x4bd4a0.
    if (hw.equipped && drawCross) {
        auto num = [&](const char* k) { return float(std::atof(hw.field(k).c_str())); };
        float scale = 1.0f, offY = 0.0f;
        const float fovY = 2.0f * std::atan(std::tan(c.fovX43 * 0.5f * float(M_PI) / 180.0f) * 0.75f) * 180.0f / float(M_PI);
        if (const float af = hw.adsFrac; af != 0) {
            const float cf = num(hw.zoomingIn ? "adsCrosshairInFrac" : "adsCrosshairOutFrac");
            float t = af - (1.0f - cf);
            if (t > 0 && cf != 0) {
                t /= cf;
                scale = 1.0f - 0.5f * t;
                offY = 480.0f / fovY * num("adsAimPitch") * t;
            }
        }
        const float alpha = std::max((1.0f - hw.aimSpread / 255.0f) * 1.0f * crossAlpha, 0.0f);
        const float cx = 320.0f, cy = 240.0f + offY;
        // Colour (0x4bce70): pm_flags 0x100000 → (0.25, 1, 0.25); 0x200000 with cg_crosshairEnemyColor (1) →
        // (1, 0.25, 0.25); else white.
        const uint32_t chf = world ? world->playerCrosshairFlags() : 0;
        const std::array<float, 3> tint = game::crosshairRgb(chf, !(world && world->multiplayer())); // MP 0x4c8d50: no enemy colour
        const uint8_t col[4] = {uint8_t(tint[0] * 255.0f), uint8_t(tint[1] * 255.0f), uint8_t(tint[2] * 255.0f),
                                uint8_t(std::clamp(alpha, 0.0f, 1.0f) * 255.0f)};
        auto pic = [&](float x, float y, float sz, const std::string& mat, int rot) {
            Quad2D q{left43 + x * sc, y * sc, 0, 0};
            q.x1 = q.x0 + sz * sc;
            q.y1 = q.y0 + sz * sc;
            std::memcpy(q.rgba, col, 4);
            q.texture = materialTexture(ctx, mat);
            q.rot = rot;
            out.push_back(q);
        };
        const std::string center = hw.field("reticleCenter"), side = hw.field("reticleSide");
        if (!center.empty()) {
            float cs = num("reticleCenterSize");
            if (hw.cooking && hw.fuseMs != 0)
                cs += float(hw.fuseMs % 1000) * 0.01f;
            cs *= scale;
            pic(cx - cs * 0.5f, cy - cs * 0.5f, cs, center, 0);
        }
        if (!side.empty()) {
            const float size = num("reticleSideSize") * scale;
            if (const auto* d = world ? world->weapon(hw.name) : nullptr) {
                auto fld = [&](const char* k) { auto it = d->find(k); return it == d->end() ? 0.0f : float(std::atof(it->second.c_str())); };
                game::HipSpread hs;
                hs.standMin = fld("hipspreadstandmin"); hs.duckedMin = fld("hipspreadduckedmin"); hs.proneMin = fld("hipspreadpronemin");
                hs.max = fld("hipspreadmax"); hs.duckedMax = fld("hipspreadduckedmax"); hs.proneMax = fld("hipspreadpronemax");
                const auto range = game::hipSpreadRange(hs, hw.viewHeight);
                const float spread = range[0] + (range[1] - range[0]) * hw.aimSpread / 255.0f;
                float px = std::tan(spread * scale * float(M_PI) / 180.0f) / std::tan(fovY * float(M_PI) / 180.0f * 0.5f) * 240.0f;
                px = std::max(px, num("reticleMinOfs"));
                const float sp = px - num("hipReticleSidePos") * size, k = size * 0.125f;
                pic(cx - size * 0.5f, cy - size - sp - k, size, side, 0);
                pic(sp + cx, cy - size * 0.5f, size, side, 1);
                pic(cx - size * 0.5f - k, sp + cy, size, side, 2);
                pic(cx - size - sp - k, cy - size * 0.5f - k, size, side, 3);
            }
        }
    }
}

// HUD: the grenade indicator.
void hudGrenadeIndicator(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    const Camera& c = hf.c;
    auto& world = ctx.setup.world;
    auto& menuEnv = ctx.console.menuEnv;
    auto& hudViewHeight = ctx.commands.hudViewHeight;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    // Grenade indicator (cgame 0x4be210, after the crosshair, only with pm_type < 4): for each grenade at rest (|trDelta|^2
    // <= 1) within range (src/game/grenadeindicator.h) a hud_grenadepointer box and a hud_grenadeicon box around the screen centre,
    // colour white with the pulsing alpha. Not under a scope overlay unless cg_hudGrenadeIconInScope (0).
    // The entity state's pos.trBase / pos.trDelta come from World::hudGrenades (a flying grenade keeps its launch / last bounce base,
    // a resting one has base = origin and delta 0). TODO(spec): [how the 0x793940 / 0x793944 scales are derived (0x440b70) is not traced] they are taken as
    // the uniform virtual-unit scale (height / 480) used elsewhere here.
    if (world && world->player() && (!(scopeAlpha(ctx) > 0) || std::atof(menuEnv.getCvar("cg_hudGrenadeIconInScope").c_str()) != 0.0) &&
        !(world->player()->obj->get("health").isNumber() && world->player()->obj->get("health").asInt() <= 0)) {
        const game::GrenadeIndicatorCfg gcfg;
        const std::array<float, 3> pOrigin{c.pos.x, c.pos.y, c.pos.z - hudViewHeight};
        const float ga = game::grenadeIndicatorAlpha(gcfg, cgNowMs(ctx));
        for (const auto& g : world->hudGrenades()) {
            const std::array<float, 3> gb{g.base[0], g.base[1], g.base[2]}, gd{g.delta[0], g.delta[1], g.delta[2]};
            if (!game::grenadeIndicatorVisible(gcfg, gb, gd, pOrigin, hudViewHeight)) continue;
            const float ang = game::grenadeIndicatorAngle(gb[0] - pOrigin[0], gb[1] - pOrigin[1], c.yaw);
            const auto lay = game::grenadeIndicatorLayout(gcfg, float(w) * 0.5f, float(h) * 0.5f, sc, sc, ang);
            const struct { const game::GrenadeIndicatorQuad* quad; const char* mat; } parts[2] = {{&lay.pointer, "hud_grenadepointer"}, {&lay.icon, "hud_grenadeicon"}};
            for (const auto& part : parts) {
                Quad2D q{0, 0, 0, 0};
                q.free = true;
                for (int k = 0; k < 4; ++k) {
                    q.qx[k] = part.quad->xy[size_t(k) * 2];
                    q.qy[k] = part.quad->xy[size_t(k) * 2 + 1];
                }
                q.rgba[3] = uint8_t(std::clamp(ga, 0.0f, 1.0f) * 255.0f);
                q.texture = materialTexture(ctx, part.mat);
                out.push_back(q);
            }
        }
    }
}

// HUD: the hit marker.
void hudHitMarker(ClientState& ctx, HudFrame& hf) {
    auto& world = ctx.setup.world;
    auto& menuEnv = ctx.console.menuEnv;
    auto& frontStack = *ctx.frontend.frontStack;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    const auto& left43 = hf.left43;
    const auto& hitMode = hf.hitMode;
    // Hit marker (option iw2_hitMarker, src/game/hitmarker.h), single player: drawn after the script elements and the scope
    // overlay; hidden with menus open, while paused and while the player is dead.
    if (world && world->player() && frontStack.empty() && menuEnv.getCvar("cl_paused") != "1" && hitMode != game::HitMarkerMode::Off &&
        !(world->player()->obj->get("health").isNumber() && world->player()->obj->get("health").asInt() <= 0)) {
        const game::HitMarkerLook look;
        if (const float ha = game::hitMarkerAlpha(cgNowMs(ctx), world->playerHitMarkerMs(), look); ha > 0) {
            Quad2D q{left43 + (320.0f + look.offset) * sc, (240.0f + look.offset) * sc, 0, 0};
            q.x1 = q.x0 + look.size * sc;
            q.y1 = q.y0 + look.size * sc;
            const auto col = game::hitMarkerColor(hitMode, world->playerHitMarkerMs(), world->playerHitMarkerKillMs());
            std::copy(col.begin(), col.end(), q.rgba);
            q.rgba[3] = uint8_t(std::clamp(ha, 0.0f, 1.0f) * 255.0f + 0.5f);
            q.texture = materialTexture(ctx, "damage_feedback");
            out.push_back(q);
        }
    }
}

// HUD: the single-player crosshair target names.
void hudTargetNames(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    auto& world = ctx.setup.world;
    auto& loc = ctx.items.loc;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    // Crosshair target names (cgame 0x4bf8b0, drawn when cl_paused is 0): the server's configstrings 0xb / 0xc (0x534aa0:
    // the target actor's name and weapon display name) as localized text at CENTER/CENTER alignment (0x440e60 mode 2):
    // line 1 at (+25, -2) in green (0 1 0 1), line 2 at (+25, +18) in white alpha 0.7, textscale 1/3, style 3
    // (shadowed), baseline at y, left aligned. The font is the generic branch of 0x4c38e0, inlined at 0x4bf913..0x4bf99b (scale = screen
    // height / 480 * textscale against ui_smallFont, ui_extraBigFont, ui_bigFont: the same thresholds as menuFont). TODO(spec): [fallback not read] the
    // \x15 localization fallback.
    if (world && !world->crosshairNameLine().empty()) {
        const float ts = 1.0f / 3.0f, fs = ts * float(h) / 480.0f;
        if (const assets::Font* f = font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
            const float gs = ts * 48.0f / float(f->pixelHeight) * sc;
            const float cx = float(w) * 0.5f + 25.0f * sc, cy = float(h) * 0.5f;
            auto loca = [&](const std::string& k) { const std::string* t = loc.find(k); return t ? *t : k; };
            const uint8_t green[4] = {0, 255, 0, 255}, white7[4] = {255, 255, 255, uint8_t(0.7f * 255.0f)};
            hudText(ctx, out, loca(world->crosshairNameLine()), cx, cy - 2.0f * sc, gs, *f, green, 0.0f, 1.0f, 3);
            if (!world->crosshairWeaponLine().empty())
                hudText(ctx, out, loca(world->crosshairWeaponLine()), cx, cy + 18.0f * sc, gs, *f, white7, 0.0f, 1.0f, 3);
        }
    }
}

float hudFadeAlpha(ClientState& ctx, HudFrame& hf, int64_t touch, float dvarSeconds, int ticksMs) {
    const auto& drawPausedOn = hf.drawPausedOn;
    if (!drawPausedOn) return 0.0f;
    if (dvarSeconds == 0.0f) return 1.0f;
    const int64_t now = cgNowMs(ctx), el = now - touch;
    if (touch == 0 || el >= ticksMs) return 0.0f;
    const int64_t rem = ticksMs - el;
    return rem >= 700 ? 1.0f : float(rem) / 700.0f;
}

// HUD: ammo, weapon name, offhand items and firemode icon.
void hudWeaponInfo(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    auto& hudFade = ctx.setup.hudFade;
    auto& world = ctx.setup.world;
    auto& pweapon = ctx.items.pweapon;
    auto& weaponSelect = ctx.items.weaponSelect;
    auto& loc = ctx.items.loc;
    auto& hudMenus = *ctx.console.hudMenus;
    auto& menuEnv = ctx.console.menuEnv;
    auto& ammoBackItem = ctx.hud.ammoBackItem;
    auto& fireModeItem = ctx.hud.fireModeItem;
    auto& weapNameItem = ctx.hud.weapNameItem;
    auto& ammoTextItem = ctx.hud.ammoTextItem;
    auto& hudKillcam = ctx.hud.hudKillcam;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    // Ammo counter. Menu "weaponinfo" has rect 0 0 0 0 HORIZONTAL_ALIGN_RIGHT VERTICAL_ALIGN_BOTTOM and its items
    // give no alignment of their own, so they inherit RIGHT/BOTTOM: the negative rects are offsets from the
    // viewable right/bottom edge (exe 0x440e60: RIGHT = x*sx + 0x79397c, the right edge of the window, set up
    // by 0x440a40 from the real resolution; BOTTOM likewise), i.e. NOT from the 4:3 box on a wide screen.
    // The ammo ownerdraws (0x4a7818 …) special-case only vehicles (pm_flags 0x20000), not turrets, so the hand
    // weapon's ammo stays on a turret. Text rule (handler 0x4a7930, both clip and stock valid): clip "%2i"
    // left at rect.x, stock "%3i" right-aligned at rect.x + rect.w, "|" centred in the rect minus 5 (0x591ef0);
    // baseline at rect.y (4c3790 gets the item rect y unchanged). Low-ammo red, the fade alpha and the firemode icon are
    // below. 0x4a76b0 reads maxAmmo from the def registered for the weapon's ammo index (0x1c64750[def +0x1c8] +0x1d4);
    // here the current weapon's own maxAmmo is used. The owner of a shared ammo index is the first registered weapon with that
    // ammoName (0x4dbdc0) and the exe prints a message (0x4dbed7) when sharers differ in maxAmmo; no shipped SP weapon file differs (test_ammoshare),
    // so the two readings give the same number.
    // Fade (0x4a7600 / 0x4b0900): dvar seconds 0 -> 1; else touch == 0 or elapsed >= ticks -> 0, else min(1, (ticks - elapsed) / 700).
    // Ammo backdrop / text use hud_fade_ammodisplay (default 2 s, 0x10438d8) from the ammo touch time; the firemode icon the same dvar
    // but a fixed 0x708 = 1800 ms window from the weapon change time (0xf796e4); the compass hud_fade_compass (default 8 s).
    // cg_drawpaused == 0 forces alpha 0 first (0x4a7600, and inline in the compass / stance handlers 0x4a90e2, 0x4a9222, 0x4a8214).
    [[maybe_unused]] const auto& drawPausedOn = hf.drawPausedOn = menuEnv.getCvar("cg_drawpaused") != "0";
    // MP registers hud_fade_ammodisplay / compass / offhand with 0 s (0x4c3430 in the MP executable): those never fade there.
    [[maybe_unused]] const auto& mpHud = hf.mpHud = world && world->multiplayer();
    const float ammoFadeSec = game::hudFadeDefaultSeconds(game::HudFadeDvar::AmmoDisplay, mpHud);
    const float ammoAlpha = hudFadeAlpha(ctx, hf, hudFade.ammo, ammoFadeSec, 3000) /* SP: hud_fade_ammodisplay default 3.0 (0x4a728a) */;
    const bool inVeh = world && (world->playerPmFlags() & 0x20000); // the ammo ownerdraws draw nothing in a vehicle (0x4a7818)
    // Low stock (0x4a76b0): stock <= 0.2 * maxAmmo (def +0x1d4, clamped to 999; 0 when negative); low clip (0x4a7760): clip <= 0.33 * clipSize
    // (def +0x1d8; false when clipSize <= 0). Both tint red (0.89 0.18 0.01).
    // def +0x1d4 / +0x1d8 are maxAmmo / clipSize: weapon field table 0x5a7e80 (docs/spec/inventory.md; the table is in the
    // packed .data, read at run time), and givemaxammo (0x538020) reads +0x1d4 at 0x538109 for the stock limit.
    // The weapon the weapon-info ownerdraws read (ammo 0x4a79b0 / 0x4a7760 / 0x4a76b0, name 0x4a7da0, firemode icon 0x4a8040): the selected weapon
    // cg.weaponSelect (0xf796e0) when the player owns it (bitset 0xf70e00, bounds-checked against the weapon count), else the player state's
    // weapon (0xf70998). So the display follows the key press at once instead of the end of the drop. While an offhand grenade is out the
    // primary stays shown (the offhand is not the player state's weapon). In a killcam the followed client's archived weapon is the player state's (hudKillcam).
    const std::map<std::string, std::string>* hwDef = hudKillcam && world ? world->weapon(hudKillcam->weapon) : nullptr;
    std::string selKey;
    if (!hudKillcam && world && world->player()) {
        auto lower = [](std::string v) {
            for (char& ch : v) ch = char(std::tolower(static_cast<unsigned char>(ch)));
            return v;
        };
        const std::string cur = lower(pweapon.name()), sel = lower(weaponSelect);
        const game::Inventory& inv = world->inventory(*world->player());
        selKey = game::hudShownWeapon(sel, cur, [&](const std::string& n) { return inv.owned.count(n) != 0; });
        if (selKey != cur) hwDef = world->weapon(selKey);
        else selKey.clear();
        // A grenade being cooked or thrown is the offhand, not the player state's weapon: the ownerdraws keep
        // showing the selected (primary) weapon's name and ammo (ps.weapon stays the primary, ps+208 is the offhand).
        if (!hwDef && pweapon.offhandActive()) hwDef = world->weapon(cur);
    }
    auto hwField = [&](const char* k) -> std::string {
        if (!hwDef) return pweapon.hudField(k);
        std::string key = k;
        for (char& ch : key) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        const auto it = hwDef->find(key);
        return it == hwDef->end() ? std::string() : it->second;
    };
    auto hwNum = [&](const char* k) { return hwDef ? float(std::atof(hwField(k).c_str())) : pweapon.hudNumber(k); };
    const bool hwEquipped = hudKillcam ? hwDef != nullptr : pweapon.equipped();
    const std::string hwName = hudKillcam ? hudKillcam->weapon : !selKey.empty() ? selKey : pweapon.name();
    int hwClip = hudKillcam ? hudKillcam->clip : pweapon.clip(), hwStockRaw = hudKillcam ? hudKillcam->stock : pweapon.stock();
    if (!hudKillcam && hwDef) { // the selected weapon's own clip and stock
        game::Inventory& inv = world->inventory(*world->player());
        hwClip = inv.clip[hwField("clipName")];
        hwStockRaw = inv.ammo[hwField("ammoName")];
    }
    const float maxAmmo = std::min(hwNum("maxAmmo"), 999.0f), clipSize = std::min(hwNum("clipSize"), 999.0f);
    // clipOnly weapons (def +0x340): the clip is "invalid" for the ownerdraw (0x4a7a13) and the displayed stock is the
    // clip count itself (0x4dcd60 without a shared-ammo group returns ps.ammoclip[clipIndex] for them, ps.ammo[ammoIndex]
    // otherwise); the shared-group sum (def +0x1e4 >= 0) is World::hudStock.
    const bool clipOnly = hwNum("clipOnly") != 0.0f;
    int dispStock = clipOnly ? hwClip : hwStockRaw;
    // Shared cap group (def +0x1e4 >= 0, field sharedAmmoCapName): the stock shown is the group sum (0x4dcd60, World::hudStock).
    if (world && !hwName.empty() && !hudKillcam) { // TODO(spec): the killer's shared-group sum
        std::string k = hwName;
        for (char& ch : k) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if (const int g = world->hudGroupStock(k); g >= 0) dispStock = g;
    }
    const bool stockLow = maxAmmo >= 0 && float(std::min(dispStock, 999)) <= maxAmmo * 0.2f;
    const bool clipLow = !clipOnly && clipSize > 0 && float(std::min(hwClip, 999)) <= clipSize * 0.33f;
    if (hwEquipped && !inVeh && ammoAlpha > 0.0f) {
        const float rightEdge = float(w), bottomEdge = float(h); // RIGHT / BOTTOM alignment, safe area 0
        if (ammoBackItem && !ammoBackItem->background.empty()) {
            const auto& r = ammoBackItem->rect;
            Quad2D q{rightEdge + r.x * sc, bottomEdge + r.y * sc, 0, 0};
            q.x1 = q.x0 + r.w * sc;
            q.y1 = q.y0 + r.h * sc;
            for (int k = 0; k < 4; ++k) q.rgba[k] = uint8_t(std::clamp(ammoBackItem->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
            if (stockLow) q.rgba[0] = uint8_t(0.89f * 255.0f), q.rgba[1] = uint8_t(0.18f * 255.0f), q.rgba[2] = uint8_t(0.01f * 255.0f);
            q.rgba[3] = uint8_t(std::clamp(ammoAlpha, 0.0f, 1.0f) * 255.0f);
            q.texture = materialTexture(ctx, ammoBackItem->background);
            out.push_back(q);
        }
        if (ammoTextItem) {
            const auto& r = ammoTextItem->rect;
            const float ts = ammoTextItem->textScale;
            const float fs = ts * float(h) / 480.0f; // font choice as for the cursor hint (same item defaults)
            if (const assets::Font* f = font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
                const float gs = ts * 48.0f / float(f->pixelHeight) * sc;
                uint8_t col[4];
                for (int k = 0; k < 4; ++k) col[k] = uint8_t(std::clamp(ammoTextItem->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
                auto fmt = [](const char* pat, int v) { char b[16]; std::snprintf(b, sizeof b, pat, std::min(v, 999)); return std::string(b); };
                auto width = [&](const std::string& t) {
                    float tw = 0;
                    for (unsigned char ch : t)
                        if (const auto* g = f->find(ch)) tw += float(g->dx) * gs;
                    return tw;
                };
                const float x0 = rightEdge + r.x * sc, y0 = bottomEdge + r.y * sc, w0 = r.w * sc;
                const std::string clip = fmt("%2i", hwClip), stock = fmt("%3i", dispStock);
                const int st = ammoTextItem->textStyle;
                // Colours (0x4a7930): alpha = the fade; the clip keeps the item colour, "|" and the stock turn red when the
                // stock is low; a low clip is overdrawn in red with a sawtooth alpha (800 ms, 1 -> 0, restarting),
                // limited by the fade alpha (0x4a7aab..0x4a7b09, state 0xf79690).
                col[3] = uint8_t(std::clamp(ammoAlpha, 0.0f, 1.0f) * 255.0f);
                uint8_t col2[4] = {col[0], col[1], col[2], col[3]};
                if (stockLow) col2[0] = uint8_t(0.89f * 255.0f), col2[1] = uint8_t(0.18f * 255.0f), col2[2] = uint8_t(0.01f * 255.0f);
                if (clipOnly) {
                    // Clip invalid, stock valid (0x4a7d28): the stock text alone, centred in the rect, colour as above.
                    hudText(ctx, out, stock, x0 + (w0 - width(stock)) * 0.5f, y0, gs, *f, col2, 0.0f, 1.0f, st);
                } else {
                    hudText(ctx, out, clip, x0, y0, gs, *f, col, 0.0f, 1.0f, st);
                    if (clipLow) {
                        const int64_t now = cgNowMs(ctx);
                        if (hudFade.flashStart > now || hudFade.flashStart + 800 < now) hudFade.flashStart = now;
                        const float saw = float(hudFade.flashStart - now + 800) * 0.00125f;
                        const uint8_t flash[4] = {uint8_t(0.89f * 255.0f), uint8_t(0.18f * 255.0f), uint8_t(0.01f * 255.0f),
                                                  uint8_t(std::clamp(std::min(saw, ammoAlpha), 0.0f, 1.0f) * 255.0f)};
                        hudText(ctx, out, clip, x0, y0, gs, *f, flash, 0.0f, 1.0f, st);
                    }
                    hudText(ctx, out, "|", x0 + (w0 - width("|")) * 0.5f - 5.0f * sc, y0, gs, *f, col2, 0.0f, 1.0f, st);
                    hudText(ctx, out, stock, x0 + w0, y0, gs, *f, col2, 1.0f, 1.0f, st);
                }
            }
        }
    }
    // Weapon name (ownerdraw 81, 0x4a7da0): not in a vehicle (pm_flags 0x20000); same fade as the firemode icon (hud_fade_ammodisplay,
    // 1800 ms from the weapon change time 0xf796e4, 0x4a7600). Text = localized displayName (client weapon info +0xb4), plus
    // " / " + localized modeName (+0xb8, def +0x70) when the weapon has a modeName ("%s / %s" 0x57fb54, else "%s" 0x56ca4c).
    // Drawn at x = rect.x + rect.w - textWidth - 28 (0x592084), y = rect.y, item colour with the fade alpha, item text style,
    // font by the HUD rule.
    if (weapNameItem && hwEquipped && !inVeh) {
        const float a = hudFadeAlpha(ctx, hf, hudFade.weaponChange, ammoFadeSec, 1800);
        const float ts = weapNameItem->textScale, fs = ts * float(h) / 480.0f;
        if (a > 0.0f)
            if (const assets::Font* f = font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
                auto name = [&](const std::string& k) { const std::string* t = loc.find(k); return t ? *t : k; };
                std::string text = name(hwField("displayName"));
                const std::string mode = hwField("modeName");
                if (!mode.empty()) text += " / " + name(mode);
                const float gs = ts * 48.0f / float(f->pixelHeight) * sc;
                float tw = 0;
                for (unsigned char ch : text)
                    if (const auto* g = f->find(ch)) tw += float(g->dx) * gs;
                const auto& r = weapNameItem->rect;
                uint8_t col[4];
                for (int k = 0; k < 4; ++k) col[k] = uint8_t(std::clamp(weapNameItem->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
                col[3] = uint8_t(std::clamp(a, 0.0f, 1.0f) * 255.0f);
                hudText(ctx, out, text, float(w) + (r.x + r.w - 28.0f) * sc - tw, float(h) + r.y * sc, gs, *f, col, 0.0f, 1.0f, weapNameItem->textStyle);
            }
    }
    // Offhand items (menu "offhandinfo"; ownerdraws 100 / 101 icon, 102 / 103 ammo, 104 / 105 name for class 1 frag / 2 smoke,
    // 0x4b84f0 / 0x4b8850 / 0x4b8990): hidden in a vehicle (pm_flags 0x20000 without 0x80000), until the offhand touch
    // (0xf79a48) and when the player owns no weapon of the class; alpha = hud_fade_offhand (3 s, 0x10438cc). Icon = hudIcon of the
    // first owned weapon of the class with rounds (0x4dc6d0), item colour. Ammo = "%i" of the rounds of the class' weapons
    // (0x4b8690), red (0.89 0.18 0.01) at 0, else the item colour. Name = localized WEAPON_FRAGGRENADE / WEAPON_SMOKEGRENADE (table
    // 0x5a4d58). TODO(spec): [helpers not read] the [0xf708ec] < 4 test, 0x4dc740 (class owned without rounds is assumed), 0x4b8490, flash helper 0x4b8620.
    if (world && world->player() && !(world->playerPmFlags() & 0x20000 && !(world->playerPmFlags() & 0x80000))) {
        const float oa = hudFadeAlpha(ctx, hf, hudFade.offhand, game::hudFadeDefaultSeconds(game::HudFadeDvar::Offhand, mpHud), 3000);
        if (oa > 0.0f)
            if (const ui::Menu* om = hudMenus.find("offhandinfo"))
                for (const auto& itp : om->items) {
                    const ui::Item& it = *itp;
                    if (it.ownerDraw < 100 || it.ownerDraw > 105) continue;
                    const int cls = (it.ownerDraw - 100) % 2 + 1, kind = (it.ownerDraw - 100) / 2; // 0 icon, 1 ammo, 2 name
                    const std::string clsName = cls == 1 ? "Frag Grenade" : "Smoke Grenade";
                    auto lower = [](std::string v) { for (char& ch : v) ch = char(std::tolower(static_cast<unsigned char>(ch))); return v; };
                    auto wf = [&](const std::string& n, const char* k) { const auto* d = world->weapon(n); return d && d->count(k) ? d->at(k) : std::string(); };
                    int rounds = 0;
                    bool owned = false;
                    auto& inv = world->inventory(*world->player());
                    for (const std::string& wn : inv.owned)
                        if (lower(wf(wn, "offhandclass")) == lower(clsName)) {
                            owned = true;
                            rounds += inv.clip[wf(wn, "clipname")] + inv.ammo[wf(wn, "ammoname")];
                        }
                    const std::string wep = world->playerOffhandFor(clsName);
                    if (wep.empty() && !owned) continue;
                    const auto& r = it.rect;
                    uint8_t col[4];
                    for (int k = 0; k < 4; ++k) col[k] = uint8_t(std::clamp(it.foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
                    col[3] = uint8_t(std::clamp(oa, 0.0f, 1.0f) * 255.0f);
                    if (kind == 0) {
                        if (wep.empty()) continue;
                        const std::string icon = wf(wep, "hudicon");
                        if (icon.empty()) continue;
                        Quad2D q{float(w) + (om->rect.x + r.x) * sc, float(h) + (om->rect.y + r.y) * sc, 0, 0};
                        q.x1 = q.x0 + r.w * sc;
                        q.y1 = q.y0 + r.h * sc;
                        std::memcpy(q.rgba, col, 4);
                        q.texture = materialTexture(ctx, icon);
                        out.push_back(q);
                        continue;
                    }
                    std::string text;
                    if (kind == 1) {
                        text = std::to_string(rounds);
                        if (rounds == 0) { col[0] = 227; col[1] = 46; col[2] = 3; }
                    } else {
                        const std::string key = cls == 1 ? "WEAPON_FRAGGRENADE" : "WEAPON_SMOKEGRENADE";
                        const std::string* t = loc.find(key);
                        text = t ? *t : key;
                    }
                    const float ts = it.textScale, fs = ts * float(h) / 480.0f;
                    if (const assets::Font* f = font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
                        const float gs = ts * 48.0f / float(f->pixelHeight) * sc;
                        hudText(ctx, out, text, float(w) + (om->rect.x + r.x) * sc, float(h) + (om->rect.y + r.y) * sc, gs, *f, col, 0.0f, 1.0f, it.textStyle);
                    }
                }
    }
    // Firemode icon (ownerdraw 83, 0x4a8040): not in a vehicle; alpha = fade over a fixed 1800 ms (0x708) from the weapon
    // change time (0xf796e4); the material is the weapon's modeIcon (client weapon info +0x140; only weapons with a non-empty
    // modeIcon key draw one), item colour, rect from the item (RIGHT / BOTTOM aligned like the other weaponinfo items).
    if (fireModeItem && hwEquipped && !inVeh) {
        const std::string icon = hwDef ? hwField("modeIcon") : pweapon.field("modeIcon");
        const float a = hudFadeAlpha(ctx, hf, hudFade.weaponChange, ammoFadeSec, 1800);
        if (!icon.empty() && a > 0.0f) {
            const auto& r = fireModeItem->rect;
            Quad2D q{float(w) + r.x * sc, float(h) + r.y * sc, 0, 0};
            q.x1 = q.x0 + r.w * sc;
            q.y1 = q.y0 + r.h * sc;
            for (int k = 0; k < 4; ++k) q.rgba[k] = uint8_t(std::clamp(fireModeItem->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
            q.rgba[3] = uint8_t(std::clamp(a, 0.0f, 1.0f) * 255.0f);
            q.texture = materialTexture(ctx, icon);
            out.push_back(q);
        }
    }
}

} // namespace iw2view
