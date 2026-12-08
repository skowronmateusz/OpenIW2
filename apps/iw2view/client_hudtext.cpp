// iw2view client: HUD helpers: HUD menu items, text drawing, the multiplayer scoreboard, screenshots.
#include "client_state.h"

namespace iw2view {

// Scope overlay (cgame 0x4bc8a0): the weapon has an adsOverlayShader or adsOverlayReticle and the aim fraction
// is not 0; alpha = (fraction − (1 − adsZoomInFrac)) / adsZoomInFrac while zooming in (adsZoomOutFrac while
// zooming out), shown above 0.01 and capped at 1.
float scopeAlpha(ClientState& ctx) {
    auto& pweapon = ctx.items.pweapon;
    auto& killcamRig = ctx.items.killcamRig;
    if (killcamRig.active) return killcamScopeAlpha(ctx); // the killcam: the followed weapon's overlay at its recorded aim
    if (!pweapon.equipped() && !pweapon.binocularsUp()) return 0;
    const std::string shader = pweapon.field("adsOverlayShader"), reticle = pweapon.field("adsOverlayReticle");
    if (shader.empty() && (reticle.empty() || reticle == "none")) return 0;
    return game::scopeOverlayAlpha(true, pweapon.adsFrac(), pweapon.number(pweapon.adsZoomingIn() ? "adsZoomInFrac" : "adsZoomOutFrac"));
}

void hudText(ClientState& ctx, std::vector<Quad2D>& out, const std::string& text, float x, float y, float scale, const assets::Font& f,
                           const uint8_t rgba[4], float alignX, float alignY, int style) {
    auto& world = ctx.setup.world;
    // alignX/alignY: 0 = left/top, 0.5 = centre, 1 = right/bottom of the text box at (x, y).
    // style: the menu item's textstyle (itemDef +0x290, parsed at exe 0x4d2370), which the exe passes unchanged
    // as the last argument of the renderer's text command (0x4c3790 → refexport 0x1000c070, cmd 0x15 +0x1c).
    // The renderer (0x100329a0) draws, for ITEM_TEXTSTYLE_SHADOWED (3) / ITEM_TEXTSTYLE_SHADOWEDMORE (6),
    // each glyph first 1 / 2 screen pixels right and down (0x10032b3d) in black with the text colour's alpha
    // (colour & 0xff000000, 0x100329d7; colour codes do not change it, 0x10032c51), then the glyph itself.
    // It tests no other style.
    const float shadow = style == 3 ? 1.0f : style == 6 ? 2.0f : 0.0f;
    const int tex = materialTexture(ctx, f.material);
    std::vector<std::string> lines(1);
    for (char c : text) {
        if (c == '\n') lines.emplace_back();
        else lines.back() += c;
    }
    const float lineH = float(f.pixelHeight) * scale;
    float ty = y - alignY * lineH * float(lines.size());
    // Colour codes (renderer 0x100329a0, table 0x10197f9c): "^" + digit 0..9 is not drawn and takes no width; 0..6 select black, red, green,
    // yellow, blue, cyan, magenta (the base alpha is kept), 7 restores the item colour. TODO(spec): [run-time values unknown] 8 and 9 read two dwords set at run time
    // (0x1070c4c4 / 0x1070c4c0, zero in the file); here they keep the current colour.
    static const uint8_t kCodes[7][3] = {{0, 0, 0}, {255, 0, 0}, {0, 255, 0}, {255, 255, 0}, {0, 0, 255}, {0, 255, 255}, {255, 0, 255}};
    auto isCode = [](const std::string& l, size_t i) { return l[i] == '^' && i + 1 < l.size() && l[i + 1] >= '0' && l[i + 1] <= '9'; };
    for (const auto& line : lines) {
        float width = 0;
        for (size_t i = 0; i < line.size(); ++i) {
            if (isCode(line, i)) { ++i; continue; }
            if (const auto* g = f.find((unsigned char)line[i])) width += float(g->dx) * scale;
        }
        float pen = x - alignX * width;
        uint8_t cur[4];
        std::memcpy(cur, rgba, 4);
        for (size_t ci = 0; ci < line.size(); ++ci) {
            if (isCode(line, ci)) {
                const int n = line[ci + 1] - '0';
                if (n == 7) std::memcpy(cur, rgba, 4);
                else if (n < 7) std::memcpy(cur, kCodes[n], 3);
                // MP: the client hands the renderer g_TeamColor_Allies / g_TeamColor_Axis for 8 / 9 (0x403441, defaults
                // 0.5 0.5 1 and 1 0.5 0.5; docs/spec/mp-chat.md).
                else if (world && world->multiplayer()) {
                    static const uint8_t kTeam[2][3] = {{128, 128, 255}, {255, 128, 128}};
                    std::memcpy(cur, kTeam[n - 8], 3);
                }
                ++ci;
                continue;
            }
            const unsigned char c = (unsigned char)line[ci];
            const auto* g = f.find(c);
            if (!g) continue;
            if (g->width && g->height) {
                Quad2D q{pen + float(g->x0) * scale, ty + lineH + float(g->y0) * scale, 0, 0, g->s0, g->t0, g->s1, g->t1};
                q.x1 = q.x0 + float(g->width) * scale;
                q.y1 = q.y0 + float(g->height) * scale;
                std::memcpy(q.rgba, cur, 4);
                q.texture = tex;
                if (shadow > 0) {
                    Quad2D s = q;
                    s.x0 += shadow, s.x1 += shadow, s.y0 += shadow, s.y1 += shadow;
                    s.rgba[0] = s.rgba[1] = s.rgba[2] = 0;
                    out.push_back(s);
                }
                out.push_back(q);
            }
            pen += float(g->dx) * scale;
        }
        ty += lineH;
    }
}

// Menu item text: localized string; the font and scale follow menuFont below (exe 0x4c38e0).
std::string menuLocalized(ClientState& ctx, const std::string& raw) {
    auto& loc = ctx.items.loc;
    std::string key = raw;
    if (!key.empty() && key[0] == '@') key.erase(0, 1);
    const std::string* t = loc.find(key);
    return t ? *t : key;
}

const assets::Font * menuFont(ClientState& ctx, float ts, int textFont) {
    auto& menuScreenH = ctx.hud.menuScreenH;
    if (textFont == 2) return font(ctx, "bigFont");
    if (textFont == 3) return font(ctx, "smallFont");
    if (textFont == 5) return font(ctx, "consoleFont");
    const float s = ts * menuScreenH / 480.0f;
    if (s <= 0.25f) return font(ctx, "smallFont");
    if (textFont == 4) return font(ctx, s < 0.55f ? "normalFont" : "boldFont");
    return font(ctx, s >= 0.55f ? "extraBigFont" : s < 0.4f ? "normalFont" : "bigFont");
}

// The scoreboard's scroll keys (0x4c6b30, called by the key event handler before the binding while a level runs):
// true when the key press was taken.
bool mpScoreboardScroll(ClientState& ctx, const std::string& key) {
    auto& mpSb = ctx.setup.mpSb;
    auto& world = ctx.setup.world;
    auto& frontStack = *ctx.frontend.frontStack;
    if (!world || !world->multiplayer() || !frontStack.empty()) return false;
    return game::mpScoreboardScrollKey(game::ClientInput::keyNumber(key), true, mpSb.shown, mpSb.moreBelow, mpSb.rows,
                                       std::clamp(cvarInt(ctx, "cg_scoreboardScrollStep", 3), 1, 8), mpSb.scroll);
}

// MP scoreboard (0x4dabf0): layout from src/game/mpscoreboard.cpp, drawn on the 640x480 screen of the 4:3 area.
void drawMpScoreboard(ClientState& ctx, std::vector<Quad2D>& out, uint32_t w, uint32_t h) {
    auto& netClient = ctx.opt.netClient;
    auto& vfs = ctx.session.vfs;
    auto& hudFade = ctx.setup.hudFade;
    auto& mpSb = ctx.setup.mpSb;
    auto& mpIntermissionView = ctx.setup.mpIntermissionView;
    auto& worldGeneration = ctx.setup.worldGeneration;
    auto& world = ctx.setup.world;
    auto& loc = ctx.items.loc;
    auto& menuEnv = ctx.console.menuEnv;
    if (!world || !world->multiplayer() || menuEnv.getCvar("cl_paused") == "1") return;
    const int64_t nowMs = cgNowMs(ctx);
    const bool held = hudFade.objectivesHeld || mpIntermissionView;
    if (held && !mpSb.shown) mpSb.scroll = 0;
    if (!held && mpSb.shown) mpSb.hiddenAt = nowMs;
    mpSb.shown = held;
    float alpha = 1.0f;
    if (!held) {
        const int64_t el = nowMs - mpSb.hiddenAt;
        if (el < 0 || el >= 100) return;
        alpha = float(100 - el) / 100.0f;
    }
    // A new level starts a new scoreboard: no list and no request time of the previous map.
    bool newLevel = false;
    if (netClient && mpSb.request.due(nowMs, worldGeneration, &newLevel)) netClient->addReliableCommand("score");
    if (newLevel) mpSb.netScores.clear();
    const float sc = float(h) / 480.0f, left43 = (float(w) - 640.0f * sc) * 0.5f;
    auto pickFont = [&](float s) { const float fs = s * float(h) / 480.0f; return font(ctx, fs <= 0.25f ? "smallFont" : fs >= 0.55f ? "extraBigFont" : fs < 0.4f ? "normalFont" : "bigFont"); };
    auto tw = [&](const std::string& t, float s) {
        const assets::Font* f = pickFont(s);
        if (!f) return 0.0f;
        float x = 0;
        for (size_t i = 0; i < t.size(); ++i) {
            if (t[i] == '^' && i + 1 < t.size() && t[i + 1] >= '0' && t[i + 1] <= '9') { ++i; continue; }
            if (const auto* g = f->find((unsigned char)t[i])) x += float(g->dx) * s * 48.0f / float(f->pixelHeight);
        }
        return std::nearbyint(x);
    };
    auto locKey = [&](const std::string& k) { const std::string* t = loc.find(k); return t ? *t : k; };
    const auto& mps = world->mpState();
    // Listen server: the scores this server would send; network game: the last "b" command.
    const std::string cmd = netClient ? mpSb.netScores : world->mpScoresCommand();
    // Network game: the score lines carry the server's client numbers; names and teams come from the snapshot's
    // client states (every client, also one whose entity is not in the snapshot), not from the remote world's slots.
    const net::ClientSnapshot* sbSnap = netClient ? netClient->latest() : nullptr;
    const auto teamOf = [&](int cl) {
        std::string n;
        int t = 0;
        if (sbSnap && netgame::RemoteView::clientInfo(*sbSnap, cl, n, t)) return t;
        game::Entity* e = world->mpClientEntity(netClient ? netgame::RemoteView::worldSlot(cl, netClient->clientNum) : cl);
        return e ? world->mpTeamOf(e) : 0;
    };
    const game::MpScoreData data = game::mpParseScores(cmd.size() > 2 ? cmd.substr(2) : std::string(), teamOf);
    game::MpScoreboardInput in;
    in.data = &data;
    in.localClient = netClient ? netClient->clientNum : world->mpLocalClient();
    in.alpha = alpha;
    in.nameOf = [&](int cl) {
        std::string n;
        int t = 0;
        if (sbSnap && netgame::RemoteView::clientInfo(*sbSnap, cl, n, t)) return n;
        game::Entity* e = world->mpClientEntity(netClient ? netgame::RemoteView::worldSlot(cl, netClient->clientNum) : cl);
        return e ? e->obj->get("name").toString() : std::string();
    };
    in.clientValid = [&](int cl) { return netClient || (cl >= 0 && size_t(cl) < mps.clients.size() && mps.clients[size_t(cl)].state != game::MpClientState::Free); };
    in.localize = [&](const std::string& k) {
        std::string key = k;
        if (key.size() > 1 && key[0] == '@') key = key.substr(1);
        const std::string* t = loc.find(key);
        return t ? *t : k;
    };
    in.textWidth = tw;
    // The font's pixel height (0x68a318) times the normalised scale (0x68a310), truncated (0x57f114): docs/spec/screen-placement.md.
    in.textHeight = [&](float s) {
        const assets::Font* f = pickFont(s);
        return float(ui::textHeightPx(f ? f->pixelHeight : 48, s));
    };
    in.statusIconMaterial = [&](int i) { if (netClient) return netgame::RemoteView::statusIconMaterial(netClient->configstrings, i); return i >= 1 && size_t(i) <= mps.statusIcons.size() ? mps.statusIcons[size_t(i) - 1] : std::string(); };
    // Network game: the server info's g_gametype (configstring 0), as the load screen reads it.
    const std::string gt = netClient ? net::infoValueForKey(netClient->configstrings[0], "g_gametype") : menuEnv.getCvar("g_gametype");
    std::string gtName = gt;
    if (const auto txt = vfs.read("maps/mp/gametypes/" + gt + ".txt")) {
        std::istringstream gin(std::string(txt->begin(), txt->end()));
        std::string tok;
        if (gin >> tok) gtName = tok;
        if (gtName.size() >= 2 && gtName.front() == '"' && gtName.back() == '"') gtName = gtName.substr(1, gtName.size() - 2);
    }
    in.gametypeName = locKey(gtName);
    // The map's long name from the arena files, else the map name itself (0x532cd0; docs/spec/mp-ui.md): the same lookup as the
    // server browser and the load screen.
    in.mapName = browserText(ctx, gt, menuEnv.getCvar("mapname")).map;
    in.hostName = menuEnv.getCvar("sv_hostname");
    in.objectiveText = world->mpLocalCvar("cg_objectiveText") ? *world->mpLocalCvar("cg_objectiveText") : std::string();
    in.objectiveText = game::mpObjectiveText(in.objectiveText, [&](const std::string& k) { return loc.find(k); });
    auto cv = [&](const char* n, const char* def) { const std::string v = menuEnv.getCvar(n); return v.empty() ? std::string(def) : v; };
    in.teamNameAxis = cv("g_TeamName_Axis", "GAME_AXIS");
    in.teamNameAllies = cv("g_TeamName_Allies", "GAME_ALLIES");
    in.bannerNone = cv("g_ScoresBanner_None", "mpflag_none");
    in.bannerAxis = cv("g_ScoresBanner_Axis", "mpflag_german");
    in.bannerAllies = cv("g_ScoresBanner_Allies", "mpflag_american");
    in.bannerSpectators = cv("g_ScoresBanner_Spectators", "mpflag_spectator");
    in.colorAxis = game::mpTeamColor(1, menuEnv.getCvar("g_TeamColor_Axis"), menuEnv.getCvar("g_TeamColor_Allies"));
    in.colorAllies = game::mpTeamColor(2, menuEnv.getCvar("g_TeamColor_Axis"), menuEnv.getCvar("g_TeamColor_Allies"));
    in.bannerHeight = std::clamp(cvarInt(ctx, "cg_scoreboardBannerHeight", 24), 1, 100);
    in.scroll = mpSb.scroll;
    in.firstTeam = mpSb.firstTeam;
    const game::MpScoreboardOutput lay = game::mpScoreboardLayout(in);
    mpSb.scroll = lay.scroll;
    mpSb.firstTeam = lay.firstTeam;
    mpSb.moreBelow = lay.moreBelow;
    mpSb.rows = int(data.rows.size());
    auto col = [](const std::array<float, 4>& c, uint8_t o[4]) { for (int k = 0; k < 4; ++k) o[k] = uint8_t(std::clamp(c[size_t(k)], 0.0f, 1.0f) * 255.0f); };
    for (const game::SbItem& it : lay.items) {
        if (!it.isText) {
            const game::SbRect& r = it.rect;
            Quad2D q{left43 + r.x * sc, r.y * sc, left43 + (r.x + r.w) * sc, (r.y + r.h) * sc};
            col(r.rgba, q.rgba);
            if (r.material != "white") q.texture = materialTexture(ctx, r.material);
            if (r.material == "black") { q.rgba[0] = q.rgba[1] = q.rgba[2] = 0; q.texture = 0; }
            out.push_back(q);
            continue;
        }
        const game::SbText& t = it.text;
        const assets::Font* f = pickFont(t.scale);
        if (!f || t.text.empty()) continue;
        uint8_t c[4];
        col(t.rgba, c);
        hudText(ctx, out, t.text, left43 + t.x * sc, t.y * sc, t.scale * 48.0f / float(f->pixelHeight) * sc, *f, c, 0.0f, 1.0f, t.style);
    }
}

// blurWorld of the open menus (docs/spec/ui.md "blurWorld"): only over a running game (the client gate at 0x4cf910
// needs the UI key catcher and a connection); the front end without a world is not blurred.
float worldMenuBlur(ClientState& ctx) {
    auto& world = ctx.setup.world;
    auto& frontStack = *ctx.frontend.frontStack;
    if (!world) return 0.0f;
    std::vector<float> b;
    for (const ui::Menu* m : frontStack.menus()) b.push_back(m->blurWorld);
    return game::menuBlurRadius(b);
}

// Frame counter in the top right corner (openiw2 feature): the option iw2_showFps (OpenIW2 page), only the menu row controls it (F12 is the screenshot key again).
bool showFpsOn(ClientState& ctx) {
    auto& menuEnv = ctx.console.menuEnv;
    return std::atoi(menuEnv.getCvar("iw2_showFps").c_str()) != 0;
}

// A menu that leaves the input to the game (cl_bypassMouseInput 1, set by the quick-message menus while they are open): no cursor,
// mouse look, movement and buttons go on, and the menu only takes its execKey keys and Escape (src/ui/menuinput.h).
bool menuBypassesInput(ClientState& ctx) {
    auto& menuEnv = ctx.console.menuEnv;
    auto& frontStack = *ctx.frontend.frontStack;
    return ui::menuBypassesGameInput(!frontStack.empty(), frontStack.takesAllKeys(), menuEnv.getCvar("cl_bypassMouseInput") == "1");
}

void takeShot(ClientState& ctx, Shot s, const std::vector<uint8_t>& px, uint32_t w, uint32_t h) {
    const auto& shotBase = ctx.setup.shotBase;
    const std::string ext = s == Shot::Jpeg ? "jpg" : "png";
    std::error_code ec;
    std::filesystem::create_directories(shotBase / "screenshots", ec);
    const std::filesystem::path path = util::screenshotPath(shotBase / "screenshots", ext);
    bool ok = false;
    if (s == Shot::Jpeg) ok = iw2view::writeJpegRgba(path, px.data(), int(w), int(h), 95);
    else {
        try {
            util::writePngRgba(path, px.data(), int(w), int(h));
            ok = true;
        } catch (const std::exception&) {
        }
    }
    // "Wrote %s" / "ScreenShot: Couldn't create a file": the renderer DLL's own messages.
    if (ok) std::cout << "Wrote " << path.string() << "\n";
    else std::cout << "ScreenShot: Couldn't create a file\n";
}

void setupHudText(ClientState& ctx) {
    auto& language = ctx.opt.language;
    auto& input = ctx.setup.input;
    auto& profileDirty = ctx.setup.profileDirty;
    auto& world = ctx.setup.world;
    auto& hudMenus = *ctx.console.hudMenus;
    auto& menuEnv = ctx.console.menuEnv;
    // Menu "weaponinfo" (hud.menu:184): the ammo counter backdrop `ammocounterback` (ownerdraw CG_PLAYER_AMMO_BACKDROP 6), rect
    // -100 -50 100 50 from the bottom right of the 4:3 area. Ownerdraw 6 (0x4a7810): hidden in a vehicle or without a weapon, alpha the ammo fade, red at low stock.
    [[maybe_unused]] auto& ammoBackItem = ctx.hud.ammoBackItem = nullptr;
    [[maybe_unused]] auto& fireModeItem = ctx.hud.fireModeItem = nullptr; // item "weaponfiremode" (ownerdraw 83), rect -115 -35 20 20
    [[maybe_unused]] auto& weapNameItem = ctx.hud.weapNameItem = nullptr; // item "weapname" (ownerdraw 81), rect -385 -15 290 40
    [[maybe_unused]] auto& ammoTextItem = ctx.hud.ammoTextItem = nullptr; // item "ammotex" (ownerdraw CG_PLAYER_AMMO_VALUE 5), rect -85 -15 70 40
    if (const ui::Menu* m = hudMenus.find("weaponinfo"))
        for (const auto& it : m->items) {
            if (it->name == "ammocounterback") ammoBackItem = it.get();
            else if (it->name == "ammotex") ammoTextItem = it.get();
            else if (it->name == "weaponfiremode") fireModeItem = it.get();
            else if (it->name == "weapname") weapNameItem = it.get();
        }
    [[maybe_unused]] auto& cursorHintItem = ctx.hud.cursorHintItem = nullptr; // menu "Cursorhints" (ownerdraw CG_CURSORHINT)
    if (const ui::Menu* m = hudMenus.find("Cursorhints"))
        for (const auto& it : m->items)
            if (it->name == "chRect") cursorHintItem = it.get();
    // Menu "Compass" (hud.menu:315): rect -20 -140 160 160 LEFT/BOTTOM; items compassback/compasshighlight (ownerdraw 85),
    // compassface (84), compasspointers (86); 87/88 (friendly actors, tanks) are drawn too, see the compass block below.
    [[maybe_unused]] auto& compassMenu = ctx.hud.compassMenu = hudMenus.find("Compass");
    // Menu text font (exe 0x4c38e0, handles loaded at 0x4c3487..0x4c34fe): the item's textfont 2 (UI_FONT_BIG) = $bigfont, 3 (SMALL) =
    // $smallfont, 5 (CONSOLE) = $consolefont; 4 (BOLD) and 0/1 choose by scale = textscale * (screen height / 480) (0x793944)
    // against ui_smallFont (0.25), ui_bigFont (0.4) and ui_extraBigFont (0.55): <= small $smallfont; generic: < big $font,
    // < extraBig $bigfont, else $extrabigfont; BOLD: < extraBig $font, else $boldfont.
    [[maybe_unused]] auto& menuScreenH = ctx.hud.menuScreenH = 480.0f; // set by the HUD builder each frame
    menuEnv.bindKey = [&](const std::string& command, const std::string& key) {
        input.rebind(command, key);
        profileDirty = true;
        if (world) { // getkeybinding follows the new bindings
            world->keyBindings.clear();
            for (const auto& [k, c] : input.bindings()) world->keyBindings[c].push_back(k);
        }
    };
    // The renderer's enum dvars (r_mode, r_displayRefresh: the D3D adapter's mode lists) have no equivalent here: empty domain.
            // dvarEnumList domains (exe 0x4cd720: the domain string of the named enum dvar; the D3D adapter modes behind r_mode and
    // r_displayRefresh are registered by the renderer DLL). No D3D adapter here, so by design the primary display's SDL fullscreen modes are listed:
    // r_mode = distinct "WxH" sizes, r_displayRefresh = distinct "N Hz" rates.
    menuEnv.enumValues = [](const std::string& dvar) {
        std::vector<std::string> out;
        const bool mode = dvar == "r_mode", rate = dvar == "r_displayRefresh";
        if (!mode && !rate) return out;
        int n = 0;
        SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &n);
        for (int i = 0; modes && i < n; ++i) {
            char buf[64];
            if (mode) std::snprintf(buf, sizeof buf, "%dx%d", modes[i]->w, modes[i]->h);
            else std::snprintf(buf, sizeof buf, "%d Hz", int(modes[i]->refresh_rate + 0.5f));
            if (std::find(out.begin(), out.end(), buf) == out.end()) out.push_back(buf);
        }
        SDL_free(modes);
        return out;
    };
    menuEnv.language = [&] { // ids of the ui_language list in options_game.menu
        static const char* const names[] = {"english", "french", "german", "italian", "spanish", "british", "russian", "polish", "korean", "taiwanese", "japanese", "chinese", "thai"};
        for (int i = 0; i < 13; ++i)
            if (language == names[i]) return i;
        return 0;
    };
    menuEnv.textWidth = [&](const ui::Item& it) {
        const assets::Font* f = menuFont(ctx, it.textScale, it.textFont);
        if (!f) return 0.0f;
        const float gs = it.textScale * 48.0f / float(f->pixelHeight);
        float width = 0;
        for (unsigned char ch : menuLocalized(ctx, it.text))
            if (const auto* g = f->find(ch)) width += float(g->dx) * gs;
        return width;
    };
    // Label height (0x4c3760): the font's height (refexport +0x130) times its glyph scale for the textscale (+0x128,
    // textscale x 48 / pixel height), truncated (0x565994). Used by the type-0 text-rect hit test (MenuStack::overActiveItem).
    menuEnv.textHeight = [&](const ui::Item& it) {
        const assets::Font* f = menuFont(ctx, it.textScale, it.textFont);
        if (!f) return 0.0f;
        return std::trunc(float(f->pixelHeight) * (it.textScale * 48.0f / float(f->pixelHeight)));
    };
    // Killcam (docs/spec/mp-hud.md "Killcam"): the followed client's archived player state is the HUD's player state, so
    // the ammo counter, weapon name, firemode icon and health bar show the killer's (set before buildHud).
    [[maybe_unused]] auto& hudKillcam = ctx.hud.hudKillcam;
    [[maybe_unused]] auto& fpsShown = ctx.hud.fpsShown = 0;
    [[maybe_unused]] auto& pendingShot = ctx.hud.pendingShot = Shot::None;
}

} // namespace iw2view
