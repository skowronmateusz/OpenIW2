// A part of iw2view's main() (buildHud: the whole HUD and menu overlay of a frame), included by main.cpp inside the function at this point.
// It is not a unit of its own: the code is lambdas over the locals of main(), so it only compiles in that scope.
// Split off from main.cpp to keep every source file small.
        auto buildHud = [&](uint32_t w, uint32_t h, const Camera& c) {
            menuScreenH = float(h);
            if (world && world->multiplayer() && !netClient) mpIntermissionView = world->mpSessionState(world->mpLocalClient()) == 3;
            std::vector<Quad2D> out, front; // front: foreground script elements, drawn last
            std::vector<Quad2D> scopeQuads; // scope / binocular overlay: drawn below the script HUD elements and subtitles (see below)
            size_t hudElemStart = 0;
            const float sc = float(h) / 480.0f;               // virtual pixel to screen pixel
            const float left43 = (float(w) - 640.0f * sc) * 0.5f; // left edge of the 4:3 area
            const ui::ScrPlace place = ui::ScrPlace::forWindow(float(w), float(h)); // docs/spec/screen-placement.md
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
                    start = float(game::mpKillcamHudStart(int64_t(start), int64_t(tm.asFloat()), kf, cgNowMs()));
                return std::clamp((float(cgNowMs()) - start) / tm.asFloat(), 0.0f, 1.0f);
            };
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
                    q.texture = materialTexture(mat);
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
            const auto hitMode = game::hitMarkerMode(float(std::atof(menuEnv.getCvar("iw2_hitMarker").c_str())));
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
                        q.texture = materialTexture(shader);
                        if (shader == "black") q.rgba[0] = q.rgba[1] = q.rgba[2] = 0;
                        dst.push_back(q);
                        if (o->get("$clockdur").isNumber()) {
                            // Clock needle (cgame 0x4c2c30): material + "needle" over the same box, rotated by the angle of the
                            // remaining (or elapsed) time: R * 360 / duration (or one turn per minute without a duration), in 1/65536 turns.
                            const float endMs = o->get("$timerend").asFloat();
                            float r = o->get("$clockup").asInt() ? float(cgNowMs()) - endMs : endMs - float(cgNowMs());
                            r = std::max(0.0f, r);
                            const float dur = o->get("$clockdur").asFloat();
                            const int a16 = (dur != 0.0f ? int(r * 360.0f / dur * 182.04444885f) : int(r * 1.0922666f)) & 0xffff;
                            Quad2D n = q;
                            n.texture = materialTexture(shader + "needle");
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
                        const int secs = std::max(0, up ? int((float(cgNowMs()) - o->get("$timerend").asFloat()) / 1000.0f)
                                                        : int(std::ceil((o->get("$timerend").asFloat() - float(cgNowMs())) / 1000.0f)));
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
                    const assets::Font* f = font(hudFont);
                    if (f) {
                        const ui::Placed pl = place.place(hCode, vCode, x, y, 0.0f, 0.0f);
                        hudText(dst, text, pl.x, pl.y, textScale * 48.0f / float(f->pixelHeight) * sc, *f, rgba, fx, fy);
                    }
                }
            }
            {
                const uint64_t now = SDL_GetTicksNS();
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
                struct WindowRow { std::string text; uint64_t startNs, endNs; const ScreenMessage::Obit* obit = nullptr; };
                auto windowRows = [&](bool bold, size_t width, size_t lines) {
                    std::vector<WindowRow> rows;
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
                // Window row drawing (0x4065e0): each row has a start and an end time (row fields [8] and [4]). Fade: alpha ×
                // age / fadeIn while age < window +0x1c (250 ms), else × remaining / fadeOut while remaining < +0x20 (500 ms)
                // (0x406758 / 0x40677b); no row is drawn before its start or after its end. Scroll (first loop 0x406628): every
                // row younger than +0x18 (250 ms) moves the whole window down by (1 − age / 250) × the row pitch, so the
                // rows slide up when a new row is added.
                auto drawWindow = [&](const std::vector<WindowRow>& rows, float x, float yBottom, float pitch, const assets::Font& f,
                                      const uint8_t base[4], float alignX, float charH = 12.0f, float glyphScale = 1.0f) {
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
                                hudText(out, ob->attacker, px, ry * sc, gs, f, ac, 0, 0, 3);
                                px += textW(ob->attacker) + space;
                            }
                            const float ih = ob->iconH * charH * sc, iw = ob->iconW * charH * sc;
                            const float iy = ry * sc + (charH * sc - ih) * 0.5f;
                            Quad2D q{px, iy, px + iw, iy + ih};
                            if (ob->flip) q.s0 = 1, q.s1 = 0;
                            q.rgba[0] = q.rgba[1] = q.rgba[2] = 255;
                            q.rgba[3] = col[3];
                            q.texture = materialTexture(ob->icon);
                            out.push_back(q);
                            px += iw + space;
                            uint8_t vc[4];
                            rgb(ob->victimRgb, vc);
                            hudText(out, ob->victim, px, ry * sc, gs, f, vc, 0, 0, 3);
                            continue;
                        }
                        hudText(out, it->text, x, ry * sc, charH * glyphScale / float(f.pixelHeight) * sc, f, col, alignX, 0, 3);
                    }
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
                    const int64_t el = cgNowMs() - hudFade.objectives;
                    if (el < 300) objFade = el <= 0 ? 1.0f : float(300 - el) / 300.0f;
                }
                const float msgAlpha = menuEnv.getCvar("cl_paused") == "1" ? 0.0f : 1.0f - objFade;
                const uint8_t white[4] = {255, 255, 255, 255};
                const uint8_t whiteMsg[4] = {255, 255, 255, uint8_t(std::clamp(msgAlpha, 0.0f, 1.0f) * 255.0f)};
                const float msgScale = 12.0f / 48.0f * float(h) / 480.0f;
                if (const assets::Font* f = font(msgScale <= 0.25f ? "smallFont" : msgScale >= 0.55f ? "extraBigFont" : msgScale < 0.4f ? "normalFont" : "bigFont")) {
                    // MP: anchored above the compass (game::mpGameMessageWindowY), bottom-relative; SP: y 100.
                    float msgY = 100.0f;
                    if (world && world->multiplayer()) {
                        const ui::Rect cr = compassMenu ? compassMenu->rect : ui::Rect{-20, -140, 160, 160};
                        const auto cv = world->cvars.find("cg_hudCompassSize");
                        const float csz = cv == world->cvars.end() || cv->second.empty() ? 1.0f : float(std::atof(cv->second.c_str()));
                        msgY = 480.0f + game::mpGameMessageWindowY(cr.y, cr.h, csz);
                    }
                    if (msgAlpha > 0) drawWindow(windowRows(false, 70, 9), place.placeX(ui::kHLeft, 6.0f), msgY, 12.0f, *f, whiteMsg, 0);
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
                    if (const assets::Font* f = font(scale <= 0.25f ? "smallFont" : scale < 0.4f ? "normalFont" : "boldFont")) {
                        if (msgAlpha > 0) drawWindow(windowRows(true, 60, 9), place.placeX(ui::kHCenterSafe, 0.0f), 180.0f, 16.0f, *f, whiteMsg, 0);
                    }
                }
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
                    const float a = game::mpCenterPrintAlpha(mpCenterStartMs, cgNowMs(), ctMs);
                    if (a < 0.0f) mpCenterStartMs = -1;
                    else {
                        const std::string text = game::localizeTextMessage(mpCenterText, [&](const std::string& k) { return loc.find(k); });
                        const float scale = 9.0f / 32.0f;
                        const float vscale = scale * place.sy;
                        if (const assets::Font* f = font(vscale <= 0.25f ? "smallFont" : vscale < 0.4f ? "normalFont" : "bigFont")) {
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
                                hudText(out, row, ui::roundTextOrigin(pl.x), ui::roundTextOrigin(pl.y), pl.w, *f, col, 0.0f, 1.0f, 3);
                                y += rowH;
                            }
                        }
                    }
                }
                // MP crosshair names (0x4c97c0 / 0x4c9700): the trace each frame, the teammate's name 150 ms after the last hit
                // with a 100 ms fade, at (cg_drawCrosshairNamesPosX 300, cg_drawCrosshairNamesPosY 180 + 16), scale 1/3,
                // shadowed, white. The text call passes horizontal code 0 and vertical code 0 (SUBLEFT / SUBTOP: the left of the 4:3 box,
                // the top), so the position is the baseline's.
                if (world && world->multiplayer() && menuEnv.getCvar("cg_drawCrosshairNames") != "0") {
                    const Vec3 fw = c.forward();
                    const int hit = world->mpCrosshairClient({c.pos.x, c.pos.y, c.pos.z}, {fw.x, fw.y, fw.z});
                    if (hit >= 0 && hit != world->mpFollowing(world->mpLocalClient())) mpCrossClient = hit, mpCrossMs = cgNowMs();
                    const float a = mpCrossMs >= 0 ? game::mpCrosshairNameAlpha(cgNowMs() - mpCrossMs) : -1.0f;
                    game::Entity* te = a > 0 ? world->mpClientEntity(mpCrossClient) : nullptr;
                    if (te && game::mpCrosshairNameVisible(world->mpLocalTeam(), world->mpTeamOf(te))) {
                        const std::string nm = world->mpState().clients[size_t(mpCrossClient)].name;
                        auto num = [&](const char* n, float def) { const std::string v = menuEnv.getCvar(n); return v.empty() ? def : float(std::atof(v.c_str())); };
                        const float scale = 1.0f / 3.0f, vscale = scale * place.sy;
                        if (const assets::Font* f = font(vscale <= 0.25f ? "smallFont" : vscale < 0.4f ? "normalFont" : "bigFont")) {
                            const uint8_t col[4] = {255, 255, 255, uint8_t(std::clamp(a, 0.0f, 1.0f) * 255.0f)};
                            const float ns = ui::normalizedTextScale(scale, f->pixelHeight);
                            const ui::Placed pl = place.place(ui::kHSubLeft, ui::kVSubTop, num("cg_drawCrosshairNamesPosX", 300.0f),
                                                              num("cg_drawCrosshairNamesPosY", 180.0f) + 16.0f, ns, ns);
                            hudText(out, nm, ui::roundTextOrigin(pl.x), ui::roundTextOrigin(pl.y), pl.w, *f, col, 0, 1.0f, 3);
                        }
                    }
                }
                // The vote HUD (MP 0x4cb5b0, docs/spec/mp-vote.md "Client"): two rows while configstring 15 names a vote time, at x 8 with
                // the baselines 200 and 210 in the 4:3 box (horizontal and vertical code 0), scale 10 / 48, shadowed, yellow.
                if (world && world->multiplayer()) {
                    std::string vcs[4];
                    bool voted = false;
                    int clientTime = int(cgNowMs()); // the client time (cg.time), on the level clock of a server in this process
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
                        if (const assets::Font* f = font(vscale <= 0.25f ? "smallFont" : vscale < 0.4f ? "normalFont" : "bigFont")) {
                            const uint8_t col[4] = {255, 255, 0, 255};
                            const float ns = ui::normalizedTextScale(ui::kVoteHudScale, f->pixelHeight);
                            int row = 0;
                            for (const std::string* text : {&vh.row1, &vh.row2}) {
                                const ui::Placed pl = place.place(ui::kHSubLeft, ui::kVSubTop, ui::kVoteHudX, row++ == 0 ? ui::kVoteHudY1 : ui::kVoteHudY2, ns, ns);
                                hudText(out, *text, ui::roundTextOrigin(pl.x), ui::roundTextOrigin(pl.y), pl.w, *f, col, 0, 1.0f, 3);
                            }
                        }
                    }
                }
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
                    if (const assets::Font* f = gate ? font(subScale <= 0.25f ? "smallFont" : subScale >= 0.55f ? "extraBigFont" : subScale < 0.4f ? "normalFont" : "bigFont") : nullptr) {
                        std::vector<WindowRow> rows;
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
                        drawWindow(rows, place.placeX(ui::kHLeft, cv("cg_subtitlePosX", 120.0f)), cv("cg_subtitlePosY", 400.0f), charH, *f, white, 0, charH, conScale);
                    }
                }
            }
            // Scope overlay (0x4bcdd0 → 0x4bca90): the weapon's adsOverlayShader, white with the overlay alpha. Wider than
            // 320 or taller than 240 (adsOverlayWidth / Height, virtual units): one quad of that size centred on the
            // view; else four quads of that size around the centre, mirrored (u and/or v flipped) towards the right and
            // bottom. Outside it (0x4bc980) the rest of the screen is filled with the same material: left and right
            // strips with u = 0 (t 0..1), top and bottom with v = 0 (s 0..1). The centre is the screen centre: 0x4bcdd0 draws only while the overlay test
            // 0x4bc8a0 holds, and then the gun angles of 0x4b60e0 are the final view angles, so the projection 0x4bc6e0 of their direction
            // onto the view is (0, 0) (docs/spec/weapons.md "Scope overlay centre"); the sway is already in the view angles. TODO(spec):
            // adsOverlayReticle drawing.
            // On a turret 0x4bd760 draws only the turret reticle, so the overlay is not drawn (the aim state is kept).
            if (const float sa = world ? game::scopeOverlayDrawAlpha(scopeAlpha(), world->playerOnTurret()) : 0.0f; sa > 0) {
                // The overlay's weapon: the client's own, or in a killcam the followed client's recorded view weapon.
                auto overlayField = [&](const char* k) -> std::string {
                    if (!killcamRig.active) return pweapon.field(k);
                    const game::MpViewState& vs = killcamRig.view.view;
                    return killcamField(vs.viewWeapon.empty() ? killcamRig.view.weapon : vs.viewWeapon, k);
                };
                const std::string shader = overlayField("adsOverlayShader");
                const int tex = shader.empty() ? -1 : materialTexture(shader);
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
                hintFade = cursorHint.update({cur.hint, cur.weapon, cur.text}, cgNowMs());
                if (static const bool hintLog = std::getenv("IW2_HINT_LOG") != nullptr; hintLog) { // debug: one line per change of the drawn hint
                    static std::string lastLine;
                    const std::string line = hintFade < 0 ? std::string("none") : "hint " + std::to_string(cursorHint.held().hint) + " weapon '" + cursorHint.held().weapon +
                                             "' text '" + cursorHint.held().text + "'" + (cur.hint != 0 || !cur.weapon.empty() ? "" : " (fading)");
                    if (line != lastLine) log::Trace("hint") << "[hint] t=" << cgNowMs() << " " << line << "\n";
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
                        if (const assets::Font* f = font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
                            const float gs = ts * 48.0f / float(f->pixelHeight);
                            float tw = 0;
                            for (unsigned char ch : text)
                                if (const auto* g = f->find(ch)) tw += float(g->dx) * gs;
                            const float textH = float(int(ts * 48.0f));
                            const float x0 = rx - (iw + tw) * 0.5f;
                            hudText(out, text, left43 + x0 * sc, (textH * 0.5f + ry) * sc, gs * sc, *f, white, 0.0f, 1.0f,
                                    cursorHintItem->textStyle); // style: the item's (0x4a9d38)
                            ix = x0 + tw;
                            iy = ry - rh * 0.5f;
                        }
                    }
                    Quad2D q{left43 + ix * sc, iy * sc, 0, 0};
                    q.x1 = q.x0 + iw * sc;
                    q.y1 = q.y0 + rh * sc;
                    std::memcpy(q.rgba, white, 4);
                    q.texture = materialTexture(icon);
                    out.push_back(q);
                }
            }
            // Damage direction icons (0x4bdcb0): for each slot alive (0 < elapsed < cg_hudDamageIconTime 2000), the
            // material hit_direction as a quad of cg_hudDamageIconWidth 128 × cg_hudDamageIconHeight 64 screen pixels,
            // cg_hudDamageIconOffset 128 below the screen centre, turned clockwise by view yaw − icon yaw about the
            // centre (0x4b0490); alpha 2 − 2 · elapsed / duration, at most 1. Not under a scope overlay
            // (cg_hudDamageIconInScope 0). The corner-to-UV order of the gfx quad draw (0x617b68, render command 0x12, handler
            // 0x1002f280) is (0,0) (1,0) (1,1) (0,1) for the corners in the order given.
            // The red damage flash (0x4bdbe0, MP 0x4c99f0; docs/spec/ui.md "Damage feedback"), right before the direction icons:
            // the whole screen (from −10, 10 past the size) in (0.2, 0, 0) with the flash alpha.
            if (world) {
                if (const float fa = viewImp.damageFlashAlpha(cgNowMs()); fa > 0) {
                    if (static const bool tr = std::getenv("IW2_DAMAGE_TRACE") != nullptr; tr)
                        log::tracef("damage", "damagetrace t=%lld flash=%.3f\n", (long long)cgNowMs(), double(fa));
                    Quad2D q{-10.0f, -10.0f, float(w) + 10.0f, float(h) + 10.0f};
                    q.rgba[0] = uint8_t(game::ViewImpulses::kDamageFlashRgb[0] * 255.0f);
                    q.rgba[1] = q.rgba[2] = 0;
                    q.rgba[3] = uint8_t(std::clamp(fa, 0.0f, 1.0f) * 255.0f);
                    out.push_back(q);
                }
            }
            if (world && !(scopeAlpha() > 0)) {
                const int64_t nowMs = cgNowMs();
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
                    q.texture = materialTexture("hit_direction");
                    out.push_back(q);
                }
            }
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
                const assets::Font* f = font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont");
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
                    hudText(out, text, left43 + x0 * sc, (textH * 0.5f + ry) * sc, gs * sc, *f, white, 0.0f, 1.0f,
                            mantleHintItem->textStyle); // style: the item's (0x4aa05b)
                    Quad2D q{left43 + (x0 + tw) * sc, (ry - rh * 0.5f) * sc, 0, 0};
                    q.x1 = q.x0 + rw * sc;
                    q.y1 = q.y0 + rh * sc;
                    std::memcpy(q.rgba, white, 4);
                    q.texture = materialTexture("hint_mantle");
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
                    if (const assets::Font* f = font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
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
                        hudText(out, text, left43 + (320.0f - float(int(tw * 0.5f))) * sc, 110.0f * sc, gs * sc, *f, white, 0.0f, 1.0f,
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
                const int64_t nowMs = cgNowMs();
                if (invalidCmd.update(nowMs)) {
                    const std::string key = game::InvalidCmdHint::key(invalidCmd.state);
                    const std::string* t = loc.find(key);
                    const std::string text = t ? *t : key;
                    const float ts = invalidCmdItem->textScale;
                    const float fs = ts * float(h) / 480.0f;
                    if (const assets::Font* f = font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
                        const float alpha = invalidCmd.alpha(nowMs);
                        const float gs = ts * 48.0f / float(f->pixelHeight);
                        float tw = 0;
                        for (unsigned char ch : text)
                            if (const auto* g = f->find(ch)) tw += float(g->dx) * gs;
                        const float half = std::nearbyint(float(int(tw)) * 0.5f + 9.3e-10f);
                        uint8_t col[4];
                        for (int k = 0; k < 3; ++k) col[k] = uint8_t(std::clamp(invalidCmdItem->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
                        col[3] = uint8_t(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
                        hudText(out, text, left43 + (320.0f - half) * sc, 110.0f * sc, gs * sc, *f, col, 0.0f, 1.0f, invalidCmdItem->textStyle);
                    }
                }
            }
            // Objectives screen (menu "objectiveinfo"; ownerdraws 97 list 0x4c0400 and 96 header 0x4bfdd0). Shown while +scores
            // is held (cgame 0xf791fc, set by 0x4a4d40, cleared by 0x4a4d20; both stamp the touch time 0xf79200 = cg.time); after
            // the release the alpha is (300 - elapsed) / 300 (0x4b0900 with 300 ms), nothing once elapsed >= 300 or without a touch.
            // Both menu items are LEFT / TOP aligned (0x440e60 code 1: x * sx, y * sy). Both ownerdraws test the bool dvar
            // cg_drawpaused (0x1040c4c, default 1) and draw nothing when it is 0. TODO(spec): the multi-byte (Asian) wrap path of 0x4bffb0 (cvar 0xc4d2f8).
            // MP scoreboard (docs/spec/mp-scoreboard.md, src/game/mpscoreboard.cpp): drawn while +scores is held (TAB / F4 in
            // default_mp.cfg) with a 100 ms fade after the release, and forced during intermission (pm_type 5, 0x4cbca0 ->
            // 0x4cb810), where it is the only thing drawn (below, at the end of the HUD).
            if (world && world->multiplayer() && !mpIntermissionView) drawMpScoreboard(out, w, h);
            // Following another client (pm_flags 0x400000, 0x4cba90): CGAME_FOLLOWING at y 40 and the target's name at y 65, scale 1/3,
            // white (the colour table entry 0x59d038 is 1 1 1 1), while the scoreboard is not shown and the killcam is not showing
            // (flag 0x151ad94, the one that also keeps the kill feed from growing, docs/spec/mp-hud.md). Each text call passes horizontal
            // code 7 (the window centre) and vertical code 1 (TOP); the row starts at -0.5 * its truncated width (docs/spec/screen-placement.md).
            if (world && world->multiplayer() && !mpSb.shown && !killcamRig.active) {
                // The host reads its own follow state; a network client the player state it was sent (the follow bit, the target's number).
                std::string followName;
                if (!netClient) {
                    const int fol = world->mpFollowing(world->mpLocalClient());
                    if (game::Entity* fe = fol >= 0 ? world->mpClientEntity(fol) : nullptr) followName = fe->obj->get("name").toString();
                } else if (const net::ClientSnapshot* fs = netClient->latest(); fs && netgame::RemoteView::following(*fs)) {
                    int ft = 0;
                    netgame::RemoteView::clientInfo(*fs, netgame::readPs(fs->ps).clientNum, followName, ft);
                }
                const bool te = !followName.empty();
                const float s3 = 1.0f / 3.0f, fs = s3 * place.sy;
                if (te) if (const assets::Font* f = font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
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
                        hudText(out, t, ui::roundTextOrigin(pl.x), ui::roundTextOrigin(pl.y), pl.w, *f, white, 0.0f, 1.0f, 3);
                    };
                    line(lab ? *lab : std::string("CGAME_FOLLOWING"), 40.0f);
                    line(followName, 65.0f);
                }
            }
            // MP chat lines (0x4c7760) and the message field (0x406d2d), docs/spec/mp-chat.md. Positions are the vec2 dvars
            // cg_hudChatPosition (5 150) and cg_hudSayPosition (5 126) in the 640x480 screen, text scale 0.2083.
            if (world && world->multiplayer()) {
                const float ts = 0.2083333f, fs = ts * float(h) / 480.0f;
                if (const assets::Font* f = font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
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
                    const bool historyPanel = chatField.open && cvarInt("iw2_chatHistory", 1) != 0;
                    const auto lines = historyPanel ? chatHistory.view() : chatBuffer.frame(cgNowMs(), cvarInt("cg_chatHeight", 8), cvarInt("cg_chatTime", 12000));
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
                        hudText(out, "Chat", left43 + (x0 + 4.0f) * sc, (y0 + 10.0f) * sc, gs, *f, grey, 0.0f, 1.0f, 3);
                    }
                    for (size_t i = 0; i < lines.size(); ++i) {
                        const auto& l = lines[i];
                        const float y = game::mpChatLineTop(cp[1], historyPanel ? int(lines.size() - 1 - i) : int(i)); // the panel lists oldest first
                        // Strip colour: the line's first ^N (0x4032e0: 8 g_TeamColor_Allies, 9 g_TeamColor_Axis), rgb x 0.25, alpha x 0.6.
                        static const float kTab[10][3] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0, 0, 1}, {0, 1, 1}, {1, 0, 1}, {1, 1, 1}, {0.5f, 0.5f, 1}, {1, 0.5f, 0.5f}};
                        const float* col = l.code >= 0 ? kTab[l.code] : kTab[7];
                        Quad2D bar{left43 + cp[0] * sc, y * sc, left43 + (cp[0] + textW(l.text) + 24.0f) * sc, (y + 10.0f) * sc};
                        bar.texture = materialTexture("hudcolorbar");
                        for (int k = 0; k < 3; ++k) bar.rgba[k] = uint8_t(std::clamp(col[k] * 0.25f, 0.0f, 1.0f) * 255.0f);
                        bar.rgba[3] = uint8_t(std::clamp(l.alpha * 0.6f, 0.0f, 1.0f) * 255.0f);
                        out.push_back(bar);
                        const uint8_t white[4] = {255, 255, 255, uint8_t(std::clamp(l.alpha, 0.0f, 1.0f) * 255.0f)};
                        hudText(out, l.text, left43 + cp[0] * sc, (y + 9.0f) * sc, gs, *f, white, 0.0f, 1.0f, 3);
                    }
                    if (historyPanel && chatHistory.scroll() > 0) { // a scrolled-back view is marked with the number of newer lines below
                        const uint8_t grey[4] = {200, 200, 200, 255};
                        const std::string mark = "(+" + std::to_string(chatHistory.scroll()) + ")";
                        hudText(out, mark, left43 + (cp[0] + 395.0f) * sc, (game::mpChatLineTop(cp[1], game::MpChatHistory::kVisible - 1) - 14.0f + 10.0f) * sc, gs, *f, grey, 0.0f, 1.0f, 3); // in the header, right
                    }
                    // The field: "<EXE_SAY>: " or "<EXE_SAYTEAM>: " and the text, below the history (docs/spec/mp-chat.md). TODO(spec): the label colour, the cursor.
                    if (chatField.open) {
                        const auto sp = vec2("cg_hudSayPosition", 5.0f, 126.0f);
                        const std::string* lab = loc.find(chatField.team ? "EXE_SAYTEAM" : "EXE_SAY");
                        const std::string label = (lab ? *lab : std::string(chatField.team ? "EXE_SAYTEAM" : "EXE_SAY")) + ": ";
                        const uint8_t white[4] = {255, 255, 255, 255};
                        const float fieldY = game::mpChatFieldBaseline(sp[1], ts); // 160 with the defaults, below the newest history line
                        hudText(out, label + chatField.text + "_", left43 + sp[0] * sc, fieldY * sc, gs, *f, white, 0.0f, 1.0f, 3);
                    }
                }
            }
            if (world && !world->multiplayer() && objListItem && objHeaderItem && menuEnv.getCvar("cg_drawpaused") != "0") {
                float objAlpha = 0.0f;
                if (hudFade.objectivesHeld) objAlpha = 1.0f;
                else if (hudFade.objectives != 0) {
                    const int64_t el = cgNowMs() - hudFade.objectives;
                    if (el < 300) objAlpha = el <= 0 ? 1.0f : float(300 - el) / 300.0f;
                }
                if (objAlpha > 0.0f) {
                    auto b8 = [](float v) { return uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
                    auto rnd = [](float v) { return std::nearbyint(v + 9.3e-10f); }; // fistp of (v + 2^-31), 0x591f20
                    const float sr = rnd(sc);
                    const auto fontFor = [&](float ts) -> const assets::Font* {
                        const float fs = ts * float(h) / 480.0f;
                        return font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont");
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
                                    q.texture = materialTexture(mat);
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
                                    hudText(out, ln, tx, rnd(((rowH - rh) * 0.5f + y) * sc), gs * sc, *f, col.data(), 0.0f, 1.0f, it.textStyle);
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
                            hudText(out, t ? *t : std::string("CGAME_MISSIONOBJECTIVES"), rnd(rx * sc), rnd(ry * sc),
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
            // Dead quote (ownerdraw CG_DEADQUOTE, 0x4aa2a0): after opendeadscreen the ui_deadquote dvar (a leading '@'
            // skipped, localized) fades in over hud_deathQuoteFadeTime ms (default 1000) of client time. 0x4cc6a0 wraps
            // it at spaces to the item width, centres each line on rect x + textalignx, line step text height + 5;
            // the glyph scale is textscale × 48 / font pixel height (gfx refexport +0x128, 0x1000bfa0). The item's
            // textstyle reaches the text draw (menu 0x4cec99 → 0x4c4070 → 0x4aa690 → 0x4aa2a0 → 0x4cc6a0 → 0x4c3790),
            // so ITEM_TEXTSTYLE_SHADOWED gets the renderer's shadow (see hudText). TODO(spec): [argument mapping not read] which ownerdraw
            // arguments carry textalignx/textaligny (from the menu's "point to center around" comments).
            if (world && deadQuoteItem && deadScreenMs && deadScreenMs < cgNowMs()) {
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
                const assets::Font* f = font(fontName);
                if (qv != world->cvars.end() && f) {
                    int fadeMs = 1000;
                    if (auto it = world->cvars.find("hud_deathQuoteFadeTime"); it != world->cvars.end()) fadeMs = std::atoi(it->second.c_str());
                    const int64_t since = cgNowMs() - deadScreenMs;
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
                        hudText(out, l, left43 + (qi.rect.x + qi.textAlignX) * sc, y * sc, gs * sc, *f, rgba, 0.5f, 1.0f, qi.textStyle);
                        y += step;
                    }
                }
            }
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
                    q.texture = materialTexture(reticle);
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
                hw.field = [&, vw](const char* k) { return killcamField(vw, k); };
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
            const float crossAlpha = 1.0f - (world ? scopeAlpha() : 0.0f);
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
                    q.texture = materialTexture(mat);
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
            // Grenade indicator (cgame 0x4be210, after the crosshair, only with pm_type < 4): for each grenade at rest (|trDelta|^2
            // <= 1) within range (src/game/grenadeindicator.h) a hud_grenadepointer box and a hud_grenadeicon box around the screen centre,
            // colour white with the pulsing alpha. Not under a scope overlay unless cg_hudGrenadeIconInScope (0).
            // The entity state's pos.trBase / pos.trDelta come from World::hudGrenades (a flying grenade keeps its launch / last bounce base,
            // a resting one has base = origin and delta 0). TODO(spec): [how the 0x793940 / 0x793944 scales are derived (0x440b70) is not traced] they are taken as
            // the uniform virtual-unit scale (height / 480) used elsewhere here.
            if (world && world->player() && (!(scopeAlpha() > 0) || std::atof(menuEnv.getCvar("cg_hudGrenadeIconInScope").c_str()) != 0.0) &&
                !(world->player()->obj->get("health").isNumber() && world->player()->obj->get("health").asInt() <= 0)) {
                const game::GrenadeIndicatorCfg gcfg;
                const std::array<float, 3> pOrigin{c.pos.x, c.pos.y, c.pos.z - hudViewHeight};
                const float ga = game::grenadeIndicatorAlpha(gcfg, cgNowMs());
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
                        q.texture = materialTexture(part.mat);
                        out.push_back(q);
                    }
                }
            }
            // Hit marker (option iw2_hitMarker, src/game/hitmarker.h), single player: drawn after the script elements and the scope
            // overlay; hidden with menus open, while paused and while the player is dead.
            if (world && world->player() && frontStack.empty() && menuEnv.getCvar("cl_paused") != "1" && hitMode != game::HitMarkerMode::Off &&
                !(world->player()->obj->get("health").isNumber() && world->player()->obj->get("health").asInt() <= 0)) {
                const game::HitMarkerLook look;
                if (const float ha = game::hitMarkerAlpha(cgNowMs(), world->playerHitMarkerMs(), look); ha > 0) {
                    Quad2D q{left43 + (320.0f + look.offset) * sc, (240.0f + look.offset) * sc, 0, 0};
                    q.x1 = q.x0 + look.size * sc;
                    q.y1 = q.y0 + look.size * sc;
                    const auto col = game::hitMarkerColor(hitMode, world->playerHitMarkerMs(), world->playerHitMarkerKillMs());
                    std::copy(col.begin(), col.end(), q.rgba);
                    q.rgba[3] = uint8_t(std::clamp(ha, 0.0f, 1.0f) * 255.0f + 0.5f);
                    q.texture = materialTexture("damage_feedback");
                    out.push_back(q);
                }
            }
            // Crosshair target names (cgame 0x4bf8b0, drawn when cl_paused is 0): the server's configstrings 0xb / 0xc (0x534aa0:
            // the target actor's name and weapon display name) as localized text at CENTER/CENTER alignment (0x440e60 mode 2):
            // line 1 at (+25, -2) in green (0 1 0 1), line 2 at (+25, +18) in white alpha 0.7, textscale 1/3, style 3
            // (shadowed), baseline at y, left aligned. The font is the generic branch of 0x4c38e0, inlined at 0x4bf913..0x4bf99b (scale = screen
            // height / 480 * textscale against ui_smallFont, ui_extraBigFont, ui_bigFont: the same thresholds as menuFont). TODO(spec): [fallback not read] the
            // \x15 localization fallback.
            if (world && !world->crosshairNameLine().empty()) {
                const float ts = 1.0f / 3.0f, fs = ts * float(h) / 480.0f;
                if (const assets::Font* f = font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
                    const float gs = ts * 48.0f / float(f->pixelHeight) * sc;
                    const float cx = float(w) * 0.5f + 25.0f * sc, cy = float(h) * 0.5f;
                    auto loca = [&](const std::string& k) { const std::string* t = loc.find(k); return t ? *t : k; };
                    const uint8_t green[4] = {0, 255, 0, 255}, white7[4] = {255, 255, 255, uint8_t(0.7f * 255.0f)};
                    hudText(out, loca(world->crosshairNameLine()), cx, cy - 2.0f * sc, gs, *f, green, 0.0f, 1.0f, 3);
                    if (!world->crosshairWeaponLine().empty())
                        hudText(out, loca(world->crosshairWeaponLine()), cx, cy + 18.0f * sc, gs, *f, white7, 0.0f, 1.0f, 3);
                }
            }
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
            const bool drawPausedOn = menuEnv.getCvar("cg_drawpaused") != "0";
            auto fadeAlpha = [&](int64_t touch, float dvarSeconds, int ticksMs) {
                if (!drawPausedOn) return 0.0f;
                if (dvarSeconds == 0.0f) return 1.0f;
                const int64_t now = cgNowMs(), el = now - touch;
                if (touch == 0 || el >= ticksMs) return 0.0f;
                const int64_t rem = ticksMs - el;
                return rem >= 700 ? 1.0f : float(rem) / 700.0f;
            };
            // MP registers hud_fade_ammodisplay / compass / offhand with 0 s (0x4c3430 in the MP executable): those never fade there.
            const bool mpHud = world && world->multiplayer();
            const float ammoFadeSec = game::hudFadeDefaultSeconds(game::HudFadeDvar::AmmoDisplay, mpHud);
            const float ammoAlpha = fadeAlpha(hudFade.ammo, ammoFadeSec, 3000) /* SP: hud_fade_ammodisplay default 3.0 (0x4a728a) */;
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
                    q.texture = materialTexture(ammoBackItem->background);
                    out.push_back(q);
                }
                if (ammoTextItem) {
                    const auto& r = ammoTextItem->rect;
                    const float ts = ammoTextItem->textScale;
                    const float fs = ts * float(h) / 480.0f; // font choice as for the cursor hint (same item defaults)
                    if (const assets::Font* f = font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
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
                            hudText(out, stock, x0 + (w0 - width(stock)) * 0.5f, y0, gs, *f, col2, 0.0f, 1.0f, st);
                        } else {
                            hudText(out, clip, x0, y0, gs, *f, col, 0.0f, 1.0f, st);
                            if (clipLow) {
                                const int64_t now = cgNowMs();
                                if (hudFade.flashStart > now || hudFade.flashStart + 800 < now) hudFade.flashStart = now;
                                const float saw = float(hudFade.flashStart - now + 800) * 0.00125f;
                                const uint8_t flash[4] = {uint8_t(0.89f * 255.0f), uint8_t(0.18f * 255.0f), uint8_t(0.01f * 255.0f),
                                                          uint8_t(std::clamp(std::min(saw, ammoAlpha), 0.0f, 1.0f) * 255.0f)};
                                hudText(out, clip, x0, y0, gs, *f, flash, 0.0f, 1.0f, st);
                            }
                            hudText(out, "|", x0 + (w0 - width("|")) * 0.5f - 5.0f * sc, y0, gs, *f, col2, 0.0f, 1.0f, st);
                            hudText(out, stock, x0 + w0, y0, gs, *f, col2, 1.0f, 1.0f, st);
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
                const float a = fadeAlpha(hudFade.weaponChange, ammoFadeSec, 1800);
                const float ts = weapNameItem->textScale, fs = ts * float(h) / 480.0f;
                if (a > 0.0f)
                    if (const assets::Font* f = font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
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
                        hudText(out, text, float(w) + (r.x + r.w - 28.0f) * sc - tw, float(h) + r.y * sc, gs, *f, col, 0.0f, 1.0f, weapNameItem->textStyle);
                    }
            }
            // Offhand items (menu "offhandinfo"; ownerdraws 100 / 101 icon, 102 / 103 ammo, 104 / 105 name for class 1 frag / 2 smoke,
            // 0x4b84f0 / 0x4b8850 / 0x4b8990): hidden in a vehicle (pm_flags 0x20000 without 0x80000), until the offhand touch
            // (0xf79a48) and when the player owns no weapon of the class; alpha = hud_fade_offhand (3 s, 0x10438cc). Icon = hudIcon of the
            // first owned weapon of the class with rounds (0x4dc6d0), item colour. Ammo = "%i" of the rounds of the class' weapons
            // (0x4b8690), red (0.89 0.18 0.01) at 0, else the item colour. Name = localized WEAPON_FRAGGRENADE / WEAPON_SMOKEGRENADE (table
            // 0x5a4d58). TODO(spec): [helpers not read] the [0xf708ec] < 4 test, 0x4dc740 (class owned without rounds is assumed), 0x4b8490, flash helper 0x4b8620.
            if (world && world->player() && !(world->playerPmFlags() & 0x20000 && !(world->playerPmFlags() & 0x80000))) {
                const float oa = fadeAlpha(hudFade.offhand, game::hudFadeDefaultSeconds(game::HudFadeDvar::Offhand, mpHud), 3000);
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
                                q.texture = materialTexture(icon);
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
                            if (const assets::Font* f = font(fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont")) {
                                const float gs = ts * 48.0f / float(f->pixelHeight) * sc;
                                hudText(out, text, float(w) + (om->rect.x + r.x) * sc, float(h) + (om->rect.y + r.y) * sc, gs, *f, col, 0.0f, 1.0f, it.textStyle);
                            }
                        }
            }
            // Firemode icon (ownerdraw 83, 0x4a8040): not in a vehicle; alpha = fade over a fixed 1800 ms (0x708) from the weapon
            // change time (0xf796e4); the material is the weapon's modeIcon (client weapon info +0x140; only weapons with a non-empty
            // modeIcon key draw one), item colour, rect from the item (RIGHT / BOTTOM aligned like the other weaponinfo items).
            if (fireModeItem && hwEquipped && !inVeh) {
                const std::string icon = hwDef ? hwField("modeIcon") : pweapon.field("modeIcon");
                const float a = fadeAlpha(hudFade.weaponChange, ammoFadeSec, 1800);
                if (!icon.empty() && a > 0.0f) {
                    const auto& r = fireModeItem->rect;
                    Quad2D q{float(w) + r.x * sc, float(h) + r.y * sc, 0, 0};
                    q.x1 = q.x0 + r.w * sc;
                    q.y1 = q.y0 + r.h * sc;
                    for (int k = 0; k < 4; ++k) q.rgba[k] = uint8_t(std::clamp(fireModeItem->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
                    q.rgba[3] = uint8_t(std::clamp(a, 0.0f, 1.0f) * 255.0f);
                    q.texture = materialTexture(icon);
                    out.push_back(q);
                }
            }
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
                const float oa = healthOverlay.frame(frac, cgNowMs(), hp);
                if (oa > 0.0f && !hudKillcam)
                    for (const auto& itp : lm->items)
                        if (itp->ownerDraw == 109 && !itp->background.empty()) {
                            Quad2D q{0, 0, float(w), float(h)}; // HORIZONTAL_ALIGN_FULLSCREEN / VERTICAL_ALIGN_FULLSCREEN
                            for (int k = 0; k < 3; ++k) q.rgba[k] = uint8_t(std::clamp(itp->foreColor[size_t(k)], 0.0f, 1.0f) * 255.0f);
                            q.rgba[3] = uint8_t(std::clamp(oa * itp->foreColor[3], 0.0f, 1.0f) * 255.0f);
                            q.texture = materialTexture(itp->background);
                            out.push_back(q);
                        }
            }
            if (const ui::Menu* hm = hudMenus.find("Health"); hm && world && world->player() && std::atof(menuEnv.getCvar("cg_drawHealth").c_str()) != 0.0) {
                const int64_t now = cgNowMs();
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
                const float fa = fadeAlpha(hudFade.health, 2.0f, 2000);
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
                            q.texture = materialTexture(mat);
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
            // Stance (menu "stance", ownerdraw 20, 0x4a81e0): alpha = fade of hud_fade_stance (default 1.7 s, 0x10438e4, ticks = dvar * 1000,
            // touch 0xf79a44); nothing while the alpha is 0, nor in a vehicle (pm_flags 0x20000 without 0x80000). The stance change
            // time (0xf796c8) is set to now when it lies in the future or the stance (pm_flags & 3) differs from the stored one
            // (0xf796c4). Icon: bit 0 stance_prone, else bit 1 stance_crouch, else stance_stand; then, for 1000 ms after the change,
            // the stance_flash overlay with the cg_hudStanceFlash colour (default white) and alpha (changeTime + 1000 - now) * 0.001 * 0.8
            // (0x591e30, 0x591f94) capped by the fade alpha. Rect: menu 90 -70 LEFT / BOTTOM + item 60x60.
            // TODO(spec): [scale constants not read] the cg_hudStanceHintPrints text lines (default 0, 0xf569c0), the position scale factors (0xf5bcc8, 0x591f30) and
            // the bool dvar 0x1040c4c checked in the fade.
            if (const ui::Menu* sm = hudMenus.find("stance"); sm && world) {
                const int64_t now = cgNowMs();
                const uint32_t st = world->playerPmFlags() & 3u;
                if (hudFade.stanceChange > now || hudFade.stanceState != st) hudFade.stanceChange = now;
                hudFade.stanceState = st;
                const float sa = fadeAlpha(hudFade.stance, 1.7f, 1700);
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
                        q.texture = materialTexture((st & 1u) ? "stance_prone" : (st & 2u) ? "stance_crouch" : "stance_stand");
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
                            f.texture = materialTexture("stance_flash");
                            out.push_back(f);
                        }
                    }
            }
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
                        q.texture = materialTexture(itp->background);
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
            // Compass (ownerdraw 85/84/86, exe 4a91f0 / 4a90b0 / 4a9310). LEFT/BOTTOM alignment is relative to the window
            // edges (0x440e60), like the ammo counter. The compass fade (0x4a90f3, 0x4a9375: hud_fade_compass default 8 s, touch
            // 0xf79a38, CG_FadeColor 0x4b0900 with a 700 ms span) is written into the item colour alpha; the touches are spawn
            // (0x4a6220), the console command → 0x4a6130 case 2 and the objective ring below.
            // Objective ring pulse touch (0x4a9775..0x4a97b8): while a pointer's ring is active (cg_hudObjectiveNumRings 10 > 0,
            // cg_hudObjectiveRingTime 10000 > 0, start >= 0, start + time > now) the compass is touched every frame.
            constexpr int ringNum = 10, ringTime = 10000;
            auto ringElapsed = [&](const game::Objective& ob) -> int64_t {
                if (!world || ob.state != 4 || ob.ringStartMs < 0 || ob.ringStartMs + ringTime <= cgNowMs()) return -1;
                return cgNowMs() - ob.ringStartMs;
            };
            if (world)
                for (const auto& ob : world->objectives())
                    if (ringElapsed(ob) >= 0 && ob.positions[0] != std::array<float, 3>{0, 0, 0}) hudFade.compass = cgNowMs();
            const float compassAlpha = fadeAlpha(hudFade.compass, game::hudFadeDefaultSeconds(game::HudFadeDvar::Compass, mpHud), 8000);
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
                        const float pyaw = std::atof(menuEnv.getCvar("cg_hudCompassSpringyPointers").c_str()) != 0.0 ? pointerSpring.update(int(cgNowMs()), cyaw) : cyaw;
                        const float ccx = bx + qw * 0.5f, ccy = by + qh * 0.5f, icon = (tanks ? 16.0f : 10.0f) * csize * sc;
                        auto place = [&](float px, float py, float& ix, float& iy) {
                            const float dx = px - c.pos.x, dy = py - c.pos.y;
                            const float th = wrap360(std::atan2(dy, dx) * 180.0f / float(M_PI) - pyaw) * 0.0174532925f;
                            const float rad = csize * compassRadius(std::sqrt(dx * dx + dy * dy)) * 43.75f * sc;
                            ix = ccx - icon * 0.5f - std::sin(th) * rad, iy = ccy - icon * 0.5f - std::cos(th) * rad;
                        };
                        const int tex = materialTexture(it.background);
                        const int64_t now = cgNowMs();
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
                                q.texture = !tanks && game::mpCompassPingBlinkOn(m.chatPingEndMs, now) ? materialTexture("objective_friendly_chat") : tex;
                                q.rotDeg = rot;
                                out.push_back(q);
                            }
                            if (pa >= 0.0f) {
                                Quad2D q{ix, iy, ix + icon, iy + icon};
                                std::memcpy(q.rgba, col, 4);
                                q.rgba[3] = uint8_t(std::clamp(pingA, 0.0f, 1.0f) * 255.0f);
                                q.texture = materialTexture("compassping_friendlyfiring");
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
                                q.texture = materialTexture("compassping_enemyfiring");
                                out.push_back(q);
                            }
                        continue;
                    }
                    if (it.ownerDraw != 86) {
                        if (it.background.empty()) continue;
                        Quad2D q{bx, by, bx + qw, by + qh};
                        std::memcpy(q.rgba, col, 4);
                        q.texture = materialTexture(it.background);
                        if (it.ownerDraw == 84) q.rotDeg = compassSpring.update(int(cgNowMs()), wrap360(cyaw - north)); // 0x4b09a0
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
                            q.texture = materialTexture(ob.icon.empty() ? std::string("objective") : ob.icon);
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
                                rq.texture = materialTexture(ob.icon.empty() ? std::string("objective_ring") : ob.icon);
                                out.push_back(rq);
                            }
                        }
                    }
                }
            }
            // The fade to black belongs to the cgame's 2D pass (CG_DrawActive 0x4bfaa4: 0x4bda70 after the HUD); the UI menus are drawn
            // after the cgame (the victory screen over the level-end fade), so with menus open it goes below them.
            bool fadeDrawn = false;
            auto drawScreenFade = [&] {
                screenFade.update(cgNowMs(), int64_t(SDL_GetTicks()));
                if (screenFade.alpha() > 0) {
                    Quad2D q{0, 0, float(w), float(h)};
                    q.rgba[0] = q.rgba[1] = q.rgba[2] = 0;
                    q.rgba[3] = uint8_t(std::min(screenFade.alpha(), 1.0f) * 255.0f + 0.5f);
                    out.push_back(q);
                }
                fadeDrawn = true;
            };
            // Intermission (pm_type 5): the cgame 2D pass draws only the forced scoreboard (0x4cbca0 -> 0x4cb810). The UI paints the
            // menus after it (0x414a37 -> 0x532540): a menu that survives the intermission ESC presses (a fullScreen one, see
            // MenuStack::intermissionEscape) lies over the scoreboard.
            if (world && world->multiplayer() && mpIntermissionView) {
                std::vector<Quad2D> board;
                drawMpScoreboard(board, w, h);
                game::intermission2D(out, front, scopeQuads, board);
                hudElemStart = 0;
            }
            if (!frontStack.empty()) {
                out.insert(out.end(), front.begin(), front.end());
                front.clear();
                drawScreenFade();
            }
            if (!frontStack.empty()) {
                // Menus on the stack (front end and script menus), items laid out relative to the menu rect in the 640x480 virtual
                // screen. Window style 1 (FILLED) draws backColor, 3 (SHADER) the background material, 6 (DVAR_SHADER) the material
                // named by the item's dvar; text items draw their (localized) text, the focused item in the menu's focusColor.
                // TODO(spec): [generic Item_Paint order not walked] item/menu alignment, draw order (the font is menuFont, exe 0x4c38e0).
                auto col8 = [](const ui::Color& c) { return std::array<uint8_t, 4>{uint8_t(std::clamp(c[0], 0.0f, 1.0f) * 255), uint8_t(std::clamp(c[1], 0.0f, 1.0f) * 255), uint8_t(std::clamp(c[2], 0.0f, 1.0f) * 255), uint8_t(std::clamp(c[3], 0.0f, 1.0f) * 255)}; };
                std::vector<const ui::Menu*> order;
                // No forced background: the menu "bg" is an ordinary menu that "main" opens and closes in its own onOpen / onClose
                // (docs/spec/ui.md "Background menu"), so in-game script menus draw over the world only.
                for (const ui::Menu* m : frontStack.menus()) order.push_back(m);
                for (const ui::Menu* mp : order) {
                    const ui::Menu& menu = *mp;
                    // HORIZONTAL_ALIGN_FULLSCREEN (4) menus span the whole window; the others the centred 4:3 area.
                    const bool full = menu.rect.horzAlign == 4;
                    const float xs = full ? float(w) / 640.0f : sc, x0 = full ? 0.0f : left43;
                    auto quad = [&](float rx, float ry, float rw, float rh, const std::array<uint8_t, 4>& c, const std::string& mat) {
                        Quad2D q{x0 + rx * xs, ry * sc, x0 + (rx + rw) * xs, (ry + rh) * sc};
                        std::memcpy(q.rgba, c.data(), 4);
                        q.texture = mat.empty() ? 0 : materialTexture(mat);
                        out.push_back(q);
                    };
                    // Window_Paint FILLED (MP 0x539f9c..0x53a081): with a background material that material is drawn in the back
                    // colour (the MP load screen "connect": $levelBriefing), else the back colour fills the rect.
                    if (menu.style == 1) quad(menu.rect.x, menu.rect.y, menu.rect.w, menu.rect.h, col8(menu.backColor), menu.background);
                    else if (menu.style == 3 && !menu.background.empty()) quad(menu.rect.x, menu.rect.y, menu.rect.w, menu.rect.h, col8(menu.foreColor), menu.background);
                    for (const auto& itp : menu.items) {
                        const ui::Item& it = *itp;
                        if (!frontStack.itemVisible(it)) continue;
                        const float ix = menu.rect.x + it.rect.x, iy = menu.rect.y + it.rect.y;
                        // Window_Paint FILLED (0x4c725c): with a background material the back colour's alpha fades (fadein / fadeout).
                        if (it.style == 1 && !it.background.empty()) frontStack.paintFade(menu, it, true);
                        if (it.style == 1 && !frontStack.itemVisible(it)) continue; // the fade-out just ended
                        // An item rect with HORIZONTAL_ALIGN_FULLSCREEN (4) spans the whole window like such a menu (victoryscreen, briefing bars).
                        auto itemQuad = [&](float rx, float ry, float rw, float rh, const std::array<uint8_t, 4>& c, const std::string& mat) {
                            if (it.rect.horzAlign != 4 || full) return quad(rx, ry, rw, rh, c, mat);
                            const float fx = float(w) / 640.0f, lx = rx - menu.rect.x; // the item's own x, in full-width units
                            Quad2D q{lx * fx, ry * sc, (lx + rw) * fx, (ry + rh) * sc};
                            std::memcpy(q.rgba, c.data(), 4);
                            q.texture = mat.empty() ? 0 : materialTexture(mat);
                            out.push_back(q);
                        };
                        if (it.style == 1) itemQuad(ix, iy, it.rect.w, it.rect.h, col8(frontStack.backColor(it)), "");
                        else if (it.style == 3 || it.style == 6) {
                            std::string mat = it.background;
                            if (it.style == 6 || (mat.empty() && !it.dvar.empty())) mat = menuEnv.getCvar(it.dvar);
                            if (!mat.empty()) itemQuad(ix, iy, it.rect.w, it.rect.h, col8(frontStack.foreColor(it)), mat);
                        }
                        for (const ui::BorderBar& b : ui::borderBars(it.border, ix, iy, it.rect.w, it.rect.h, it.borderSize))
                            itemQuad(b.x, b.y, b.w, b.h, col8(frontStack.borderColor(it)), "");
                        if (it.type == 6) { // LISTBOX paint, exe 0x4ce280 (vertical, text columns)
                            const assets::Font* lf = menuFont(it.textScale, it.textFont);
                            const auto white = std::array<uint8_t, 4>{255, 255, 255, 255};
                            const float xa = ix + it.rect.w - 17.0f;
                            quad(xa, iy + 1.0f, 16.0f, 16.0f, white, "ui/assets/scrollbar_arrow_up_a.tga");
                            quad(xa, iy + 16.0f, 16.0f, it.rect.h - 31.0f, white, "ui/assets/scrollbar.tga");
                            quad(xa, iy + it.rect.h - 16.0f, 16.0f, 16.0f, white, "ui/assets/scrollbar_arrow_dwn_a.tga");
                            quad(xa, std::min(frontStack.listThumbY(menu, it), iy + it.rect.h - 17.0f), 16.0f, 16.0f, white, "ui/assets/scrollbar_thumb.tga");
                            const auto lay = frontStack.listLayout(it);
                            const int cursor = frontStack.listState(it).cursor;
                            const int total = menuEnv.feederCount ? menuEnv.feederCount(it.feeder) : 0;
                            for (int r = 0; r < lay.rows && lay.first + r < total; ++r) {
                                const float rowTop = iy + 1.0f + float(r) * it.elementHeight;
                                if (lay.first + r == cursor)
                                    quad(ix + 3.0f, rowTop + 2.0f, it.rect.w - 16.0f - 4.0f, it.elementHeight, col8(it.outlineColor), "white");
                                if (!lf) continue;
                                const float lgs = it.textScale * 48.0f / float(lf->pixelHeight);
                                auto lc = col8(it.foreColor);
                                const size_t ncol = std::max<size_t>(1, it.columns.size());
                                for (size_t ci = 0; ci < ncol; ++ci) {
                                    std::string cell = menuEnv.feederText(it.feeder, lay.first + r, int(ci));
                                    const int maxc = it.columns.empty() ? 0 : it.columns[ci].maxChars;
                                    if (maxc > 0 && cell.size() > size_t(maxc)) cell.resize(size_t(maxc));
                                    const float cx = ix + 1.0f + (it.columns.empty() ? 0.0f : it.columns[ci].pos) + 4.0f;
                                    if (!cell.empty() && !(ci < it.columns.size() && it.columns[ci].hidden))
                                        hudText(out, cell, x0 + cx * xs, (rowTop + it.elementHeight) * sc, lgs * sc, *lf, lc.data(), 0.0f, 1.0f, it.textStyle);
                                }
                            }
                            continue;
                        }
                        // UI_SAVEGAME_SHOT (258, 0x4c3c00): the material named by the selected entry's image (+8 = header +0x320,
                        // script default "$default"); no selection, an empty name or a material that does not load -> "unknownsave".
                        // Drawn over the item rect (0x4d4790). TODO(spec): the colour argument of the ownerdraw call (item fore colour here).
                        // UI_STARTMAPCINEMATIC (255) on the create-server screen: the selected map's load screen image (arena entry +8,
                        // "loadscreen_<map>"). TODO(spec): the ownerdraw's cinematic path; only the still image is drawn.
                        if (it.ownerDraw == ui::kOwnerDrawNetMapCinematic && mpFrontEnd) { // the selected server's map (MP UI_NETMAPCINEMATIC)
                            const net::LanServer* srv = lanBrowser.rowServer(lanBrowser.selected);
                            const std::string mat = srv && !srv->map().empty() ? "loadscreen_" + srv->map() : std::string();
                            if (!mat.empty() && vfs.exists("materials/" + mat)) quad(ix, iy, it.rect.w, it.rect.h, std::array<uint8_t, 4>{255, 255, 255, 255}, mat);
                            continue;
                        }
                        if (it.ownerDraw == ui::MpServerSetup::kOwnerDrawStartMapCinematic && mpMenus()) { // create server; the vote menus draw it across the screen
                            const std::string mat = mpSetup.loadScreenOfCurrent(menuEnv.getCvar);
                            if (!mat.empty() && vfs.exists("materials/" + mat)) quad(ix, iy, it.rect.w, it.rect.h, std::array<uint8_t, 4>{255, 255, 255, 255}, mat);
                            continue;
                        }
                        if (it.ownerDraw == 258) {
                            std::string mat = "unknownsave";
                            if (saveSel >= 0 && size_t(saveSel) < saveRows.size() && !saveRows[size_t(saveSel)].info.image.empty() &&
                                (vfs.exists("materials/" + saveRows[size_t(saveSel)].info.image)))
                                mat = saveRows[size_t(saveSel)].info.image;
                            quad(ix, iy, it.rect.w, it.rect.h, col8(it.foreColor), mat);
                            continue;
                        }
                        // UI_SAVEGAMENAME (262) shows UI state +0x31e, a textsavegame item UI state +0x41e (0x4c6050 fills both).
                        // TODO(spec): [handlers not read] the ownerdraw / textsavegame draw handlers are not decoded; drawn with the item's text settings.
                        const bool saveText = it.ownerDraw == 262 || it.textSaveGame;
                        if (saveText && (it.ownerDraw == 262 ? saveSelName : saveDetail).empty()) continue;
                        // Item_Text_Paint (0x4ccf60): an item without text shows its dvar's value (0x2c0 -> 0x4314b0), localized when it
                        // starts with '@' (0x4c6a20); e.g. victoryscreen's "quote" (dvar ui_victoryquote).
                        const bool dvarText = !saveText && it.text.empty() && !it.dvar.empty() && it.type != 4 && it.type != 9 && it.type != 16 && it.type != 11 &&
                                              it.type != 12 && it.type != 13 && it.type != 14 && it.type != 17;
                        const std::string ownerText = it.type == 0 && it.ownerDraw && mpMenus() ? menuEnv.ownerDrawText(it.ownerDraw) : std::string();
                        if (!saveText && !dvarText && ownerText.empty() && it.text.empty() && it.type != 4 && it.type != 9 && it.type != 16 && it.type != 11 && it.type != 12 && it.type != 13 && it.type != 14 && it.type != 17) continue;
                        const std::string dv = dvarText ? menuEnv.getCvar(it.dvar) : std::string();
                        const std::string text = saveText ? (it.ownerDraw == 262 ? saveSelName : saveDetail)
                                                 : !ownerText.empty() ? (it.text.empty() ? std::string() : menuLocalized(it.text) + " ") + menuLocalized(ownerText)
                                                 : dvarText ? (!dv.empty() && dv[0] == '@' ? menuLocalized(dv) : dv) : menuLocalized(it.text);
                        if (dvarText && text.empty()) continue;
                        frontStack.paintFade(menu, it, false); // text fade on the fore colour (0x4cd025 -> 0x4cc450)
                        const float ts = it.textScale;
                        const assets::Font* f = menuFont(ts, it.textFont);
                        if (!f) continue;
                        const float gs = ts * 48.0f / float(f->pixelHeight);
                        auto c = col8(&it == frontStack.focus() ? menu.focusColor : frontStack.foreColor(it));
                        if (it.type == 14 && &it == frontStack.focus()) {
                            c = col8(ui::focusPulseColor(menu.focusColor, &it == frontStack.captureItem(), SDL_GetTicks()));
                        }
                        const float ax = it.textAlign == 1 || it.textAlign == 3 ? 0.5f : it.textAlign == 2 ? 1.0f : 0.0f;
                        if (it.autoWrapped) {
                            // exe 0x4cc950 (item flag 0x800000, keyword "autowrapped"): the text is broken at spaces, tabs and LF so that
                            // each line fits the item rect width; each line is drawn by textalign one line height + 5 lower than the
                            // previous. TODO(spec): [0x4c3790 result is in screen units, conversion unread] the exact break rule and line step of 0x4cc950 (taken from the dead quote's 0x4cc6a0).
                            auto width = [&](const std::string& str) {
                                float wd = 0;
                                for (unsigned char ch : str)
                                    if (const auto* g = f->find(ch)) wd += float(g->dx) * gs;
                                return wd;
                            };
                            std::vector<std::string> lines;
                            std::string line, word;
                            auto flushWord = [&] {
                                if (!line.empty() && width(line + " " + word) > it.rect.w) { lines.push_back(line); line.clear(); }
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
                            float ly = iy + it.textAlignY;
                            for (const auto& l : lines) {
                                hudText(out, l, x0 + (ix + it.textAlignX) * xs, ly * sc, gs * sc, *f, c.data(), ax, 1.0f, it.textStyle);
                                ly += float(int(ts * 48.0f) + 5);
                            }
                        } else if (it.wrapped) {
                            // exe 0x4ccc70 (item flag 0x400000, keyword "wrapped"): split only at CR (0xd), each line drawn by textalign; the
                            // next line starts one line height + 5 lower. TODO(spec): [0x4c3790 result is in screen units, conversion unread] exact line step (the exe adds 5 to the result of 0x4c3790).
                            float ly = iy + it.textAlignY;
                            size_t pos = 0;
                            while (true) {
                                const size_t e = text.find('\r', pos);
                                hudText(out, text.substr(pos, e == std::string::npos ? e : e - pos), x0 + (ix + it.textAlignX) * xs, ly * sc, gs * sc, *f, c.data(), ax, 1.0f, it.textStyle);
                                if (e == std::string::npos) break;
                                pos = e + 1;
                                ly += ts * 48.0f + 5.0f;
                            }
                        } else
                        hudText(out, text, x0 + (ix + it.textAlignX) * xs, (iy + it.textAlignY) * sc, gs * sc, *f, c.data(), ax, 1.0f, it.textStyle);
                        if (it.type == 4 || it.type == 9 || it.type == 16) { // edit field value (exe 0x4cd0e0, the item window is painted above); colour codes: hudText
                            const std::string val = menuEnv.getCvar(it.dvar);
                            const int off = frontStack.editItem() == &it ? frontStack.editOffset() : 0;
                            std::string shown = off < int(val.size()) ? val.substr(size_t(off)) : std::string();
                            if (it.maxPaintChars > 0 && shown.size() > size_t(it.maxPaintChars)) shown.resize(size_t(it.maxPaintChars));
                            const float vx = frontStack.valueTextX(menu, it);
                            auto widthOf = [&](const std::string& str) {
                                float wd = 0;
                                for (size_t k = 0; k < str.size(); ++k) { // "^N" colour codes take no width (renderer 0x100329a0)
                                    if (str[k] == '^' && k + 1 < str.size() && str[k + 1] >= '0' && str[k + 1] <= '9') { ++k; continue; }
                                    if (const auto* g = f->find((unsigned char)str[k])) wd += float(g->dx) * gs;
                                }
                                return wd;
                            };
                            const auto vc = &it == frontStack.focus() ? col8(ui::focusPulseColor(menu.focusColor, false, SDL_GetTicks())) : c;
                            hudText(front, shown, x0 + vx * xs, (iy + it.textAlignY) * sc, gs * sc, *f, vc.data(), 0.0f, 1.0f, it.textStyle);
                            if (frontStack.editItem() == &it) { // cursor glyph: '_' overstrike, '|' insert (drawn over the character)
                                const int rel = std::clamp(frontStack.editCursor() - off, 0, int(shown.size()));
                                hudText(front, frontStack.editOverstrike() ? "_" : "|", x0 + (vx + widthOf(shown.substr(0, size_t(rel)))) * xs,
                                        (iy + it.textAlignY) * sc, gs * sc, *f, c.data(), 0.0f, 1.0f, it.textStyle);
                            }
                        }
                        if (it.type == 14) { // key names (exe 0x4cd980): "k1 KEY_OR k2", KEY_UNBOUND; x after the text + 8 (0x592010)
                            const std::string label = ui::keyBindingLabel(input.keysFor(it.dvar), [&](const std::string& k) { return loc.find(k); });
                            hudText(front, label, x0 + frontStack.valueTextX(menu, it) * xs, (iy + it.textAlignY) * sc, gs * sc, *f, c.data(), 0.0f, 1.0f, it.textStyle);
                        }
                        if (it.type == 11 || it.type == 12 || it.type == 13 || it.type == 17) { // value text, exe 0x4cd3a0 / 0x4cd570: same font, colour and baseline
                            const std::string label = frontStack.valueLabel(it);
                            if (!label.empty())
                                hudText(front, menuLocalized(label), x0 + frontStack.valueTextX(menu, it) * xs,
                                        (iy + it.textAlignY) * sc, gs * sc, *f, c.data(), 0.0f, 1.0f, it.textStyle);
                        }
                    }
                    // Sliders: track ui/assets/slider2 (96x16) and thumb ui/assets/sliderbutt_1 (10x20), exe 0x4cdd20..0x4cded0.
                    for (const auto& itp : menu.items) {
                        const ui::Item& it = *itp;
                        if (it.type != 10 || !it.hasRange || !frontStack.itemVisible(it)) continue;
                        const float tx = frontStack.sliderTrackX(menu, it), ty = menu.rect.y + it.rect.y;
                        const auto white = std::array<uint8_t, 4>{255, 255, 255, 255};
                        quad(tx, ty, ui::MenuStack::kSliderTrackWidth, 16.0f, white, "ui/assets/slider2.tga");
                        quad(tx + 6.0f + frontStack.sliderFraction(it) * 84.0f - 5.0f, ty - 2.0f, 10.0f, 20.0f, white, "ui/assets/sliderbutt_1");
                    }
                    // MP load screen text (0x5390c0, docs/spec/mp-ui.md "Load screen"): the gametype's display string and the map's long
                    // name, centred at x 320, scale 0.5, white, text style 6, over the connect menu.
                    if (menu.name == "connect" && mpLoadText) {
                        const auto white = std::array<uint8_t, 4>{255, 255, 255, 255};
                        if (const assets::Font* f = menuFont(ui::kMpLoadScreenTextScale, 0)) {
                            const float gs = ui::kMpLoadScreenTextScale * 48.0f / float(f->pixelHeight) * sc;
                            hudText(front, menuLocalized(mpLoadText->gametype), left43 + 320.0f * sc, ui::kMpLoadScreenGametypeY * sc, gs, *f, white.data(), 0.5f, 1.0f, 6);
                            hudText(front, mpLoadText->map, left43 + 320.0f * sc, ui::kMpLoadScreenMapY * sc, gs, *f, white.data(), 0.5f, 1.0f, 6);
                        }
                    }
                }
                if (!menuBypassesInput()) {   // the cursor (none while a keyboard-only menu leaves the mouse to the game)
                    Quad2D q{left43 + (menuMx - 8.0f) * sc, (menuMy - 8.0f) * sc, left43 + (menuMx + 8.0f) * sc, (menuMy + 8.0f) * sc};
                    std::memset(q.rgba, 255, 4);
                    q.texture = materialTexture("ui/assets/3_cursor3");
                    front.push_back(q);
                }
            }
            if (const char* key = std::getenv("IW2_HUD_TEXT")) { // debug: show a localized string
                const std::string* t = loc.find(key);
                const uint8_t yellow[4] = {255, 230, 120, 255};
                if (const assets::Font* f = font("bigfont")) hudText(out, t ? *t : key, float(w) * 0.5f, 80 * sc, 0.8f * sc, *f, yellow, 0.5f, 0);
            }
            // Draw order of CG_DrawActive (0x4bfa70): damage icons, crosshair + scope overlay (0x4bd760 -> 0x4bcdd0), then the hud
            // elements of both layers (0x4c3030), the HUD menus, the subtitles and the rest: the overlay lies below all of them.
            game::insertBelow(out, hudElemStart, scopeQuads);
            out.insert(out.end(), front.begin(), front.end());
            // Without menus the fade to black is drawn last, over the HUD (CG_DrawActive 0x4bfaa4: 0x4bda70 after the 2D elements).
            if (!fadeDrawn) drawScreenFade();
            if (showFpsOn())
                if (const assets::Font* f = font("normalFont")) {
                    const float fpsSc = float(h) / 480.0f;
                    const uint8_t yellow[4] = {255, 255, 0, 255};
                    hudText(out, std::to_string(fpsShown) + " FPS", float(w) - 8.0f * fpsSc, 20.0f * fpsSc, 0.3f * 48.0f / float(f->pixelHeight) * fpsSc, *f, yellow, 1.0f, 1.0f, 3);
                }
            // The version in the bottom right corner of the main menu (openiw2 addition, src/ui/appversion.h), outside a level.
            if (!world && std::any_of(frontStack.menus().begin(), frontStack.menus().end(), [](const ui::Menu* m) { return m->name == "main"; }))
                if (const assets::Font* f = font("normalFont")) {
                    const float vSc = float(h) / 480.0f;
                    const uint8_t grey[4] = {200, 200, 200, 160};
                    hudText(out, ui::versionLabel(IW2_VERSION), float(w) - 8.0f * vSc, float(h) - 6.0f * vSc, 0.22f * 48.0f / float(f->pixelHeight) * vSc,
                            *f, grey, 1.0f, 1.0f, 0);
                }
            (void)c;
            return out;
        };
        Camera cam = scene.start;
        if (pos) cam.pos = *pos;
        if (yaw) cam.yaw = *yaw;
        if (pitch) cam.pitch = *pitch;

