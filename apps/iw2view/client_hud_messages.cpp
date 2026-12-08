// iw2view client: HUD text: script elements, message windows, scoreboard, chat, objectives.
#include "client_hud.h"

namespace iw2view {

// HUD: script HUD elements (both layers; the killcam texts are among them).
void hudScriptElements(ClientState& ctx, HudFrame& hf) {
    auto& world = ctx.setup.world;
    auto& loc = ctx.items.loc;
    auto& menuEnv = ctx.console.menuEnv;
    auto& out = hf.out;
    auto& front = hf.front;
    auto& hudElemStart = hf.hudElemStart;
    const auto& sc = hf.sc;
    const auto& place = hf.place;
    auto field = [](const script::ObjectPtr& o, const char* k, float def) {
        const script::Value v = o->get(k);
        return v.isNumber() ? v.asFloat() : def;
    };
    auto lerpOver = [&](const script::ObjectPtr& o, const char* startKey, const char* timeKey) {
        const script::Value st = o->get(startKey), tm = o->get(timeKey);
        if (!st.isNumber() || !tm.isNumber() || tm.asFloat() <= 0) return 1.0f;
        float start = st.asFloat();
        // In the host's killcam a change of the followed client's archived element begun after the shown frame is over
        // (game::mpKillcamHudStart): its hit marker is not seen, as in the original.
        if (const int64_t kf = world ? world->mpHudElemKillcamFrameMs(o) : -1; kf >= 0)
            start = float(game::mpKillcamHudStart(int64_t(start), int64_t(tm.asFloat()), kf, cgNowMs(ctx)));
        return std::clamp((float(cgNowMs(ctx)) - start) / tm.asFloat(), 0.0f, 1.0f);
    };
    [[maybe_unused]] const auto& hitMode = hf.hitMode = game::hitMarkerMode(float(std::atof(menuEnv.getCvar("iw2_hitMarker").c_str())));
    if (world) {
        hudElemStart = out.size();
        std::vector<script::ObjectPtr> elems = world->hudElems();
        std::stable_sort(elems.begin(), elems.end(), [&](const auto& a, const auto& b) { return field(a, "sort", 0) < field(b, "sort", 0); });
        for (const auto& o : elems) {
            if (!world->mpHudElemVisible(o)) continue; // another client's element (newclienthudelem / newteamhudelem)
            if (o->get("$waypoint").truthy()) continue; // a world sprite (setWayPoint), drawn above
            // Elements with `foreground` set draw above the game's own HUD (crosshair, ammo); the intro
            // screen's black backdrop uses it (inferred; docs/spec/ui.md).
            std::vector<Quad2D>& dst = o->get("foreground").truthy() ? front : out;
            float alpha = field(o, "alpha", 1);
            script::Vec3 color = o->get("color").isVector() ? o->get("color").asVector() : script::Vec3{1, 1, 1};
            if (const float t = lerpOver(o, "$fadestart", "$fadetime"); t < 1) {
                alpha = field(o, "$fadealpha", alpha) + (alpha - field(o, "$fadealpha", alpha)) * t;
                if (o->get("$fadecolor").isVector())
                    for (int k = 0; k < 3; ++k) color[k] = o->get("$fadecolor").asVector()[k] + (color[k] - o->get("$fadecolor").asVector()[k]) * t;
            }
            game::hitMarkerHudTint(*o, hitMode, color); // the multiplayer hit marker: red on a kill only in "red on kill"
            if (alpha <= 0.001f) continue;
            float x = field(o, "x", 0), y = field(o, "y", 0);
            if (const float t = lerpOver(o, "$movestart", "$movetime"); t < 1) {
                x = field(o, "$movex", x) + (x - field(o, "$movex", x)) * t;
                y = field(o, "$movey", y) + (y - field(o, "$movey", y)) * t;
            }
            // The alignment names are the placement codes (docs/spec/screen-placement.md; the element draw 0x4dd8ed reads them from the element's
            // packed alignment word): "left" and "right" are the window edges, "subleft" the left edge of the 4:3 box, "center_safearea" the
            // window centre. A new element has subleft / subtop (0x525320).
            const int hCode = ui::horzAlignCode(o->get("horzalign").toString()), vCode = ui::vertAlignCode(o->get("vertalign").toString());
            const std::string ax = o->get("alignx").toString(), ay = o->get("aligny").toString();
            const float fx = ax == "center" ? 0.5f : ax == "right" ? 1.0f : 0.0f;
            const float fy = ay == "middle" ? 0.5f : ay == "bottom" ? 1.0f : 0.0f;
            const uint8_t rgba[4] = {uint8_t(std::clamp(color[0], 0.0f, 1.0f) * 255), uint8_t(std::clamp(color[1], 0.0f, 1.0f) * 255),
                                     uint8_t(std::clamp(color[2], 0.0f, 1.0f) * 255), uint8_t(std::clamp(alpha, 0.0f, 1.0f) * 255)};
            if (o->get("$shader").isString()) {
                float ww = field(o, "$width", 0), hh = field(o, "$height", 0);
                if (const float t = lerpOver(o, "$scalestart", "$scaletime"); t < 1) {
                    ww = field(o, "$scalew", ww) + (ww - field(o, "$scalew", ww)) * t;
                    hh = field(o, "$scaleh", hh) + (hh - field(o, "$scaleh", hh)) * t;
                }
                const std::string shader = o->get("$shader").asString();
                const ui::Placed pl = place.place(hCode, vCode, x, y, ww, hh);
                Quad2D q{pl.x - fx * pl.w, pl.y - fy * pl.h, 0, 0};
                q.x1 = q.x0 + pl.w;
                q.y1 = q.y0 + pl.h;
                std::memcpy(q.rgba, rgba, 4);
                q.texture = materialTexture(ctx, shader);
                if (shader == "black") q.rgba[0] = q.rgba[1] = q.rgba[2] = 0;
                dst.push_back(q);
                if (o->get("$clockdur").isNumber()) {
                    // Clock needle (cgame 0x4c2c30): material + "needle" over the same box, rotated by the angle of the
                    // remaining (or elapsed) time: R * 360 / duration (or one turn per minute without a duration), in 1/65536 turns.
                    const float endMs = o->get("$timerend").asFloat();
                    float r = o->get("$clockup").asInt() ? float(cgNowMs(ctx)) - endMs : endMs - float(cgNowMs(ctx));
                    r = std::max(0.0f, r);
                    const float dur = o->get("$clockdur").asFloat();
                    const int a16 = (dur != 0.0f ? int(r * 360.0f / dur * 182.04444885f) : int(r * 1.0922666f)) & 0xffff;
                    Quad2D n = q;
                    n.texture = materialTexture(ctx, shader + "needle");
                    n.rotDeg = float(a16) * 0.0054931640625f; // 0x4c2c30 -> 0x4b0310(x, y, w, h, degrees, colour, material)
                    // 0x4b0310 pivots on the rect centre and turns clockwise on screen (y down) by +degrees, as the
                    // overlay's rotDeg does. Its corner offsets use half the width for the sine term along x and half the
                    // height for the sine term along y (a true rotation swaps them), which equals a rigid rotation only for a
                    // square rect (a non-square clock is drawn as a true rotation here).
                    dst.push_back(n);
                }
                continue;
            }
            // Text: label, set text, value or timer.
            auto str = [&](const script::Value& v) -> std::string {
                if (std::holds_alternative<script::LocalizedString>(v.v)) {
                    const auto& key = std::get<script::LocalizedString>(v.v).key;
                    const std::string* t = loc.find(key);
                    return t ? *t : key;
                }
                return v.isDefined() ? v.toString() : std::string();
            };
            std::string text = str(o->get("$text"));
            if (o->get("$timerend").isNumber()) {
                const bool up = o->get("$timerup").isNumber(); // 0x4c1f6a: now - start
                const int secs = std::max(0, up ? int((float(cgNowMs(ctx)) - o->get("$timerend").asFloat()) / 1000.0f)
                                                : int(std::ceil((o->get("$timerend").asFloat() - float(cgNowMs(ctx))) / 1000.0f)));
                text = std::to_string(secs / 60) + ":" + (secs % 60 < 10 ? "0" : "") + std::to_string(secs % 60);
            } else if (o->get("$value").isDefined()) {
                const script::Value v = o->get("$value");
                text = v.isNumber() && v.asFloat() == float(int(v.asFloat())) ? std::to_string(int(v.asFloat())) : v.toString();
            }
            text = game::hudElemText(str(o->get("label")), text); // 0x4dd330 (MP), src/game/textmessage.h
            // Key-name placeholders "[{command}]" (0x4a36b0, found by "[{" / "}]"): replaced by the key(s) bound
            // to the command (0x4cdb30: up to two, joined by " <KEY_OR> "), shown by their key.str name (0x498a20);
            // an unbound command shows KEY_UNBOUND. The surrounding "[" "]" of "[[{+x}]]" stay.
            // 0x4c6a20 is the generic string translator (a leading 0x15 byte marks a literal; otherwise 0x498a20 does an exact
            // map find; a miss gives "^1UNLOCALIZED(^7" s "^1)^7"); it has no KEY_ special case. The "KEY_" in the refs comes from
            // the string file name (key.str -> KEY_<REFERENCE>), as with loc.find("KEY_USE").
            for (size_t b; (b = text.find("[{")) != std::string::npos;) {
                const size_t e = text.find("}]", b);
                if (e == std::string::npos) break;
                const auto it = world->keyBindings.find(text.substr(b + 2, e - b - 2));
                const std::vector<std::string> bound = it != world->keyBindings.end() ? it->second : std::vector<std::string>();
                const std::string keys = ui::keyBindingLabel(bound, [&](const std::string& k) { return loc.find(k); });
                text = text.substr(0, b) + keys + text.substr(e + 2);
            }
            if (text.empty()) continue;
            // Font and size (cgame 0x4c27b8, hudelem font +0x14): 0 "default": textScale = fontScale * 0.25 (0x591fe0),
            // s = textScale * h / 480 (0x793944); s <= ui_smallFont $smallfont, >= ui_extraBigFont $extrabigfont,
            // < ui_bigFont $font, else $bigfont. 1 "bigfixed": textScale = fontScale * 0.5 (0x591e10); s <= ui_smallFont
            // $smallfont, < ui_bigFont $font, else $boldfont. 2 "smallfixed": $consolefont, textScale = fontScale / 3
            // (0x592250). Handles: 0x1107448 $bigfont, 0x110744c $smallfont, 0x1107450 $consolefont, 0x1107454 $boldfont,
            // 0x1107458 $font, 0x110745c $extrabigfont (0x4c3493..0x4c34fe). Glyphs: textScale * 48 / font height virtual
            // units per font pixel, as menu text. Before, every hudelem used $font stretched (blurry intro text).
            const std::string fontName = o->get("font").toString();
            const int fontType = fontName == "bigfixed" ? 1 : fontName == "smallfixed" ? 2 : 0;
            auto uiF = [&](const char* k, float def) {
                auto it = world->cvars.find(k);
                return it == world->cvars.end() ? def : float(std::atof(it->second.c_str()));
            };
            const float fsc = field(o, "fontscale", 1);
            const float textScale = fsc * (fontType == 0 ? 0.25f : fontType == 1 ? 0.5f : 1.0f / 3.0f);
            const float s = textScale * sc;
            const char* hudFont = "consoleFont";
            if (fontType == 0)
                hudFont = s <= uiF("ui_smallFont", 0.25f) ? "smallFont" : s >= uiF("ui_extraBigFont", 0.55f) ? "extraBigFont"
                        : s < uiF("ui_bigFont", 0.4f) ? "normalFont" : "bigFont";
            else if (fontType == 1)
                hudFont = s <= uiF("ui_smallFont", 0.25f) ? "smallFont" : s < uiF("ui_bigFont", 0.4f) ? "normalFont" : "boldFont";
            const assets::Font* f = font(ctx, hudFont);
            if (f) {
                const ui::Placed pl = place.place(hCode, vCode, x, y, 0.0f, 0.0f);
                hudText(ctx, dst, text, pl.x, pl.y, textScale * 48.0f / float(f->pixelHeight) * sc, *f, rgba, fx, fy);
            }
        }
    }
}

// HUD: MP head icons and waypoint sprites.
void hudWorldSprites(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    const Camera& c = hf.c;
    auto& world = ctx.setup.world;
    auto& menuEnv = ctx.console.menuEnv;
    auto& out = hf.out;
    // MP world sprites (docs/spec/mp-hud.md): script head icons (0x4dbcc0 -> 0x4dbba0) and waypoint HUD elements (type 13,
    // 0x4ddd30 -> 0x4ddcb0) are sprites at a world point, radius in world units. Here they are projected and drawn over
    // the scene. Head icons whose material tests the depth are hidden by the map (mpHeadIconSeen, decided on the point; the
    // waypoint sprites are drawn as before). TODO(spec): the screen unit of the constant size (× 0.0043) and of the head
    // icon minimum screen radius (taken as fractions of the screen height).
    if (world && world->multiplayer()) {
        const Vec3 f = c.forward(), r = c.right(), u = cross(r, f);
        const float t = 1.0f / std::tan(std::atan(std::tan(c.fovX43 * float(M_PI) / 360.0f) * 0.75f));
        auto sprite = [&](const script::Vec3& p, float radius, bool constant, float minScreen, const std::string& mat, float alpha, bool standing = false) {
            const Vec3 d{p[0] - c.pos.x, p[1] - c.pos.y, p[2] - c.pos.z};
            const float z = dot(d, f);
            if (z < 1.0f) return;
            const float k = t * float(h) * 0.5f / z;
            const float sx = float(w) * 0.5f + dot(d, r) * k, sy = float(h) * 0.5f - dot(d, u) * k;
            float rp = constant ? radius * 0.0043f * float(h) : radius * k;
            rp = std::max(rp, minScreen * float(h));
            const float lift = standing ? rp : 0.0f; // the constant-size sprite stands on its point (renderer flag 0x1000)
            Quad2D q{sx - rp, sy - rp - lift, sx + rp, sy + rp - lift};
            q.rgba[3] = uint8_t(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
            q.texture = materialTexture(ctx, mat);
            out.push_back(q);
        };
        const std::string mr = menuEnv.getCvar("cg_headIconMinScreenRadius");
        const float minR = mr.empty() ? 0.02f : float(std::atof(mr.c_str()));
        const bool constHead = menuEnv.getCvar("cg_constantSizeHeadIcons") == "1";
        for (const auto& hi : world->mpHeadIcons())
            if (world->mpHeadIconSeen({c.pos.x, c.pos.y, c.pos.z}, hi)) sprite(hi.pos, hi.size, constHead, minR, hi.material, 1.0f, constHead);
        for (const auto& o : world->hudElems()) {
            if (!o->get("$waypoint").truthy() || !world->mpHudElemVisible(o) || !o->get("$shader").isString()) continue;
            const script::Value z = o->get("z");
            const script::Vec3 p{o->get("x").isNumber() ? o->get("x").asFloat() : 0.0f, o->get("y").isNumber() ? o->get("y").asFloat() : 0.0f,
                                 z.isNumber() ? z.asFloat() : 0.0f};
            const float wd = o->get("$width").isNumber() ? o->get("$width").asFloat() : 0.0f;
            const float al = o->get("alpha").isNumber() ? o->get("alpha").asFloat() : 1.0f;
            if (wd != 0.0f && al > 0.0f) sprite(p, wd, o->get("$waypointconst").asInt() != 0, 0.0f, o->get("$shader").asString(), al);
        }
    }
}

// Window row drawing (0x4065e0): each row has a start and an end time (row fields [8] and [4]). Fade: alpha ×
// age / fadeIn while age < window +0x1c (250 ms), else × remaining / fadeOut while remaining < +0x20 (500 ms)
// (0x406758 / 0x40677b); no row is drawn before its start or after its end. Scroll (first loop 0x406628): every
// row younger than +0x18 (250 ms) moves the whole window down by (1 − age / 250) × the row pitch, so the
// rows slide up when a new row is added.
void hudDrawWindow(ClientState& ctx, HudFrame& hf, const std::vector<HudWindowRow>& rows, float x, float yBottom, float pitch, const assets::Font& f,
                              const uint8_t base[4], float alignX, float charH, float glyphScale) {
    auto& out = hf.out;
    const auto& sc = hf.sc;
    const auto& now = hf.now;
    auto ms = [&](uint64_t a, uint64_t b) { return a >= b ? 0.0f : float(b - a) / 1.0e6f; };
    float shift = 0;
    for (const auto& r : rows) {
        const float age = r.startNs ? ms(r.startNs, now) : 1e9f;
        if (age < 250.0f) shift += (1.0f - age / 250.0f) * pitch;
    }
    float ry = yBottom - pitch + std::floor(shift + 0.5f);
    for (auto it = rows.rbegin(); it != rows.rend(); ++it, ry -= pitch) {
        float a = 1.0f;
        if (it->startNs) {
            if (it->startNs > now || it->endNs <= now) continue;
            const float age = ms(it->startNs, now), left = ms(now, it->endNs);
            if (age < 250.0f) a = age / 250.0f;
            else if (left < 500.0f) a = left / 500.0f;
        }
        const uint8_t col[4] = {base[0], base[1], base[2], uint8_t(base[3] * a)};
        if (const ScreenMessage::Obit* ob = it->obit) {
            // Obituary row: the attacker name and the victim name in their team colours with the kill icon between
            // them, iconH x iconW line heights, mirrored with flipKillIcon. The gaps are one space glyph on each side
            // of the icon, in the default colour (0x405530, docs/spec/screen-placement.md).
            const float gs = charH * glyphScale / float(f.pixelHeight) * sc;
            auto textW = [&](const std::string& t) {
                float wsum = 0;
                for (size_t k = 0; k < t.size(); ++k) {
                    if (t[k] == '^' && k + 1 < t.size() && t[k + 1] >= '0' && t[k + 1] <= '9') { ++k; continue; }
                    if (const auto* g = f.find((unsigned char)t[k])) wsum += float(g->dx) * gs;
                }
                return wsum;
            };
            auto rgb = [&](const float c3[3], uint8_t o[4]) {
                for (int k = 0; k < 3; ++k) o[k] = uint8_t(std::clamp(c3[k], 0.0f, 1.0f) * float(base[k]));
                o[3] = col[3];
            };
            const float space = textW(" ");
            float px = x;
            if (!ob->attacker.empty()) {
                uint8_t ac[4];
                rgb(ob->attackerRgb, ac);
                hudText(ctx, out, ob->attacker, px, ry * sc, gs, f, ac, 0, 0, 3);
                px += textW(ob->attacker) + space;
            }
            const float ih = ob->iconH * charH * sc, iw = ob->iconW * charH * sc;
            const float iy = ry * sc + (charH * sc - ih) * 0.5f;
            Quad2D q{px, iy, px + iw, iy + ih};
            if (ob->flip) q.s0 = 1, q.s1 = 0;
            q.rgba[0] = q.rgba[1] = q.rgba[2] = 255;
            q.rgba[3] = col[3];
            q.texture = materialTexture(ctx, ob->icon);
            out.push_back(q);
            px += iw + space;
            uint8_t vc[4];
            rgb(ob->victimRgb, vc);
            hudText(ctx, out, ob->victim, px, ry * sc, gs, f, vc, 0, 0, 3);
            continue;
        }
        hudText(ctx, out, it->text, x, ry * sc, charH * glyphScale / float(f.pixelHeight) * sc, f, col, alignX, 0, 3);
    }
}

// HUD: the game and bold message windows.
void hudMessageWindows(ClientState& ctx, HudFrame& hf) {
    const uint32_t h = hf.h;
    auto& hudFade = ctx.setup.hudFade;
    auto& world = ctx.setup.world;
    auto& screenMessages = ctx.setup.screenMessages;
    auto& loc = ctx.items.loc;
    auto& menuEnv = ctx.console.menuEnv;
    auto& compassMenu = ctx.hud.compassMenu;
    const auto& place = hf.place;
    [[maybe_unused]] const auto& now = hf.now = SDL_GetTicksNS();
    game::expireScreenMessages(screenMessages, now);
    // Game messages (client commands obj_update / obj_complete, 0x4a6c7f): the string "^2%s" (0x57f6a0, ^2 = green
    // (0,1,0,1) in the colour table at 0x56cd98) goes to the game-message window (type 1; 0x404830 → 0x403aa0
    // → window base of 0x5cc2b0), shown for con_gamemessagetime 5 s (0x571118; 0x403890 case 1), wrapped at
    // cg_gameMessageWidth 70 characters (0x4a2026). Drawn each frame by 0x4bf1c0 → 0x406b60 → 0x4068e0 → 0x4065e0
    // with x 6, y 100, character height 12, horizontal code 1 (LEFT edge of the window, 0x440ff4[1]) and vertical
    // code 1 (TOP of the window, 0x441014[1]), style 3: the rows of the window go bottom-up, the newest row's top
    // at y − 12 and each older row 12 higher (0x4066e3 loop). Same font rule as subtitles (0x4062d0, flag 0).
    // TODO(spec): [arguments of 0x404830 not read] the exact message text for
    // obj_update when the objective has no string, the flag (4th) argument of 0x404830.
    // Rows (oldest first) of the window of one message type; "\x1f" separates the "&&N" arguments of iprintln.
    auto windowRows = [&](bool bold, size_t width, size_t lines) {
        std::vector<HudWindowRow> rows;
        for (const auto& m : screenMessages) {
            if (m.bold != bold) continue;
            if (m.obit) { // one row: attacker, icon, victim (0x405530)
                rows.push_back({"", m.startNs, m.endNs, m.obit.get()});
                continue;
            }
            // SEH_LocalizeTextMessage (0x496e80): 0x14 / 0x15 segments, localized references substituted into &&N.
            const std::string text = game::localizeTextMessage(m.text, [&](const std::string& k) { return loc.find(k); });
            std::string cur, code; // the last ^N colour code carries over to the next row (rows keep per-character colours)
            std::istringstream words(text);
            for (std::string wd; words >> wd;) {
                if (!cur.empty() && cur.size() + 1 + wd.size() > width) { rows.push_back({cur, m.startNs, m.endNs}); cur = code; }
                cur += (cur.empty() || cur == code ? "" : " ") + wd;
                for (size_t k = 0; k + 1 < wd.size(); ++k)
                    if (wd[k] == '^' && wd[k + 1] >= '0' && wd[k + 1] <= '9') code = wd.substr(k, 2);
            }
            if (!cur.empty()) rows.push_back({cur, m.startNs, m.endNs});
        }
        if (rows.size() > lines) rows.erase(rows.begin(), rows.end() - std::ptrdiff_t(lines));
        return rows;
    };
    // The rows keep per-character colours from the ^ codes; plain text is white (only obj_update / obj_complete are
    // formatted "^2%s" by the client handler, 0x57f6a0), so pickup and iprintln messages are white.
    // The game-message and bold-message windows (0x4bf1c0 / 0x4bf210) draw only with cl_paused == 0 and with alpha
    // 1 - f, f = 0x4bfd00: 1 while the objectives screen is held (0xf791fc), else the 300 ms release fade of touch 5
    // (0xf79200, 0x4b0900), 0 without a touch; they are skipped when 1 - f == 0. The subtitles (0x4bf2e0) ignore f.
    // 0x1040c4c is the bool dvar cg_drawpaused (name 0x57103c, default 1, flags 0x1000): when it is 0, f = 0.
    float objFade = 0.0f;
    if (menuEnv.getCvar("cg_drawpaused") == "0") objFade = 0.0f;
    else if (hudFade.objectivesHeld) objFade = 1.0f;
    else if (world && hudFade.objectives != 0) {
        const int64_t el = cgNowMs(ctx) - hudFade.objectives;
        if (el < 300) objFade = el <= 0 ? 1.0f : float(300 - el) / 300.0f;
    }
    const float msgAlpha = menuEnv.getCvar("cl_paused") == "1" ? 0.0f : 1.0f - objFade;
    const uint8_t whiteMsg[4] = {255, 255, 255, uint8_t(std::clamp(msgAlpha, 0.0f, 1.0f) * 255.0f)};
    const float msgScale = 12.0f / 48.0f * float(h) / 480.0f;
    if (const assets::Font* f = font(ctx, msgScale <= 0.25f ? "smallFont" : msgScale >= 0.55f ? "extraBigFont" : msgScale < 0.4f ? "normalFont" : "bigFont")) {
        // MP: anchored above the compass (game::mpGameMessageWindowY), bottom-relative; SP: y 100.
        float msgY = 100.0f;
        if (world && world->multiplayer()) {
            const ui::Rect cr = compassMenu ? compassMenu->rect : ui::Rect{-20, -140, 160, 160};
            const auto cv = world->cvars.find("cg_hudCompassSize");
            const float csz = cv == world->cvars.end() || cv->second.empty() ? 1.0f : float(std::atof(cv->second.c_str()));
            msgY = 480.0f + game::mpGameMessageWindowY(cr.y, cr.h, csz);
        }
        if (msgAlpha > 0) hudDrawWindow(ctx, hf, windowRows(false, 70, 9), place.placeX(ui::kHLeft, 6.0f), msgY, 12.0f, *f, whiteMsg, 0);
    }
    // Bold messages (client command gmb = iprintlnbold, 0x4a6c3f → 0x4a2750 → window type 2 at 0x5cc2b0+0x6a0,
    // 9 lines (struct 0x5cc954, +0x10 = 0x5cc964; corrected: 0x5ccff4 is the subtitle window), cg_gameBoldMessageWidth 60, con_boldgamemessagetime 8 s): drawn by 0x4bf210 →
    // 0x4068e0 mode 3 at x 0, y 180, character height 12, horizontal code 7 (the centre of the window box),
    // vertical code 1, white; the bold flag adds 4 to the row pitch (0x4065e0) and selects the flag path of
    // the font choice (0x4062d0: scale <= 0.25 small, < ui_bigFont 0.4 normal, else bold font).
    // Re-checked: 0x4bf210 passes only the horizontal code 7 and x 0; 0x440e60 code 7 gives (0x79397c + 0x793974) / 2
    // + x·scale and 0x4062d0 draws the text from that point (0x617bf0), so each row STARTS at the centre of the box
    // (no centring in 0x4062d0 / 0x4065e0 / 0x403b90).
    {
        const float scale = 12.0f / 48.0f * float(h) / 480.0f;
        if (const assets::Font* f = font(ctx, scale <= 0.25f ? "smallFont" : scale < 0.4f ? "normalFont" : "boldFont")) {
            if (msgAlpha > 0) hudDrawWindow(ctx, hf, windowRows(true, 60, 9), place.placeX(ui::kHCenterSafe, 0.0f), 180.0f, 16.0f, *f, whiteMsg, 0);
        }
    }
}

// HUD: the MP centre print.
void hudCenterPrint(ClientState& ctx, HudFrame& hf) {
    auto& world = ctx.setup.world;
    auto& mpCenterText = ctx.setup.mpCenterText;
    auto& mpCenterStartMs = ctx.setup.mpCenterStartMs;
    auto& loc = ctx.items.loc;
    auto& menuEnv = ctx.console.menuEnv;
    auto& out = hf.out;
    const auto& place = hf.place;
    // MP centre print (0x4c8360; docs/spec/screen-placement.md "HUD text calls"): the text localized, rows of at most 75
    // characters (a row ends at a line feed), scale ftol(9.6) / 32, shadowed, white with the alpha of 0x4c2860 (100 ms
    // fade at the end of its 2000 ms). Each row is placed with horizontal code 7 (the centre of the window) and vertical code
    // 3 (BOTTOM): x = -0.5 * the row's width (the width in font pixels times the normalised scale, truncated), baseline y =
    // cg_centerPrintY (default -60) - rows * row height + row * row height, row height 1.2 * the text height (0x57f114
    // truncation of the font height times the scale). So the text sits near the bottom of the window. The time it is
    // shown: 0x4c8020 stores cg.time + 2000 and 0x4c8360 hands that and ftol(cg_centertime * 1000) (default 5 s) to
    // 0x4c2860 (game::mpCenterPrintAlpha, docs/spec/mp-hud.md); the print is dropped when it returns a negative alpha.
    if (world && world->multiplayer() && mpCenterStartMs >= 0) {
        const std::string ct = menuEnv.getCvar("cg_centertime");
        const int ctMs = int((ct.empty() ? 5.0f : float(std::atof(ct.c_str()))) * 1000.0f);
        const float a = game::mpCenterPrintAlpha(mpCenterStartMs, cgNowMs(ctx), ctMs);
        if (a < 0.0f) mpCenterStartMs = -1;
        else {
            const std::string text = game::localizeTextMessage(mpCenterText, [&](const std::string& k) { return loc.find(k); });
            const float scale = 9.0f / 32.0f;
            const float vscale = scale * place.sy;
            if (const assets::Font* f = font(ctx, vscale <= 0.25f ? "smallFont" : vscale < 0.4f ? "normalFont" : "bigFont")) {
                const float ns = ui::normalizedTextScale(scale, f->pixelHeight);
                const float rowH = float(ui::textHeightPx(f->pixelHeight, scale)) * 1.2f;
                std::vector<std::string> rows(1);
                for (char ch : text) {
                    if (ch == '\n') rows.emplace_back();
                    else if (rows.back().size() < 75) rows.back() += ch;
                }
                const std::string cy = menuEnv.getCvar("cg_centerPrintY");
                float y = (cy.empty() ? -60.0f : float(std::atof(cy.c_str()))) - float(rows.size()) * rowH;
                const uint8_t col[4] = {255, 255, 255, uint8_t(std::clamp(a, 0.0f, 1.0f) * 255.0f)};
                for (const std::string& row : rows) {
                    float adv = 0;
                    for (size_t i = 0; i < row.size(); ++i) {
                        if (row[i] == '^' && i + 1 < row.size() && row[i + 1] >= '0' && row[i + 1] <= '9') { ++i; continue; }
                        if (const auto* g = f->find((unsigned char)row[i])) adv += float(g->dx);
                    }
                    const float x = -0.5f * float(int(adv * ns));
                    const ui::Placed pl = place.place(ui::kHCenterSafe, ui::kVBottom, x, y, ns, ns);
                    hudText(ctx, out, row, ui::roundTextOrigin(pl.x), ui::roundTextOrigin(pl.y), pl.w, *f, col, 0.0f, 1.0f, 3);
                    y += rowH;
                }
            }
        }
    }
}

// HUD: the MP crosshair names.
void hudCrosshairNames(ClientState& ctx, HudFrame& hf) {
    const Camera& c = hf.c;
    auto& world = ctx.setup.world;
    auto& mpCrossClient = ctx.setup.mpCrossClient;
    auto& mpCrossMs = ctx.setup.mpCrossMs;
    auto& menuEnv = ctx.console.menuEnv;
    auto& out = hf.out;
    const auto& place = hf.place;
    // MP crosshair names (0x4c97c0 / 0x4c9700): the trace each frame, the teammate's name 150 ms after the last hit
    // with a 100 ms fade, at (cg_drawCrosshairNamesPosX 300, cg_drawCrosshairNamesPosY 180 + 16), scale 1/3,
    // shadowed, white. The text call passes horizontal code 0 and vertical code 0 (SUBLEFT / SUBTOP: the left of the 4:3 box,
    // the top), so the position is the baseline's.
    if (world && world->multiplayer() && menuEnv.getCvar("cg_drawCrosshairNames") != "0") {
        const Vec3 fw = c.forward();
        const int hit = world->mpCrosshairClient({c.pos.x, c.pos.y, c.pos.z}, {fw.x, fw.y, fw.z});
        if (hit >= 0 && hit != world->mpFollowing(world->mpLocalClient())) mpCrossClient = hit, mpCrossMs = cgNowMs(ctx);
        const float a = mpCrossMs >= 0 ? game::mpCrosshairNameAlpha(cgNowMs(ctx) - mpCrossMs) : -1.0f;
        game::Entity* te = a > 0 ? world->mpClientEntity(mpCrossClient) : nullptr;
        if (te && game::mpCrosshairNameVisible(world->mpLocalTeam(), world->mpTeamOf(te))) {
            const std::string nm = world->mpState().clients[size_t(mpCrossClient)].name;
            auto num = [&](const char* n, float def) { const std::string v = menuEnv.getCvar(n); return v.empty() ? def : float(std::atof(v.c_str())); };
            const float scale = 1.0f / 3.0f, vscale = scale * place.sy;
            if (const assets::Font* f = font(ctx, vscale <= 0.25f ? "smallFont" : vscale < 0.4f ? "normalFont" : "bigFont")) {
                const uint8_t col[4] = {255, 255, 255, uint8_t(std::clamp(a, 0.0f, 1.0f) * 255.0f)};
                const float ns = ui::normalizedTextScale(scale, f->pixelHeight);
                const ui::Placed pl = place.place(ui::kHSubLeft, ui::kVSubTop, num("cg_drawCrosshairNamesPosX", 300.0f),
                                                  num("cg_drawCrosshairNamesPosY", 180.0f) + 16.0f, ns, ns);
                hudText(ctx, out, nm, ui::roundTextOrigin(pl.x), ui::roundTextOrigin(pl.y), pl.w, *f, col, 0, 1.0f, 3);
            }
        }
    }
}

// HUD: the vote rows.
void hudVote(ClientState& ctx, HudFrame& hf) {
    auto& netClient = ctx.opt.netClient;
    auto& vfs = ctx.session.vfs;
    auto& input = ctx.setup.input;
    auto& world = ctx.setup.world;
    auto& loc = ctx.items.loc;
    auto& mpSetup = ctx.console.mpSetup;
    auto& out = hf.out;
    const auto& place = hf.place;
    // The vote HUD (MP 0x4cb5b0, docs/spec/mp-vote.md "Client"): two rows while configstring 15 names a vote time, at x 8 with
    // the baselines 200 and 210 in the 4:3 box (horizontal and vertical code 0), scale 10 / 48, shadowed, yellow.
    if (world && world->multiplayer()) {
        std::string vcs[4];
        bool voted = false;
        int clientTime = int(cgNowMs(ctx)); // the client time (cg.time), on the level clock of a server in this process
        if (netClient) {
            for (int i = 0; i < 4; ++i)
                if (const auto it = netClient->configstrings.find(netgame::kVoteConfigstrings + i); it != netClient->configstrings.end()) vcs[i] = it->second;
            if (const net::ClientSnapshot* vs = netClient->latest(); vs && vs->ps.size() >= 164) {
                int32_t ef = 0;
                std::memcpy(&ef, vs->ps.data() + 160, 4); // the player state's eFlags: bit 0x100000 = has voted
                voted = (ef & game::kVotedFlag) != 0;
                clientTime = vs->serverTime;
            }
        } else {
            for (int i = 0; i < 4; ++i) vcs[i] = world->mpVoteConfig(i);
            voted = world->mpVoted(world->mpLocalClient());
        }
        if (const int voteTime = std::atoi(vcs[0].c_str()); voteTime != 0) {
            // The display text: map file names become the arenas' long names (MP 0x4d0b70), then keys and literals are
            // put together (0x14 / 0x15); the text starts as a key unless it starts with a marker.
            static std::string voteRaw, voteShown;
            if (vcs[1] != voteRaw || voteShown.empty()) {
                voteRaw = vcs[1];
                mpSetup.ensureLists(vfs);
                const std::string t = ui::voteDisplayMapNames(voteRaw, mpSetup.mapLongNames());
                voteShown = game::localizeTextMessage(!t.empty() && (t[0] == '\x14' || t[0] == '\x15') ? t : "\x14" + t,
                                                      [&](const std::string& k) { return loc.find(k); });
            }
            auto word = [&](const char* k) { const std::string* w = loc.find(k); return w ? *w : std::string(k); };
            // The key bound to the command (0x5406b0), shown as the binding rows and the "[{command}]" hints show a binding, or
            // the command text itself when no key is bound. TODO(spec): [0x5406b0 not read] that its text for two bound keys is
            // the binding label's.
            auto keyOf = [&](const char* cmd) {
                const auto keys = input.keysFor(cmd);
                return keys.empty() ? std::string(cmd) : ui::keyBindingLabel(keys, [&](const std::string& k) { return loc.find(k); });
            };
            const ui::VoteHud vh = ui::voteHudRows(voteTime, clientTime, voteShown, std::atoi(vcs[2].c_str()), std::atoi(vcs[3].c_str()), voted,
                                                   word("CGAME_VOTE"), word("CGAME_YES"), word("CGAME_NO"), keyOf("vote yes"), keyOf("vote no"));
            const float vscale = ui::kVoteHudScale * place.sy;
            if (const assets::Font* f = font(ctx, vscale <= 0.25f ? "smallFont" : vscale < 0.4f ? "normalFont" : "bigFont")) {
                const uint8_t col[4] = {255, 255, 0, 255};
                const float ns = ui::normalizedTextScale(ui::kVoteHudScale, f->pixelHeight);
                int row = 0;
                for (const std::string* text : {&vh.row1, &vh.row2}) {
                    const ui::Placed pl = place.place(ui::kHSubLeft, ui::kVSubTop, ui::kVoteHudX, row++ == 0 ? ui::kVoteHudY1 : ui::kVoteHudY2, ns, ns);
                    hudText(ctx, out, *text, ui::roundTextOrigin(pl.x), ui::roundTextOrigin(pl.y), pl.w, *f, col, 0, 1.0f, 3);
                }
            }
        }
    }
}

// HUD: the subtitles.
void hudSubtitles(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    auto& input = ctx.setup.input;
    auto& subtitles = ctx.setup.subtitles;
    auto& loc = ctx.items.loc;
    auto& menuEnv = ctx.console.menuEnv;
    const auto& place = hf.place;
    const auto& now = hf.now;
    const uint8_t white[4] = {255, 255, 255, 255};
    // Subtitles (alias subtitle column, 0x4a3540 -> 0x401d60 -> 0x404830 into the third text window, struct
    // 0x5cc2b0 + 0xd40 with 10 lines and fade times 250 / 250 / 500 ms, init 0x403c00; drawn each frame by 0x4bf2e0 ->
    // 0x406c60 -> 0x4068e0 with the same row drawer as the game messages, horizontal and vertical code 1 = left / top
    // of the window, docs/spec/screen-placement.md). Draw gate (0x4bf2e0): cl_paused (0x104309c) == 0, the objectives screen flag (0xf791fc) clear
    // and cg_subtitles (0xf569b8, default 1) set. Position / height from the dvars cg_subtitlePosX / PosY /
    // CharHeight (0xf48cf0 / 0xf48cf4 / 0x1040c78, defaults 120, 400, 12; value read at draw time), width wrap from
    // cg_subtitleWidthWidescreen when the aspect (0xf56a90) > 1.3333 else cg_subtitleWidthStandard (0x4a3540), both
    // default 80; duration max(sound, cg_subtitleMinTime default 3 s). Colour: the row drawer starts from white
    // (alpha = fade), like the game messages. con_subtitleScale (0x5710ac, default 1; 0x406c60 passes it as the last
    // argument of 0x4068e0 -> argument 7 of 0x4062d0, which multiplies the font-selection scale at 0x4062fc) scales
    // the glyphs and the font choice, not the row pitch.
    {
        auto cv = [&](const char* n, float def) {
            const std::string v = menuEnv.getCvar(n);
            return v.empty() ? def : float(std::atof(v.c_str()));
        };
        const bool gate = menuEnv.getCvar("cl_paused") != "1" && !input.objectivesHeld() && cv("cg_subtitles", 1) != 0.0f;
        const float minT = std::max(0.0f, cv("cg_subtitleMinTime", 3.0f));
        std::erase_if(subtitles, [&](const Subtitle& st) { return st.startNs + uint64_t(std::max(st.soundSec, minT) * 1e9f) < now; });
        const float charH = std::clamp(cv("cg_subtitleCharHeight", 12.0f), 1.0f, 480.0f);
        const float conScale = cv("con_subtitleScale", 1.0f);
        const float subScale = charH / 48.0f * float(h) / 480.0f * conScale;
        const size_t width = size_t(std::clamp(cv(float(w) / float(h) > 1.3333f ? "cg_subtitleWidthWidescreen" : "cg_subtitleWidthStandard", 80.0f), 20.0f, 256.0f));
        if (const assets::Font* f = gate ? font(ctx, subScale <= 0.25f ? "smallFont" : subScale >= 0.55f ? "extraBigFont" : subScale < 0.4f ? "normalFont" : "bigFont") : nullptr) {
            std::vector<HudWindowRow> rows;
            for (const auto& st : subtitles) {
                const std::string* t = loc.find(st.key);
                const std::string text = t ? *t : st.key; // an untranslated key is shown as it is
                const uint64_t end = st.startNs + uint64_t(std::max(st.soundSec, minT) * 1e9f);
                std::string cur;
                std::istringstream words(text);
                for (std::string wd; words >> wd;) {
                    if (!cur.empty() && cur.size() + 1 + wd.size() > width) { rows.push_back({cur, st.startNs, end}); cur.clear(); }
                    cur += (cur.empty() ? "" : " ") + wd;
                }
                if (!cur.empty()) rows.push_back({cur, st.startNs, end});
            }
            if (rows.size() > 10) rows.erase(rows.begin(), rows.end() - 10);
            hudDrawWindow(ctx, hf, rows, place.placeX(ui::kHLeft, cv("cg_subtitlePosX", 120.0f)), cv("cg_subtitlePosY", 400.0f), charH, *f, white, 0, charH, conScale);
        }
    }
}

// HUD: the MP scoreboard and the follow text.
void hudScoreboard(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    auto& netClient = ctx.opt.netClient;
    auto& mpSb = ctx.setup.mpSb;
    auto& mpIntermissionView = ctx.setup.mpIntermissionView;
    auto& world = ctx.setup.world;
    auto& killcamRig = ctx.items.killcamRig;
    auto& loc = ctx.items.loc;
    auto& out = hf.out;
    const auto& place = hf.place;
    // Objectives screen (menu "objectiveinfo"; ownerdraws 97 list 0x4c0400 and 96 header 0x4bfdd0). Shown while +scores
    // is held (cgame 0xf791fc, set by 0x4a4d40, cleared by 0x4a4d20; both stamp the touch time 0xf79200 = cg.time); after
    // the release the alpha is (300 - elapsed) / 300 (0x4b0900 with 300 ms), nothing once elapsed >= 300 or without a touch.
    // Both menu items are LEFT / TOP aligned (0x440e60 code 1: x * sx, y * sy). Both ownerdraws test the bool dvar
    // cg_drawpaused (0x1040c4c, default 1) and draw nothing when it is 0. TODO(spec): the multi-byte (Asian) wrap path of 0x4bffb0 (cvar 0xc4d2f8).
    // MP scoreboard (docs/spec/mp-scoreboard.md, src/game/mpscoreboard.cpp): drawn while +scores is held (TAB / F4 in
    // default_mp.cfg) with a 100 ms fade after the release, and forced during intermission (pm_type 5, 0x4cbca0 ->
    // 0x4cb810), where it is the only thing drawn (below, at the end of the HUD).
    if (world && world->multiplayer() && !mpIntermissionView) drawMpScoreboard(ctx, out, w, h);
    // Following another client (pm_flags 0x400000, 0x4cba90): CGAME_FOLLOWING at y 40 and the target's name at y 65, scale 1/3,
    // white (the colour table entry 0x59d038 is 1 1 1 1), while the scoreboard is not shown and the killcam is not showing
    // (flag 0x151ad94, the one that also keeps the kill feed from growing, docs/spec/mp-hud.md). Each text call passes horizontal
    // code 7 (the window centre) and vertical code 1 (TOP); the row starts at -0.5 * its truncated width (docs/spec/screen-placement.md).
    int followRows = 0;
    if (world && world->multiplayer() && !mpSb.shown && !(killcamRig.active && killcamRig.view.replay)) {
        // The host reads its own follow state; a network client the player state it was sent (the follow bit, the target's number).
        std::string followName;
        if (!netClient) {
            const int fol = world->mpFollowing(world->mpLocalClient());
            if (game::Entity* fe = fol >= 0 ? world->mpClientEntity(fol) : nullptr) followName = fe->obj->get("name").toString();
        } else if (const net::ClientSnapshot* fs = netClient->latest();
                   fs && netgame::RemoteView::following(*fs) && !netgame::RemoteView::killcam(*fs)) {
            int ft = 0;
            netgame::RemoteView::clientInfo(*fs, netgame::readPs(fs->ps).clientNum, followName, ft);
        }
        const bool te = !followName.empty();
        const float s3 = 1.0f / 3.0f, fs = s3 * place.sy;
        if (te) if (const assets::Font* f = font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
            const std::string* lab = loc.find("CGAME_FOLLOWING");
            const uint8_t white[4] = {255, 255, 255, 255};
            const float ns = ui::normalizedTextScale(s3, f->pixelHeight);
            auto line = [&](const std::string& t, float y) {
                float adv = 0;
                for (size_t i = 0; i < t.size(); ++i) {
                    if (t[i] == '^' && i + 1 < t.size() && t[i + 1] >= '0' && t[i + 1] <= '9') { ++i; continue; }
                    if (const auto* g = f->find((unsigned char)t[i])) adv += float(g->dx);
                }
                const ui::Placed pl = place.place(ui::kHCenterSafe, ui::kVTop, -0.5f * float(int(adv * ns)), y, ns, ns);
                hudText(ctx, out, t, ui::roundTextOrigin(pl.x), ui::roundTextOrigin(pl.y), pl.w, *f, white, 0.0f, 1.0f, 3);
                ++followRows;
            };
            line(lab ? *lab : std::string("CGAME_FOLLOWING"), 40.0f);
            line(followName, 65.0f);
        }
    }
    // Debug: IW2_FOLLOW_TRACE, one line per HUD frame of a follow view or a killcam with the "following" rows drawn
    // (tests/iw2view_follow.sh).
    static const bool followTextTrace = std::getenv("IW2_FOLLOW_TRACE") != nullptr;
    if (followTextTrace && world && world->multiplayer() && !mpSb.shown) {
        bool follow = false, replay = false;
        if (netClient) {
            if (const net::ClientSnapshot* fs = netClient->latest()) {
                follow = netgame::RemoteView::following(*fs);
                replay = netgame::RemoteView::killcam(*fs);
            }
        } else {
            replay = world->mpLocalClient() >= 0 && world->mpKillcamView(1.0f).active;
            follow = replay || world->mpFollowing(world->mpLocalClient()) >= 0;
        }
        if (follow) log::tracef("follow", "fwtext net=%d killcam=%d rows=%d\n", netClient ? 1 : 0, int(replay), followRows);
    }
}

// HUD: the chat lines, the chat history and the message field.
void hudChat(ClientState& ctx, HudFrame& hf) {
    const uint32_t h = hf.h;
    auto& world = ctx.setup.world;
    auto& chatBuffer = ctx.setup.chatBuffer;
    auto& chatHistory = ctx.setup.chatHistory;
    auto& chatField = ctx.setup.chatField;
    auto& loc = ctx.items.loc;
    auto& menuEnv = ctx.console.menuEnv;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    const auto& left43 = hf.left43;
    // MP chat lines (0x4c7760) and the message field (0x406d2d), docs/spec/mp-chat.md. Positions are the vec2 dvars
    // cg_hudChatPosition (5 150) and cg_hudSayPosition (5 126) in the 640x480 screen, text scale 0.2083.
    if (world && world->multiplayer()) {
        const float ts = 0.2083333f, fs = ts * float(h) / 480.0f;
        if (const assets::Font* f = font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
            const float gs = ts * 48.0f / float(f->pixelHeight) * sc;
            auto vec2 = [&](const char* n, float dx, float dy) {
                std::istringstream in(menuEnv.getCvar(n));
                float x = dx, y = dy;
                if (!(in >> x >> y)) x = dx, y = dy;
                return std::array<float, 2>{x, y};
            };
            auto textW = [&](const std::string& t) { // virtual units
                float tw = 0;
                for (size_t i = 0; i < t.size(); ++i) {
                    if (t[i] == '^' && i + 1 < t.size() && t[i + 1] >= '0' && t[i + 1] <= '9') { ++i; continue; }
                    if (const auto* g = f->find((unsigned char)t[i])) tw += float(g->dx) * ts * 48.0f / float(f->pixelHeight);
                }
                return std::nearbyint(tw);
            };
            const auto cp = vec2("cg_hudChatPosition", 5.0f, 150.0f);
            // While the message field is open and iw2_chatHistory is on, the history panel (OpenIW2 addition) takes the place of the
            // fading chat lines: the same rows, bar colours and font, the last kVisible lines of the session, scrolled with
            // PgUp / PgDn / the wheel. Otherwise the chat lines are drawn as in the original.
            const bool historyPanel = chatField.open && cvarInt(ctx, "iw2_chatHistory", 1) != 0;
            const auto lines = historyPanel ? chatHistory.view() : chatBuffer.frame(cgNowMs(ctx), cvarInt(ctx, "cg_chatHeight", 8), cvarInt(ctx, "cg_chatTime", 12000));
            if (historyPanel) { // the window: a translucent dark rectangle with a thin border and a header, a fixed height whatever the line count
                const auto sp = vec2("cg_hudSayPosition", 5.0f, 126.0f);
                const auto pr = game::mpChatPanelRect(cp[0], cp[1], game::mpChatFieldBaseline(sp[1], ts));
                const float x0 = pr.x0, x1 = pr.x1, y0 = pr.y0, y1 = pr.y1;
                auto rect = [&](float ax, float ay, float bx, float by, uint8_t r, uint8_t g, uint8_t bl, uint8_t a) {
                    Quad2D q{left43 + ax * sc, ay * sc, left43 + bx * sc, by * sc};
                    q.rgba[0] = r, q.rgba[1] = g, q.rgba[2] = bl, q.rgba[3] = a;
                    out.push_back(q);
                };
                rect(x0, y0, x1, y1, 0, 0, 0, 140);
                rect(x0, y0, x1, y0 + 1.0f, 150, 150, 150, 160); // border
                rect(x0, y1 - 1.0f, x1, y1, 150, 150, 150, 160);
                rect(x0, y0, x0 + 1.0f, y1, 150, 150, 150, 160);
                rect(x1 - 1.0f, y0, x1, y1, 150, 150, 150, 160);
                rect(x0 + 1.0f, y0 + 12.0f, x1 - 1.0f, y0 + 13.0f, 150, 150, 150, 100); // under the header
                const uint8_t grey[4] = {200, 200, 200, 255};
                hudText(ctx, out, "Chat", left43 + (x0 + 4.0f) * sc, (y0 + 10.0f) * sc, gs, *f, grey, 0.0f, 1.0f, 3);
            }
            for (size_t i = 0; i < lines.size(); ++i) {
                const auto& l = lines[i];
                const float y = game::mpChatLineTop(cp[1], historyPanel ? int(lines.size() - 1 - i) : int(i)); // the panel lists oldest first
                // Strip colour: the line's first ^N (0x4032e0: 8 g_TeamColor_Allies, 9 g_TeamColor_Axis), rgb x 0.25, alpha x 0.6.
                static const float kTab[10][3] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0, 0, 1}, {0, 1, 1}, {1, 0, 1}, {1, 1, 1}, {0.5f, 0.5f, 1}, {1, 0.5f, 0.5f}};
                const float* col = l.code >= 0 ? kTab[l.code] : kTab[7];
                Quad2D bar{left43 + cp[0] * sc, y * sc, left43 + (cp[0] + textW(l.text) + 24.0f) * sc, (y + 10.0f) * sc};
                bar.texture = materialTexture(ctx, "hudcolorbar");
                for (int k = 0; k < 3; ++k) bar.rgba[k] = uint8_t(std::clamp(col[k] * 0.25f, 0.0f, 1.0f) * 255.0f);
                bar.rgba[3] = uint8_t(std::clamp(l.alpha * 0.6f, 0.0f, 1.0f) * 255.0f);
                out.push_back(bar);
                const uint8_t white[4] = {255, 255, 255, uint8_t(std::clamp(l.alpha, 0.0f, 1.0f) * 255.0f)};
                hudText(ctx, out, l.text, left43 + cp[0] * sc, (y + 9.0f) * sc, gs, *f, white, 0.0f, 1.0f, 3);
            }
            if (historyPanel && chatHistory.scroll() > 0) { // a scrolled-back view is marked with the number of newer lines below
                const uint8_t grey[4] = {200, 200, 200, 255};
                const std::string mark = "(+" + std::to_string(chatHistory.scroll()) + ")";
                hudText(ctx, out, mark, left43 + (cp[0] + 395.0f) * sc, (game::mpChatLineTop(cp[1], game::MpChatHistory::kVisible - 1) - 14.0f + 10.0f) * sc, gs, *f, grey, 0.0f, 1.0f, 3); // in the header, right
            }
            // The field: "<EXE_SAY>: " or "<EXE_SAYTEAM>: " and the text, below the history (docs/spec/mp-chat.md). TODO(spec): the label colour, the cursor.
            if (chatField.open) {
                const auto sp = vec2("cg_hudSayPosition", 5.0f, 126.0f);
                const std::string* lab = loc.find(chatField.team ? "EXE_SAYTEAM" : "EXE_SAY");
                const std::string label = (lab ? *lab : std::string(chatField.team ? "EXE_SAYTEAM" : "EXE_SAY")) + ": ";
                const uint8_t white[4] = {255, 255, 255, 255};
                const float fieldY = game::mpChatFieldBaseline(sp[1], ts); // 160 with the defaults, below the newest history line
                hudText(ctx, out, label + chatField.text + "_", left43 + sp[0] * sc, fieldY * sc, gs, *f, white, 0.0f, 1.0f, 3);
            }
        }
    }
}

// HUD: the single-player objectives screen.
void hudObjectives(ClientState& ctx, HudFrame& hf) {
    const uint32_t w = hf.w;
    const uint32_t h = hf.h;
    auto& hudFade = ctx.setup.hudFade;
    auto& world = ctx.setup.world;
    auto& loc = ctx.items.loc;
    auto& objListItem = ctx.console.objListItem;
    auto& objHeaderItem = ctx.console.objHeaderItem;
    auto& objMenuX = ctx.console.objMenuX;
    auto& objMenuY = ctx.console.objMenuY;
    auto& menuEnv = ctx.console.menuEnv;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    if (world && !world->multiplayer() && objListItem && objHeaderItem && menuEnv.getCvar("cg_drawpaused") != "0") {
        float objAlpha = 0.0f;
        if (hudFade.objectivesHeld) objAlpha = 1.0f;
        else if (hudFade.objectives != 0) {
            const int64_t el = cgNowMs(ctx) - hudFade.objectives;
            if (el < 300) objAlpha = el <= 0 ? 1.0f : float(300 - el) / 300.0f;
        }
        if (objAlpha > 0.0f) {
            auto b8 = [](float v) { return uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
            auto rnd = [](float v) { return std::nearbyint(v + 9.3e-10f); }; // fistp of (v + 2^-31), 0x591f20
            const float sr = rnd(sc);
            const auto fontFor = [&](float ts) -> const assets::Font* {
                const float fs = ts * float(h) / 480.0f;
                return font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont");
            };
            // List (0x4c0400): the rows run down from the item's y (a baseline); icon 16 x 16 above it.
            {
                const ui::Item& it = *objListItem;
                const float rx = objMenuX + it.rect.x, ry = objMenuY + it.rect.y, rw = it.rect.w, rh = it.rect.h;
                if (const assets::Font* f = fontFor(it.textScale)) {
                    const float gs = it.textScale * 48.0f / float(f->pixelHeight);
                    const float fontH = rnd(it.textScale * 48.0f);
                    const float rowH = std::max(fontH, rh);
                    const int wrapPx = float(w) / float(h) <= 4.0f / 3.0f + 1e-4f ? 600 : 530; // cg_objectiveListWrapCountStandard / Widescreen
                    const auto textW = [&](const std::string& t) {
                        float tw = 0;
                        for (unsigned char ch : t)
                            if (const auto* g = f->find(ch)) tw += float(g->dx) * gs;
                        return int(rnd(tw));
                    };
                    float y = ry, lastIconTop = 0;
                    std::array<uint8_t, 4> lastCol{255, 255, 255, 255};
                    for (const auto& ob : world->objectives()) {
                        if (ob.state < 1 || ob.state > 5) continue;
                        if (ob.state == 2) { y += rowH + 4.0f; continue; } // invisible: only the row step (0x4c0733)
                        std::array<uint8_t, 4> col{};
                        std::string mat;
                        switch (ob.state) {
                        case 1: col = {b8(0.6f), b8(0.6f), b8(0.6f), b8(objAlpha)}; mat = ob.icon.empty() ? "checkbox_active" : ob.icon; break;
                        case 3: col = {b8(0.35f), b8(0.35f), b8(0.35f), b8(objAlpha)}; mat = "checkbox_done"; break;
                        case 4: col = {255, 255, 255, b8(objAlpha)}; mat = ob.icon.empty() ? "checkbox_current" : ob.icon; break;
                        default: col = {b8(0.4f), b8(0.3f), b8(0.3f), b8(objAlpha)}; mat = "ui/assets/checkbox_fail"; break;
                        }
                        lastCol = col;
                        {
                            Quad2D q{rx * sc, (y - rh) * sc, (rx + rw) * sc, (y - rh) * sc + rh * sc};
                            std::memcpy(q.rgba, col.data(), 4);
                            q.texture = materialTexture(ctx, mat);
                            out.push_back(q);
                            lastIconTop = (y - rh) * sc;
                        }
                        // Text: the localized reference with its "&&N" arguments (after \x1f, see objective_string).
                        std::string text = ob.text.substr(0, ob.text.find('\x1f'));
                        if (const std::string* t = loc.find(text)) text = *t;
                        for (size_t at = ob.text.find('\x1f'), n = 1; at != std::string::npos; ++n) {
                            const size_t next = ob.text.find('\x1f', at + 1);
                            const std::string mark = "&&" + std::to_string(n);
                            if (const size_t k = text.find(mark); k != std::string::npos)
                                text.replace(k, mark.size(), ob.text.substr(at + 1, next == std::string::npos ? next : next - at - 1));
                            at = next;
                        }
                        const float tx = rnd((rx + rw + 12.0f) * sc);
                        const auto drawLine = [&](const std::string& ln) {
                            hudText(ctx, out, ln, tx, rnd(((rowH - rh) * 0.5f + y) * sc), gs * sc, *f, col.data(), 0.0f, 1.0f, it.textStyle);
                            y += rowH + 4.0f;
                        };
                        // 0x4bffb0: while the width exceeds the wrap count, break at the last space whose prefix fits
                        // (scanning back from the end); no fitting space leaves the text as it is.
                        while (textW(text) > wrapPx) {
                            size_t cut = std::string::npos;
                            for (size_t n = text.size(); n-- > 1;)
                                if (text[n] == ' ' && textW(text.substr(0, n)) <= wrapPx) { cut = n; break; }
                            if (cut == std::string::npos) break;
                            drawLine(text.substr(0, cut));
                            text = text.substr(cut + 1);
                        }
                        drawLine(text);
                    }
                    // Connector line (0x4d4990 twice; horizontal code 5 = already screen pixels, vertical code 1):
                    // from the first row's top down to the last icon's top, in the gap between the icons and the text.
                    const float yTop = ry - fontH;
                    const float D = lastIconTop - yTop;
                    if (lastIconTop != 0.0f && D != 0.0f) {
                        const float X = ((12.0f - sr) * 0.5f + rw + rx) * sc;
                        Quad2D sh{X + sr, (yTop + 1.0f) * sc, X + sr + 1.0f, (yTop + 1.0f) * sc + D * sc};
                        sh.rgba[0] = sh.rgba[1] = sh.rgba[2] = 0, sh.rgba[3] = b8(objAlpha);
                        out.push_back(sh);
                        Quad2D ln{X, yTop * sc, X + sr, yTop * sc + D * sc};
                        std::memcpy(ln.rgba, lastCol.data(), 4);
                        out.push_back(ln);
                    }
                }
            }
            // Header (0x4bfdd0): CGAME_MISSIONOBJECTIVES at the item's x / baseline y, the item colour; below it a one pixel
            // underline (thickness round(sy)) from x to the mirrored right margin with a black copy one pixel right / down.
            {
                const ui::Item& it = *objHeaderItem;
                const float rx = objMenuX + it.rect.x, ry = objMenuY + it.rect.y;
                if (const assets::Font* f = fontFor(it.textScale)) {
                    const std::string* t = loc.find("CGAME_MISSIONOBJECTIVES");
                    const uint8_t col[4] = {b8(it.foreColor[0]), b8(it.foreColor[1]), b8(it.foreColor[2]), b8(objAlpha)};
                    hudText(ctx, out, t ? *t : std::string("CGAME_MISSIONOBJECTIVES"), rnd(rx * sc), rnd(ry * sc),
                            it.textScale * 48.0f / float(f->pixelHeight) * sc, *f, col, 0.0f, 1.0f, it.textStyle);
                    const float t0 = rx * sc, W = -rx * sc + float(w) - t0, y0 = ry * sc;
                    Quad2D sh{t0 + sr, y0 + 2.0f * sr, t0 + sr + W, y0 + 2.0f * sr + 1.0f};
                    sh.rgba[0] = sh.rgba[1] = sh.rgba[2] = 0, sh.rgba[3] = b8(objAlpha);
                    out.push_back(sh);
                    Quad2D ln{t0, y0 + sr, t0 + W, y0 + sr + sr};
                    std::memcpy(ln.rgba, col, 4);
                    out.push_back(ln);
                }
            }
        }
    }
}

// HUD: the dead quote.
void hudDeadQuote(ClientState& ctx, HudFrame& hf) {
    const uint32_t h = hf.h;
    auto& world = ctx.setup.world;
    auto& deadScreenMs = ctx.setup.deadScreenMs;
    auto& loc = ctx.items.loc;
    auto& deadQuoteItem = ctx.console.deadQuoteItem;
    auto& out = hf.out;
    const auto& sc = hf.sc;
    const auto& left43 = hf.left43;
    // Dead quote (ownerdraw CG_DEADQUOTE, 0x4aa2a0): after opendeadscreen the ui_deadquote dvar (a leading '@'
    // skipped, localized) fades in over hud_deathQuoteFadeTime ms (default 1000) of client time. 0x4cc6a0 wraps
    // it at spaces to the item width, centres each line on rect x + textalignx, line step text height + 5;
    // the glyph scale is textscale × 48 / font pixel height (gfx refexport +0x128, 0x1000bfa0). The item's
    // textstyle reaches the text draw (menu 0x4cec99 → 0x4c4070 → 0x4aa690 → 0x4aa2a0 → 0x4cc6a0 → 0x4c3790),
    // so ITEM_TEXTSTYLE_SHADOWED gets the renderer's shadow (see hudText). TODO(spec): [argument mapping not read] which ownerdraw
    // arguments carry textalignx/textaligny (from the menu's "point to center around" comments).
    if (world && deadQuoteItem && deadScreenMs && deadScreenMs < cgNowMs(ctx)) {
        const auto qv = world->cvars.find("ui_deadquote");
        // Font for textfont 0 (0x4c38e0): textscale × (screen height / 480) ≤ ui_smallFont (0.25) → $smallfont,
        // ≥ ui_extraBigFont (0.55) → $extrabigfont, < ui_bigFont (0.4) → $font, else $bigfont. The aliases
        // are the assetGlobalDef fonts of ui/main.menu (smallFont, font = normalFont, bigFont, extraBigFont).
        auto cvarF = [&](const char* k, float def) {
            auto it = world->cvars.find(k);
            return it == world->cvars.end() ? def : float(std::atof(it->second.c_str()));
        };
        const float fs = deadQuoteItem->textScale * float(h) / 480.0f;
        const char* fontName = fs <= cvarF("ui_smallFont", 0.25f) ? "smallFont" : fs >= cvarF("ui_extraBigFont", 0.55f) ? "extraBigFont"
                             : fs < cvarF("ui_bigFont", 0.4f) ? "normalFont" : "bigFont";
        const assets::Font* f = font(ctx, fontName);
        if (qv != world->cvars.end() && f) {
            int fadeMs = 1000;
            if (auto it = world->cvars.find("hud_deathQuoteFadeTime"); it != world->cvars.end()) fadeMs = std::atoi(it->second.c_str());
            const int64_t since = cgNowMs(ctx) - deadScreenMs;
            const float alpha = fadeMs > 0 && since <= fadeMs ? float(since) / float(fadeMs) : 1.0f;
            std::string key = qv->second;
            if (!key.empty() && key[0] == '@') key.erase(0, 1);
            const std::string* t = loc.find(key);
            const std::string text = t ? *t : key;
            const ui::Item& qi = *deadQuoteItem;
            const float gs = qi.textScale * 48.0f / float(f->pixelHeight); // virtual units per font pixel
            auto width = [&](const std::string& str) {
                float wd = 0;
                for (unsigned char ch : str)
                    if (const auto* g = f->find(ch)) wd += float(g->dx) * gs;
                return wd;
            };
            std::vector<std::string> lines;
            std::string line, word;
            auto flushWord = [&] {
                if (!line.empty() && width(line + " " + word) > qi.rect.w) { lines.push_back(line); line.clear(); }
                line += (line.empty() ? "" : " ") + word;
                word.clear();
            };
            for (char ch : text) {
                if (ch == ' ' || ch == '\t') { if (!word.empty()) flushWord(); }
                else if (ch == '\n') { if (!word.empty()) flushWord(); lines.push_back(line); line.clear(); }
                else word += ch;
            }
            if (!word.empty()) flushWord();
            if (!line.empty()) lines.push_back(line);
            const uint8_t rgba[4] = {uint8_t(qi.foreColor[0] * 255), uint8_t(qi.foreColor[1] * 255), uint8_t(qi.foreColor[2] * 255),
                                     uint8_t(std::clamp(qi.foreColor[3] * alpha, 0.0f, 1.0f) * 255)};
            const float step = float(int(qi.textScale * 48.0f) + 5);
            float y = qi.rect.y + qi.textAlignY;
            for (const auto& l : lines) {
                hudText(ctx, out, l, left43 + (qi.rect.x + qi.textAlignX) * sc, y * sc, gs * sc, *f, rgba, 0.5f, 1.0f, qi.textStyle);
                y += step;
            }
        }
    }
}

} // namespace iw2view
