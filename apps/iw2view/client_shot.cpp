// iw2view client: the --shot path: the scripted screenshot run, which ends the process.
#include "client_state.h"

namespace iw2view {

std::optional<int> runShot(ClientState& ctx) {
    auto& shot = ctx.opt.shot;
    auto& width = ctx.opt.width;
    auto& height = ctx.opt.height;
    auto& walkSeconds = ctx.opt.walkSeconds;
    auto& simSeconds = ctx.opt.simSeconds;
    auto& fireSeconds = ctx.opt.fireSeconds;
    auto& atExitMarks = ctx.opt.atExitMarks;
    auto& forcedBlur = ctx.opt.forcedBlur;
    auto& shootMarks = ctx.opt.shootMarks;
    auto& menuMode = ctx.opt.menuMode;
    auto& shotViewHeight = ctx.opt.shotViewHeight;
    auto& shotLean = ctx.opt.shotLean;
    auto& shotAds = ctx.opt.shotAds;
    auto& shotUse = ctx.opt.shotUse;
    auto& rideDrive = ctx.opt.rideDrive;
    auto& rideAfter = ctx.opt.rideAfter;
    auto& rideButtons = ctx.opt.rideButtons;
    auto& followVehicle = ctx.opt.followVehicle;
    auto& followDist = ctx.opt.followDist;
    auto& followYaw = ctx.opt.followYaw;
    auto& followPitch = ctx.opt.followPitch;
    auto& forceTurret = ctx.opt.forceTurret;
    auto& forceJolt = ctx.opt.forceJolt;
    auto& renderer = ctx.opt.renderer;
    auto& vfs = ctx.session.vfs;
    auto& dev = ctx.setup.dev;
    auto& input = ctx.setup.input;
    auto& hudFade = ctx.setup.hudFade;
    auto& uiCvars = ctx.setup.uiCvars;
    auto& currentMap = ctx.setup.currentMap;
    auto& world = ctx.setup.world;
    auto& scene = ctx.setup.scene;
    auto& screenMessages = ctx.setup.screenMessages;
    auto& chatField = ctx.setup.chatField;
    auto& deadScreenMs = ctx.setup.deadScreenMs;
    auto& fxSystem = ctx.setup.fxSystem;
    auto& fxRight = ctx.setup.fxRight;
    auto& fxUp = ctx.setup.fxUp;
    auto& viewFlash = ctx.setup.viewFlash;
    auto& lerpFrac = ctx.setup.lerpFrac;
    auto& fxTimeOverride = ctx.setup.fxTimeOverride;
    auto& playerTurretPose = ctx.setup.playerTurretPose;
    auto& followTurretPose = ctx.setup.followTurretPose;
    auto& renderFrameNo = ctx.setup.renderFrameNo;
    auto& pweapon = ctx.items.pweapon;
    auto& vmMotion = ctx.items.vmMotion;
    auto& aimBlend = ctx.items.aimBlend;
    auto& aimBlendWeapon = ctx.items.aimBlendWeapon;
    auto& menuMx = ctx.console.menuMx;
    auto& menuMy = ctx.console.menuMy;
    auto& mpLoadText = ctx.console.mpLoadText;
    auto& menuEnv = ctx.console.menuEnv;
    auto& mpFrontEnd = ctx.console.mpFrontEnd;
    auto& pendingFrontEnd = ctx.console.pendingFrontEnd;
    auto& frontStack = *ctx.frontend.frontStack;
    auto& hudAimSpread = ctx.commands.hudAimSpread;
    auto& hudKillcam = ctx.hud.hudKillcam;
    auto& cam = ctx.hud.cam;
    // Debug: IW2_SHOT_ALIASES=<map> loads that map's material aliases (maps/<map>.csv, "$levelBriefing" ...) for a --shot; a level
    // shot loads its own map's.
    if (!shot.empty() && (std::getenv("IW2_SHOT_ALIASES") || !currentMap.empty()))
        loadMapAliases(ctx, std::getenv("IW2_SHOT_ALIASES") ? std::string(std::getenv("IW2_SHOT_ALIASES")) : currentMap);
    else if (!currentMap.empty()) loadMapAliases(ctx, currentMap); // the first map's load (0x40ce90)
    showNetError(ctx); // a +connect that failed at start-up
    if (!shot.empty() && (menuMode || std::getenv("IW2_SHOT_MENU"))) { // debug: IW2_SHOT_MENU=name[,name...] opens menus (and IW2_SHOT_SET=dvar=value,... sets cvars) before the shot
        if (const char* sets = std::getenv("IW2_SHOT_SET")) {
            std::string rest = sets;
            while (!rest.empty()) {
                const size_t comma = rest.find(',');
                const std::string kv = rest.substr(0, comma);
                rest = comma == std::string::npos ? std::string() : rest.substr(comma + 1);
                if (const size_t eq = kv.find('='); eq != std::string::npos) menuEnv.setCvar(kv.substr(0, eq), kv.substr(eq + 1));
            }
        }
        std::string rest = std::getenv("IW2_SHOT_MENU") ? std::getenv("IW2_SHOT_MENU") : "main";
        while (!rest.empty()) {
            const size_t comma = rest.find(',');
            const std::string name = rest.substr(0, comma);
            // "connect": the MP load screen of the IW2_SHOT_ALIASES map (mp/<map>) with IW2_MP_GAMETYPE (default dm).
            if (name == "connect") {
                if (!mpFrontEnd) pendingFrontEnd = true, applyFrontEnd(ctx); // the MP menu set (the SP set has its own "connect")
                frontStack.closeAll();
                frontStack.open(name);
                const std::string m = std::getenv("IW2_SHOT_ALIASES") ? std::getenv("IW2_SHOT_ALIASES") : "";
                mpLoadText = ui::mpLoadScreenText(vfs, std::getenv("IW2_MP_GAMETYPE") ? std::getenv("IW2_MP_GAMETYPE") : "dm",
                                                  m.rfind("mp/", 0) == 0 ? m.substr(3) : m);
            } else frontStack.open(name);
            rest = comma == std::string::npos ? std::string() : rest.substr(comma + 1);
        }
        menuMx = 320.0f, menuMy = 240.0f;
        if (const char* keys = std::getenv("IW2_SHOT_KEYS")) { // debug: the IW2_MENU_KEYS tokens (open:, click:X/Y, up, down, enter, esc, left, right) run before the shot
            std::string kr = keys;
            while (!kr.empty()) {
                const size_t comma = kr.find(',');
                const std::string k = kr.substr(0, comma);
                kr = comma == std::string::npos ? std::string() : kr.substr(comma + 1);
                using K = ui::MenuStack::Key;
                if (menuExtraToken(ctx, k)) applyFrontEnd(ctx);
                else if (k.rfind("open:", 0) == 0) frontStack.open(k.substr(5));
                else if (k.rfind("click:", 0) == 0) {
                    const size_t sl = k.find('/');
                    menuMx = float(std::atof(k.substr(6, sl - 6).c_str())), menuMy = float(std::atof(k.substr(sl + 1).c_str()));
                    frontStack.mouseMove(menuMx, menuMy);
                    frontStack.click(menuMx, menuMy);
                    frontStack.release();
                    applyFrontEnd(ctx);
                } else if (k.rfind("hover:", 0) == 0) {
                    const size_t sl = k.find('/');
                    menuMx = float(std::atof(k.substr(6, sl - 6).c_str())), menuMy = float(std::atof(k.substr(sl + 1).c_str()));
                    frontStack.mouseMove(menuMx, menuMy);
                } else if (k.rfind("bindkey:", 0) == 0) {
                    frontStack.captureKey(k.substr(8));
                } else frontStack.key(k == "up" ? K::Up : k == "down" ? K::Down : k == "esc" ? K::Escape : k == "left" ? K::Left : k == "right" ? K::Right : K::Enter);
            }
        }
        frontStack.settleFades(); // a single-frame shot shows the menus after their fades
    }
    if (!shot.empty()) {
        if (walkSeconds > 0) {
            // Drop the player at the camera position and walk forward, then take the shot from the eyes.
            const game::MoveParams mp;
            game::PlayerState ps;
            ps.origin = {cam.pos.x, cam.pos.y, cam.pos.z - ps.viewHeight + 8.0f};
            game::PlayerInput in;
            in.yaw = cam.yaw;
            for (int i = 0; i < 20; ++i) game::playerMove(*scene.collision, ps, in, 0.05f, mp);
            in.forward = 1;
            for (int i = 0; i < int(walkSeconds * 60); ++i) game::playerMove(*scene.collision, ps, in, 1.0f / 60.0f, mp);
            cam.pos = {ps.origin[0], ps.origin[1], ps.origin[2] + ps.viewHeight};
            std::cout << "walked to " << cam.pos.x << ", " << cam.pos.y << ", " << cam.pos.z << "\n";
        }
        if (world) {
            std::array<game::Vec3, 3> rPrev{};
            bool rHave = false, rInit = false;
            struct ShotMsg { std::string text; int64_t at; bool bold; };
            std::vector<ShotMsg> shotMsgs; // game messages with their world time
            std::vector<std::pair<game::MpObituary, int64_t>> shotObits; // MP obituaries with their world time
            bool killedVehicles = false;
            for (int f = 0; f < int(simSeconds * 20); ++f) {
                // Debug: IW2_DEBUG_ITEM=name[@seconds] drops a weapon item on the player (touch pickup, owned or not).
                if (const char* di = std::getenv("IW2_DEBUG_ITEM")) {
                    std::string spec = di;
                    const auto at = spec.find('@');
                    const float when = at == std::string::npos ? 0.0f : std::stof(spec.substr(at + 1));
                    if (f == int(when * 20) && world->player()) {
                        for (auto& kv : world->inventory(*world->player()).ammo) kv.second = 0; // so the item has room
                        for (auto& kv : world->inventory(*world->player()).clip) kv.second = 0;
                        world->debugSpawnWeaponItem(spec.substr(0, at));
                        std::cout << "debug-item " << spec.substr(0, at) << " at frame " << f << "\n";
                    }
                    if (f == int(when * 20) + 20 && world->player()) {
                        const game::Inventory& inv = world->inventory(*world->player());
                        std::cout << "debug-item owned:";
                        for (const auto& o : inv.owned) std::cout << " " << o;
                        std::cout << " | slots " << inv.slot[1] << "," << inv.slot[2];
                        for (const auto& [a, n] : inv.ammo) std::cout << " ammo[" << a << "]=" << n;
                        for (const auto& [a, n] : inv.clip) std::cout << " clip[" << a << "]=" << n;
                        int items = 0;
                        for (const auto& e : world->entities())
                            if (e->classname.rfind("weapon_", 0) == 0 && !e->obj->removed) ++items;
                        std::cout << " items-left " << items << "\n";
                    }
                }
                const bool rideNow = (world->playerPmFlags() & 0x20000) != 0;
                if (!world->playerLinked() && !rideNow) world->setPlayerOrigin({cam.pos.x, cam.pos.y, cam.pos.z - 60.0f}, {0, cam.yaw, 0});
                {
                    // The view angles feed the crosshair target trace (0x535070) as in play.
                    game::World::PlayerCommand pc;
                    pc.viewAngles = {cam.pitch, cam.yaw, 0.0f};
                    if (rideNow && rideDrive && float(f) / 20.0f >= rideAfter) {
                        pc.forward = int(rideDrive->at(0) * 127.0f);
                        pc.right = int(rideDrive->at(1) * 127.0f);
                        pc.buttons = rideButtons;
                    }
                    world->setPlayerCommand(pc);
                }
                // Debug: IW2_FIRE_VEHICLES=1 sends the script notify "turret_fire" (the AI tank fire loop) to every vehicle in the
                // last 3 simulation frames, so their muzzle flashes are in the shot.
                if (std::getenv("IW2_FIRE_VEHICLES") && f >= int(simSeconds * 20) - 3)
                    for (const auto& ve : world->entities())
                        if (ve->vehicle && !ve->obj->removed) world->vm().notify(ve->obj, "turret_fire", {});
                if (const char* kv = std::getenv("IW2_KILL_VEHICLES"); kv && !killedVehicles && float(f) / 20.0f >= float(std::atof(kv))) {
                    // Debug: IW2_KILL_VEHICLES=<s> deals 100000 damage (an explosion without attacker) to every vehicle at sim time s.
                    killedVehicles = true;
                    for (const auto& ve : world->entities())
                        if (ve->vehicle && !ve->obj->removed) world->debugDamage(*ve, 100000);
                }
                if (const char* ft = std::getenv("IW2_FIRE_TURRETS"); ft && f >= int(simSeconds * 20) - 3) {
                    // Debug: IW2_FIRE_TURRETS=N fires every turret entity in the last 3 frames and puts the camera 150 units
                    // beside and 60 above the Nth one (muzzle flashes in the shot).
                    world->debugFireTurrets();
                }
                // Debug: IW2_SHOT_MP_RESPONSES=t:menu:response,... sends the local client's menu responses at sim time t (MP);
                // a menu "-" runs the bound command text instead (e.g. 1:-:openscriptmenu ingame changeweapon, 2:-:togglemenu).
                if (const char* mr = std::getenv("IW2_SHOT_MP_RESPONSES"); mr && world->multiplayer()) {
                    std::string rest = mr;
                    while (!rest.empty()) {
                        const size_t comma = rest.find(',');
                        const std::string e = rest.substr(0, comma);
                        rest = comma == std::string::npos ? std::string() : rest.substr(comma + 1);
                        const size_t c1 = e.find(':'), c2 = c1 == std::string::npos ? c1 : e.find(':', c1 + 1);
                        if (c2 == std::string::npos || f != int(std::atof(e.substr(0, c1).c_str()) * 20)) continue;
                        const std::string menu = e.substr(c1 + 1, c2 - c1 - 1), resp = e.substr(c2 + 1);
                        if (menu == "-") {
                            input.command(resp);
                            runConsoleCommands(ctx);
                        } else world->mpMenuResponse(world->mpLocalClient(), menu, resp);
                    }
                }
                // Debug: IW2_SHOT_MP_KILL=t:victim:attacker[:mod],... damages client victim by 1000 from client attacker (-1 the world)
                // through the MP damage path at sim time t (kill feed / centre print shots).
                if (const char* mk = std::getenv("IW2_SHOT_MP_KILL"); mk && world->multiplayer()) {
                    std::istringstream all(mk);
                    for (std::string e; std::getline(all, e, ',');) {
                        std::vector<std::string> p;
                        std::istringstream one(e);
                        for (std::string x; std::getline(one, x, ':');) p.push_back(x);
                        if (p.size() < 3 || f != int(std::atof(p[0].c_str()) * 20)) continue;
                        world->mpDebugDamage(std::atoi(p[1].c_str()), std::atoi(p[2].c_str()), 1000, p.size() > 3 ? p[3] : "MOD_RIFLE_BULLET");
                    }
                }
                // Debug: IW2_SHOT_MP_THROW=t:client[:weapon[:view]],... client throws a grenade (default frag_grenade_german_mp) from
                // its eye toward the local client (with view: along its own facing) at sim time t (killcam grenade shots, docs/spec/mp-hud.md).
                if (const char* mt = std::getenv("IW2_SHOT_MP_THROW"); mt && world->multiplayer()) {
                    std::istringstream all(mt);
                    for (std::string e; std::getline(all, e, ',');) {
                        std::vector<std::string> p;
                        std::istringstream one(e);
                        for (std::string x; std::getline(one, x, ':');) p.push_back(x);
                        if (p.size() < 2 || f != int(std::atof(p[0].c_str()) * 20)) continue;
                        game::Entity* thrower = world->mpClientEntity(std::atoi(p[1].c_str()));
                        game::Entity* target = world->mpClientEntity(world->mpLocalClient());
                        if (!thrower || !target) continue;
                        const auto o = thrower->obj->get("origin").asVector(), t = target->obj->get("origin").asVector();
                        const game::Vec3 eye{o[0], o[1], o[2] + 60.0f};
                        // "view": along the thrower's own facing (what its killcam view shows), else toward the local client.
                        const bool view = p.size() > 3 && p[3] == "view";
                        const auto ta = thrower->obj->get("angles");
                        const float yaw = view && ta.isVector() ? ta.asVector()[1] : std::atan2(t[1] - o[1], t[0] - o[0]) * 57.29578f;
                        world->clientThrowGrenade(*thrower, p.size() > 2 && !p[2].empty() ? p[2] : "frag_grenade_german_mp", eye, {-25.0f, yaw, 0.0f}, {0, 0, 0});
                        std::cout << "shot: client " << p[1] << " throws a grenade at yaw " << yaw << "\n";
                    }
                }
                // Debug: IW2_SHOT_MP_FOLLOW=t:dir,... runs the local spectator's follow cycle (dir 1 / -1, as an attack / 0x1000
                // press) at sim time t; dir 0 stops following (docs/spec/mp-spectate.md).
                if (const char* mf = std::getenv("IW2_SHOT_MP_FOLLOW"); mf && world->multiplayer()) {
                    std::istringstream all(mf);
                    for (std::string e; std::getline(all, e, ',');) {
                        const size_t c1 = e.find(':');
                        if (c1 == std::string::npos || f != int(std::atof(e.substr(0, c1).c_str()) * 20)) continue;
                        const int dir = std::atoi(e.substr(c1 + 1).c_str());
                        if (dir == 0) world->mpStopFollow(world->mpLocalClient());
                        else std::cout << "shot: follow cycle " << dir << " -> " << (world->mpFollowCycle(world->mpLocalClient(), dir) ? world->mpFollowing(world->mpLocalClient()) : -1) << "\n";
                    }
                }
                // Debug: IW2_SHOT_LEVEL_CALL=<s>:file.gsc:function starts that function as a thread on level at sim time <s>
                // (e.g. 2:maps/_endmission.gsc:nextmission for the victory screen).
                if (const char* lc = std::getenv("IW2_SHOT_LEVEL_CALL")) {
                    const std::string spec = lc;
                    const size_t c1 = spec.find(':'), c2 = spec.rfind(':');
                    if (c1 != std::string::npos && c2 > c1 && f == int(std::atof(spec.substr(0, c1).c_str()) * 20))
                        world->vm().start(spec.substr(c1 + 1, c2 - c1 - 1), spec.substr(c2 + 1), {}, script::Value(world->vm().level()));
                }
                world->frame();
                if (auto change = world->takeDueLevelChange()) { // a --shot stops at a level change; the victory screen is shown
                    std::cout << "shot: level change to " << change->map << (change->victoryScreen ? " (victory screen)" : "") << " at "
                              << cgNowMs(ctx) << " ms\n";
                    if (change->victoryScreen) {
                        for (const auto& cmd : world->takeClientCommands()) if (cmd.name == "openvictoryscreen") break;
                        menuMx = 320.0f, menuMy = 448.0f;
                        frontStack.open("victoryscreen");
                    }
                    break;
                }
                // This server frame's effect events are played now and the effects updated at the frame time, as the client
                // does per frame (before, every event of the simulation was played at the shot time, all at age 0).
                fxSystem.viewOrigin = {cam.pos.x, cam.pos.y, cam.pos.z};
                fxSystem.viewValid = true;
                setFxFrustum(fxSystem, cam, float(width) / float(height));
                playWorldFx(ctx);
                (void)fxSystem.sprites(cgNowMs(ctx));
                if ((world->playerPmFlags() & 0x20000) && rideDrive) { // the vehicle view as in play (cgame 0x4aeb60): pitch follows tag_body, yaw while pm_flags 0x40000
                    std::array<game::Vec3, 3> body;
                    if (world->playerVehicleBodyAxis(body)) {
                        if (!rInit) { cam.yaw = std::atan2(body[0][1], body[0][0]) * 180.0f / float(M_PI); cam.pitch = 0; rInit = true; }
                        if (!rHave) rPrev = body;
                        float d[3][3], v[3][3], m[3][3];
                        for (int i = 0; i < 3; ++i)
                            for (int j = 0; j < 3; ++j) {
                                d[i][j] = 0;
                                for (int k = 0; k < 3; ++k) d[i][j] += rPrev[size_t(k)][size_t(i)] * body[size_t(k)][size_t(j)];
                            }
                        const Vec3 fw = cam.forward(), rt = cam.right(), up = cross(rt, fw);
                        const float rows[3][3] = {{fw.x, fw.y, fw.z}, {-rt.x, -rt.y, -rt.z}, {up.x, up.y, up.z}};
                        for (int i = 0; i < 3; ++i)
                            for (int j = 0; j < 3; ++j) { v[i][j] = rows[i][j]; m[i][j] = 0; }
                        for (int i = 0; i < 3; ++i)
                            for (int j = 0; j < 3; ++j)
                                for (int k = 0; k < 3; ++k) m[i][j] += v[i][k] * d[k][j];
                        cam.pitch = std::clamp(-std::atan2(m[0][2], std::sqrt(m[0][0] * m[0][0] + m[0][1] * m[0][1])) * 180.0f / float(M_PI), -89.0f, 89.0f);
                        if (world->playerPmFlags() & 0x40000) cam.yaw = std::atan2(m[0][1], m[0][0]) * 180.0f / float(M_PI);
                        rPrev = body;
                        rHave = true;
                    }
                    const script::Vec3 po = world->player()->obj->get("origin").asVector();
                    cam.pos = {po[0], po[1], po[2] + 60.0f};
                    if (f % 20 == 0 || std::getenv("IW2_RIDE_TRACE")) std::cout << "ride f=" << f << " cam " << cam.pos.x << "," << cam.pos.y << "," << cam.pos.z << " yaw " << cam.yaw << " pitch " << cam.pitch;
                    if (std::getenv("IW2_RIDE_TRACE"))
                        for (const auto& pv : world->entities()) if (pv->number == world->player()->usingVehicle && pv->vehicle) {
                            const script::Vec3 vo = pv->obj->get("origin").asVector(), va = pv->obj->get("angles").asVector();
                            std::cout << " | veh " << vo[0] << "," << vo[1] << "," << vo[2] << " ang " << va[0] << "," << va[1] << "," << va[2] << " spd " << pv->vehicle->forwardSpeed;
                        }
                    std::cout << "\n";
                }
                if (world->multiplayer())
                    for (const auto& ev : world->takeMpObituaries()) shotObits.push_back({ev, world->timeMs()}); // [server time]
                for (const auto& cmd : world->takeClientCommands()) // --shot shows the death screen and script menus too
                    if (cmd.name == "opendeadscreen") deadScreenMs = cgNowMs(ctx);
                    else if (cmd.name == "popupopen" || cmd.name == "popupclose") menuCommand(ctx, cmd.name, cmd.arg);
                    else if (cmd.name == "fog") game::fogCommandApply(world->clientFog, cmd.arg, cgNowMs(ctx));
                    else if (cmd.name == "obj_update" || cmd.name == "obj_complete" || cmd.name == "gm")
                        shotMsgs.push_back({cmd.name == "gm" ? cmd.arg : "^2\x14" + cmd.arg, cgNowMs(ctx), false}); // obj_*: "^2%s" (0x57f6a0)
                    else if (cmd.name == "gmb") shotMsgs.push_back({cmd.arg, cgNowMs(ctx), true});
                    else if (cmd.name == "h" || cmd.name == "i") chatCommand(ctx, cmd.name, cmd.arg);
            }
            frontStack.settleFades(); // a single-frame shot shows the menus after their fades
            // Messages still on screen (con_gamemessagetime 5 s, con_boldgamemessagetime 8 s) at the end of the simulation.
            for (const auto& m : shotMsgs)
                if (cgNowMs(ctx) - m.at < (m.bold ? 8000 : 5000)) { const uint64_t nowNs = SDL_GetTicksNS(), st = nowNs - uint64_t(cgNowMs(ctx) - m.at) * 1000000ull;
                    screenMessages.push_back({m.text, nowNs + 600000000000ull, m.bold, st, st + (m.bold ? 8000000000ull : 5000000000ull)}); }
            for (const auto& [ev, at] : shotObits)
                if (world->timeMs() - at < 5000) pushObituary(ctx, ev, SDL_GetTicksNS() - uint64_t(world->timeMs() - at) * 1000000ull, at); // [server time]
            // Debug: IW2_BOLD_MESSAGE="<text or localized key>" shows an iprintlnbold message in the shot.
            if (const char* bm = std::getenv("IW2_BOLD_MESSAGE")) screenMessages.push_back({bm, SDL_GetTicksNS() + 600000000000ull, true, SDL_GetTicksNS() - 1000000000ull, SDL_GetTicksNS() + 600000000000ull});
            // Debug: IW2_SHOT_CHATFIELD="<text>" shows the open message field with that text (docs/spec/mp-chat.md).
            if (const char* cf = std::getenv("IW2_SHOT_CHATFIELD")) chatField = {true, false, cf};
            // Debug: IW2_SHOT_HINT=<state> shows an invalid-command hint state 300 ms into its blink cycle.
            if (const char* hs = std::getenv("IW2_SHOT_HINT")) setInvalidCmd(ctx, std::atoi(hs), cgNowMs(ctx) - 300);
            // Debug: IW2_SHOT_OBJECTIVES=1 shows the objectives screen as if +scores were held.
            if (std::getenv("IW2_SHOT_OBJECTIVES")) hudFade.objectivesHeld = true;
            // Debug: IW2_SHOT_HEALTH=<hp or fraction of maxhealth when <= 1>[,<trail fraction>[,<pulse phase ms>]] sets the player health, the red trail of the health bar
            // (the fraction it just fell from) and how far into its pulse period the health background is.
            if (const char* hs = std::getenv("IW2_SHOT_HEALTH"); hs && world->player()) {
                float v[3] = {100, -1, 0};
                std::sscanf(hs, "%f,%f,%f", &v[0], &v[1], &v[2]);
                if (v[0] <= 1.0f) { // a fraction of the player's maxhealth
                    const auto mv = world->player()->obj->get("maxhealth");
                    v[0] *= mv.isNumber() ? float(mv.asInt()) : 100.0f;
                }
                world->player()->obj->set("health", script::Value(int32_t(v[0])));
                if (v[1] >= 0) hudFade.healthTrail = v[1];
                hudFade.healthPulse = cgNowMs(ctx) - int64_t(v[2]);
            }
            // A still shot has no input history: show the faded HUD blocks as just touched (IW2_HUD_FADED=1 keeps them untouched).
            if (!std::getenv("IW2_HUD_FADED")) hudFade.compass = hudFade.ammo = hudFade.weaponChange = hudFade.stance = hudFade.health = hudFade.offhand = cgNowMs(ctx);
            // A script link carries the player: shoot from there (--yaw / --pitch kept); IW2_SHOT_FREE_CAM=1 keeps --pos.
            if (world->playerLinked() && !std::getenv("IW2_SHOT_FREE_CAM")) {
                const script::Vec3 po = world->player()->obj->get("origin").asVector();
                cam.pos = {po[0], po[1], po[2] + 60.0f};
                // an absolute link also sets the view: the tag's angles, roll included (0x4af097)
                if (const auto lv = world->takePlayerLinkView(); lv && lv->absolute) {
                    cam.pitch = std::clamp(std::remainder(lv->angles[0], 360.0f), -89.0f, 89.0f);
                    cam.yaw = lv->angles[1];
                    cam.roll = lv->angles[2];
                }
            }
            // A following MP spectator (docs/spec/mp-spectate.md) sees the target's view.
            if (world->multiplayer()) {
                script::Vec3 eye, ang;
                const int fol = world->mpFollowing(world->mpLocalClient());
                if (fol >= 0 && world->mpClientViewLerp(fol, lerpFrac, eye, ang)) { // between server frames on the render time
                    cam.pos = {eye[0], eye[1], eye[2]};
                    cam.pitch = ang[0];
                    cam.yaw = ang[1];
                    if (const auto tv = world->mpClientTurretView(fol, ang); tv.valid) {
                        cam.pos = {tv.origin[0], tv.origin[1], tv.origin[2]};
                        followTurretPose = {tv.turretEntity, tv.aim[0], tv.aim[1], renderFrameNo};
                    }
                }
            }
            if (const char* ft = std::getenv("IW2_FIRE_TURRETS")) { // IW2_FIRE_TURRETS=N: camera beside the Nth turret
                    int n = 0;
                    for (const auto& te : world->entities())
                        if (te->turret && !te->obj->removed && n++ == std::atoi(ft)) {
                            const script::Vec3 to = te->obj->get("origin").asVector();
                            const float yr = (te->turret->yaw + 100.0f) * float(M_PI) / 180.0f;
                            cam.pos = {to[0] + std::cos(yr) * 150.0f, to[1] + std::sin(yr) * 150.0f, to[2] + 60.0f};
                            cam.yaw = std::atan2(to[1] - cam.pos.y, to[0] - cam.pos.x) * 180.0f / float(M_PI);
                            cam.pitch = 15.0f;
                        }
            }
            if (const char* se = std::getenv("IW2_SHOT_ENT")) { // IW2_SHOT_ENT=N[,dist,yaw,height]: camera aimed at entity N
                float v[4] = {-1, 120, 90, 50};
                std::sscanf(se, "%f,%f,%f,%f", &v[0], &v[1], &v[2], &v[3]);
                for (const auto& te : world->entities())
                    if (te->number == int(v[0]) && te->obj->get("origin").isVector()) {
                        const script::Vec3 to = te->obj->get("origin").asVector();
                        const script::Value ta = te->obj->get("angles");
                        const float yr = ((ta.isVector() ? ta.asVector()[1] : 0.0f) + v[2]) * float(M_PI) / 180.0f;
                        cam.pos = {to[0] + std::cos(yr) * v[1], to[1] + std::sin(yr) * v[1], to[2] + v[3]};
                        cam.yaw = std::atan2(to[1] - cam.pos.y, to[0] - cam.pos.x) * 180.0f / float(M_PI);
                        cam.pitch = std::atan2(v[3] - 10.0f, v[1]) * 180.0f / float(M_PI);
                    }
            }
            if (const char* sf = std::getenv("IW2_SHOT_FACE")) { // IW2_SHOT_FACE=N[,dist]: camera in front of entity N's head (j_head), looking at it; -1: the first drawn MP client
                float v[2] = {-1, 22};
                std::sscanf(sf, "%f,%f", &v[0], &v[1]);
                bool found = false;
                for (const auto& te : world->entities()) {
                    script::Vec3 ho, ha;
                    if (found || (v[0] < 0 ? !world->mpPlayerDrawn(*te) : te->number != int(v[0])) || !world->scriptTagFrame(*te, "j_head", ho, ha)) continue;
                    found = true;
                    const script::Value ta = te->obj->get("angles");
                    const float yaw = ta.isVector() ? ta.asVector()[1] : 0.0f, yr = yaw * float(M_PI) / 180.0f;
                    cam.pos = {ho[0] + std::cos(yr) * v[1], ho[1] + std::sin(yr) * v[1], ho[2] + 2.0f};
                    cam.yaw = yaw + 180.0f;
                    cam.pitch = 0.0f;
                }
            }
            if (const char* st = std::getenv("IW2_SHOT_TALK")) { // IW2_SHOT_TALK=N[,ms]: MP client entity N (-1: all) has spoken for ms (250) of a voice line
                int n = -1, ms = 250;
                std::sscanf(st, "%d,%d", &n, &ms);
                const int64_t now = cgNowMs(ctx);
                for (const auto& te : world->entities())
                    if (te->isPlayer && (n < 0 || te->number == n)) world->debugMpTalk(te->number, now - ms, now - ms + 10000);
            }
            if (forceTurret || forceJolt)
                for (const auto& e : world->entities())
                    if (e->vehicle) {
                        if (forceTurret) e->vehicle->turretPitch = (*forceTurret)[0], e->vehicle->turretYaw = (*forceTurret)[1];
                        if (forceJolt) e->vehicle->joltPitch = (*forceJolt)[0], e->vehicle->joltRoll = (*forceJolt)[1];
                    }
            if (followVehicle >= -1) {
                int n = 0;
                std::cout << "player pm_flags 0x" << std::hex << world->playerPmFlags() << std::dec << "\n";
                for (const auto& e : world->entities()) {
                    if (!e->vehicle || e->obj->removed) continue;
                    const script::Vec3 o = e->obj->get("origin").asVector(), an = e->obj->get("angles").asVector();
                    std::cout << "vehicle " << n << " (" << e->obj->get("targetname").toString() << "): " << e->obj->get("model").toString() << " at " << o[0] << "," << o[1] << "," << o[2]
                              << " angles " << an[0] << "/" << an[1] << "/" << an[2] << " turret p/y " << e->vehicle->turretPitch << "/" << e->vehicle->turretYaw
                              << " jolt " << e->vehicle->joltPitch << "/" << e->vehicle->joltRoll << " speed " << e->vehicle->speed
                              << "/" << e->vehicle->forwardSpeed << " scroll " << e->vehicle->texScroll << " compass " << e->vehicle->onCompass
                              << " lookat '" << e->vehicle->lookAtText << "'/'" << e->vehicle->lookAtText2 << "'\n";
                    if (n == followVehicle) {
                        const float yr = (an[1] + followYaw) * float(M_PI) / 180.0f;
                        const float pr = followPitch * float(M_PI) / 180.0f;
                        cam.pos = {o[0] + std::cos(yr) * followDist * std::cos(pr), o[1] + std::sin(yr) * followDist * std::cos(pr), o[2] + 60.0f + followDist * std::sin(pr)};
                        cam.yaw = std::atan2(o[1] - cam.pos.y, o[0] - cam.pos.x) * 180.0f / float(M_PI);
                        cam.pitch = followPitch;
                    }
                    ++n;
                }
            }
            if (shotUse) {
                game::World::PlayerCommand pc;
                pc.viewAngles = {cam.pitch, cam.yaw, 0};
                for (int f = 0; f < 3; ++f) {
                    pc.buttons = f == 1 ? 8u : 0u;
                    world->setPlayerCommand(pc);
                    world->frame();
                }
                if (world->playerOnTurret()) {
                    world->clampPlayerView(cam.pitch, cam.yaw);
                    pc.viewAngles = {cam.pitch, cam.yaw, 0};
                    pc.buttons = 0;
                    world->setPlayerCommand(pc);
                    world->frame();
                    game::Vec3 eye;
                    float tp = 0, ty = 0;
                    if (world->playerTurretAnglesFor({cam.pitch, cam.yaw, 0}, tp, ty)) {
                        playerTurretPose = std::make_pair(tp, ty);
                        if (world->playerTurretEyeAt(tp, ty, eye)) cam.pos = {eye[0], eye[1], eye[2] + 60.0f - shotViewHeight};
                    }
                }
                std::cout << "use: on turret " << world->playerOnTurret() << "\n";
            }
            std::cout << "script errors: " << world->vm().errors().size() << ", live threads: " << world->vm().liveThreadCount()
                      << ", hud elements: " << world->hudElems().size() << "\n";
        }
        if (world && shootMarks > 0) {
            for (int i = 0; i < shootMarks; ++i) {
                const float y = (cam.yaw + float(i % 5 - 2)) * float(M_PI) / 180.0f, pt = (cam.pitch + float(i / 5 - 2)) * float(M_PI) / 180.0f;
                world->playerFire({cam.pos.x, cam.pos.y, cam.pos.z}, {std::cos(pt) * std::cos(y), std::cos(pt) * std::sin(y), -std::sin(pt)});
            }
            std::cout << "shoot: " << world->stats.bulletImpacts << " impacts\n";
            atExitMarks = true;
        }
        renderer.enh = enhancedSettings(ctx);
        if (renderer.enh.enabled)
            std::cout << "enhanced rendering: preset " << renderer.enh.preset << ", sun shadows " << renderer.enh.sunShadows << ", MetalFX "
                      << (renderer.enh.metalFx ? "on" : "off") << ", output SDR (shot)\n";
        // IW2_BENCH_EDR=<headroom> (docs/debug-flags.md): the bench frames take the EDR path (RGBA16F target, the final present pass)
        const float benchEdr = renderer.enh.enabled && std::getenv("IW2_BENCH") && std::getenv("IW2_BENCH_EDR") ? std::max(1.0f, float(std::atof(std::getenv("IW2_BENCH_EDR")))) : 0.0f;
        renderer.init(dev, benchEdr > 0.0f ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, aaSamples(ctx));
        if (benchEdr > 0.0f) renderer.edrOut = true, renderer.edrWhite = game::toneWhite(benchEdr), std::cout << "bench: EDR output, headroom " << benchEdr << "\n";
        if (renderer.enh.enabled) std::cout << "scene samples: " << renderer.sceneSamples << "\n";
        syncWeapon(ctx);
        pweapon.update(1.0f, {});
        game::PlayerWeapon::Input shotIn;
        shotIn.fire = fireSeconds > 0;
        shotIn.ads = shotAds;
        if (pweapon.update(fireSeconds, shotIn) > 0) viewShot(ctx);
        shotIn.fire = false;
        shotIn.frag = std::getenv("IW2_SHOT_FRAG") != nullptr; // debug: hold +frag for the shot (offhand view model)
        // Debug: IW2_SHOT_SCRIPT=t:action,... (reload+/-, fire+/-, ads+/-, frag+/-, smoke+/-, melee+/-, weapon=name) runs
        // IW2_SHOT_SECONDS (default 3) of weapon time before the shot and logs the weapon state each 0.25 s.
        std::vector<std::pair<float, std::string>> shotScript;
        if (const char* sc = std::getenv("IW2_SHOT_SCRIPT")) {
            std::stringstream ss(sc);
            for (std::string tok; std::getline(ss, tok, ',');)
                if (const auto c = tok.find(':'); c != std::string::npos) shotScript.push_back({std::stof(tok.substr(0, c)), tok.substr(c + 1)});
        }
        const int shotSteps = shotScript.empty() ? 100 : int(50.0f * (std::getenv("IW2_SHOT_SECONDS") ? std::stof(std::getenv("IW2_SHOT_SECONDS")) : 3.0f));
        // `turn=<deg/s>` turns the view each 20 ms step. A script with it also runs the effects per step like client frames:
        // every shot plays the view flash / brass at that step's time with that step's gun pose, and the particles are updated
        // each step, so firing while turning can be checked headlessly (bolted particles must stay on tag_flash).
        float shotTurnRate = 0;
        const bool shotTurnSim = world && std::any_of(shotScript.begin(), shotScript.end(), [](const auto& a) { return a.second.rfind("turn=", 0) == 0; });
        for (int i = 0; i < shotSteps; ++i) {
            const float tNow = float(i) * 0.02f;
            for (auto& [t, act] : shotScript) {
                if (t < 0 || tNow < t) continue;
                t = -1;
                if (act == "reload+" || act == "reload-") shotIn.reload = act == "reload+";
                else if (act == "fire+" || act == "fire-") shotIn.fire = act == "fire+";
                else if (act == "ads+" || act == "ads-") shotIn.ads = act == "ads+";
                else if (act == "frag+" || act == "frag-") shotIn.frag = act == "frag+";
                else if (act == "smoke+" || act == "smoke-") shotIn.smoke = act == "smoke+";
                else if (act == "melee+" || act == "melee-") shotIn.melee = act == "melee+";
                else if (act == "binoc+" || act == "binoc-") shotIn.binoculars = act == "binoc+";
                else if (act == "use+" || act == "use-") shotIn.use = act == "use+";
                else if (act.rfind("weapon=", 0) == 0) shotIn.weapon = act.substr(7);
                else if (act.rfind("turn=", 0) == 0) shotTurnRate = std::stof(act.substr(5));
            }
            cam.yaw += shotTurnRate * 0.02f;
            game::PlayerWeapon::Input stepIn = shotIn;
            if (pweapon.stateNumber() == 0x13 || pweapon.stateNumber() == 0x14) stepIn.ads = true; // forced aim (0x409af0)
            const int shotsFired = pweapon.update(0.02f, stepIn);
            if (world && world->multiplayer()) { // the host's recorded view state of the shot (its view height, standing still)
                game::PlayerState shotPs;
                shotPs.viewHeight = shotViewHeight;
                shotPs.viewHeightTarget = int(shotViewHeight);
                world->mpSetLocalViewState(game::mpViewStateOf(pweapon, shotPs));
            }
            if (shotsFired > 0 && (shotScript.empty() || shotTurnSim || i >= shotSteps - 5)) viewShot(ctx);
            if (!shotScript.empty()) {
                for (const auto& e : pweapon.takeEvents()) {
                    const game::Vec3 eye{cam.pos.x, cam.pos.y, cam.pos.z}, angles{cam.pitch, cam.yaw, 0};
                    if (e.kind == game::PlayerWeapon::Event::ReloadBegin) input.clearAds();
                    else if (e.kind == game::PlayerWeapon::Event::EjectBrass) { if (shotTurnSim || i >= shotSteps - 5) viewFlash->brassPending = true; }
                    else if (e.kind >= game::PlayerWeapon::Event::BinocularEnter && e.kind <= game::PlayerWeapon::Event::BinocularDrop && world) {
                        static const char* const kN[] = {"binocular_enter", "binocular_exit", "binocular_fire", "binocular_release", "binocular_drop"};
                        world->notifyPlayer(kN[e.kind - game::PlayerWeapon::Event::BinocularEnter]);
                    }
                    else if (e.kind == game::PlayerWeapon::Event::MeleeHit && world) world->playerMelee(eye, angles);
                    else if (e.kind == game::PlayerWeapon::Event::OffhandThrow && world) world->playerThrowGrenade(e.weapon, eye, angles, {0, 0, 0}, pweapon.takeFuseMs());
                    std::cout << "shot-script t=" << tNow << " event " << int(e.kind) << " " << e.weapon << "\n";
                }
                if (i % 13 == 0)
                    std::cout << "shot-script t=" << tNow << " weapon " << pweapon.name() << " state " << pweapon.stateNumber() << " anim " << pweapon.anim()
                              << " clip " << pweapon.clip() << " stock " << pweapon.stock() << " ads " << pweapon.adsFrac() << "\n";
            }
            if (aimBlendWeapon != pweapon.name()) { aimBlendWeapon = pweapon.name(); aimBlend.reset(); }
            aimBlend.update(pweapon.viewAiming(), 0.02f);
            vmMotion.update([&](const char* k) { return pweapon.number(k); }, 20, 0.0f, 190.0f, shotViewHeight, pweapon.adsFrac(), shotLean);
            if (shotTurnSim) {
                const std::string ret = pweapon.field("adsOverlayReticle");
                vmMotion.sway([&](const char* k) { return pweapon.number(k); }, 20, cam.pitch, cam.yaw, pweapon.adsFrac(), 0, !ret.empty() && ret != "none");
                // This step as a client frame: the camera as the shot will place it, the view model posed first (plays the
                // pending flash at this step's time), then the effect update.
                Camera stepCam = cam;
                stepCam.pos.z += shotViewHeight - 60.0f;
                const game::Vec lo = game::leanOffset(stepCam.yaw, shotLean);
                stepCam.pos = stepCam.pos + Vec3{lo[0], lo[1], lo[2]};
                fxTimeOverride = world->timeMs() - int64_t(shotSteps - 1 - i) * 20; // [server time]
                std::vector<DrawItem> scratch;
                addViewModel(ctx, scratch, stepCam);
                (void)fxSystem.sprites(*fxTimeOverride);
                if (shotsFired > 0) std::cout << "shot-script t=" << tNow << " turn flash yaw " << cam.yaw << " tag " << viewFlash->pos[0] << "," << viewFlash->pos[1] << "," << viewFlash->pos[2] << "\n";
                fxTimeOverride.reset();
            }
        }
        if (shotIn.frag) std::cout << "shot weapon state " << pweapon.stateNumber() << " anim " << pweapon.anim() << " t " << pweapon.animTime() << "\n";
        cam.pos.z += shotViewHeight - 60.0f;
        {
            const game::Vec lo = game::leanOffset(cam.yaw, shotLean);
            cam.pos = cam.pos + Vec3{lo[0], lo[1], lo[2]};
        }
        cam.fovX43 = game::playerViewFov(game::adsFov(world && !world->multiplayer() ? world->cgFov() : 80.0f, pweapon.number("adsZoomFov") > 0 ? pweapon.number("adsZoomFov") : 80.0f,
                                  pweapon.number("adsZoomInFrac"), pweapon.number("adsZoomOutFrac"), pweapon.adsFrac(), pweapon.adsZoomingIn()),
                                         world && world->playerOnTurret());
        const auto killcamView = killcamCamera(ctx, cam, 1.0f); // killcam: the killer's archived view
        if (killcamView && world->player())
            std::cout << "shot killcam: follows entity " << killcamView->killer << " weapon " << killcamView->weapon << ", spectatorclient "
                      << world->player()->obj->get("spectatorclient").toString() << ", last attacker "
                      << (world->player()->lastAttacker ? world->player()->lastAttacker->number : -1) << ", state "
                      << world->player()->obj->get("sessionstate").toString() << " archivetime " << world->player()->obj->get("archivetime").toString()
                      << " eye " << killcamView->eye[0] << " " << killcamView->eye[1] << " " << killcamView->eye[2] << " cam " << cam.pos.x << " " << cam.pos.y << "\n";
        fxRight = cam.right();
        fxUp = cross(cam.right(), cam.forward());
        // The per-element spawnRange / cullrange gate (0x485300): view origin and tan(40 deg) / tan(fovX / 2) (0x486dd0).
        fxSystem.viewOrigin = {cam.pos.x, cam.pos.y, cam.pos.z};
        fxSystem.setViewFov(cam.fovX43);
        fxSystem.viewValid = true;
        setFxFrustum(fxSystem, cam, float(width) / float(height));
        setFxFar(fxSystem, cam, (world ? world->clientFog.current(cgNowMs(ctx)) : game::FogParams{}), world ? world->cullDist() : 0.0f);
        if (const char* test = std::getenv("IW2_FX_TEST"); test && world) {
            // Debug: play an effect 150 units ahead and show it after IW2_FX_MS milliseconds.
            const float dist = std::getenv("IW2_FX_TEST_DIST") ? float(std::atof(std::getenv("IW2_FX_TEST_DIST"))) : 150.0f;
            const Vec3 at = cam.pos + cam.forward() * dist;
            const int64_t t0 = world->timeMs() - (std::getenv("IW2_FX_MS") ? std::atoi(std::getenv("IW2_FX_MS")) : 200); // [server time]
            fxSystem.play(efx(ctx, test), {at.x, at.y, at.z}, {0, 0, 1}, t0);
            // IW2_FX_STEP=<ms>: update the effects every <ms> from the play time to the shot, like client frames (element
            // updates such as emitFx and bounces then run with that frame time instead of one large step).
            if (const char* st = std::getenv("IW2_FX_STEP"); st && std::atoi(st) > 0)
                for (int64_t t = t0; t < cgNowMs(ctx); t += std::atoi(st)) (void)fxSystem.sprites(t);
        }
        if (const char* tt = std::getenv("IW2_TRACER_TEST"); tt && world) {
            // Debug: N tracer attempts (cg_tracerchance applies) from beside the view towards 1500 units ahead, aged IW2_FX_MS.
            const Vec3 from = cam.pos + cam.right() * 30.0f + Vec3{0, 0, -15.0f};
            const Vec3 to = cam.pos + cam.forward() * 1500.0f;
            for (int i = 0; i < std::atoi(tt); ++i)
                fxSystem.addTracer({from.x, from.y, from.z}, {to.x, to.y + float(i) * 10.0f, to.z}, world->timeMs() - (std::getenv("IW2_FX_MS") ? std::atoi(std::getenv("IW2_FX_MS")) : 100)); // [server time]
        }
        if (const char* as = std::getenv("IW2_AIM_SPREAD")) hudAimSpread = float(std::atof(as)); // debug: aim spread for the shot
        // Pose the view model before the effects are drawn, as the live loop does (plays a pending view flash, refreshes the
        // tag the bolted particles follow).
        std::vector<DrawItem> shotVmItems;
        if (!(world && world->playerOnTurret()) && !(world && scopeAlpha(ctx) > 0)) addViewModel(ctx, shotVmItems, cam);
        else if ((viewFlash->pending || viewFlash->brassPending) && !(world && world->playerOnTurret())) {
            std::vector<DrawItem> scratch;
            addViewModel(ctx, scratch, cam, false);
        }
        if (killcamView) {
            shotVmItems.clear();
            addKillcamViewModel(ctx, shotVmItems, cam, *killcamView);
        }
        auto shotItems = killcamView ? gatherKillcamItems(ctx, cam, 1.0f) : gatherItems(ctx, cam);
        shotItems.insert(shotItems.end(), shotVmItems.begin(), shotVmItems.end());
        std::function<void()> shotBodyStep;
        if (!killcamView) { // r_enhPlayerShadow: the shadow-only body under the shot's eye, standing (crouched / prone with --stance)
            ShadowBodyInput sb;
            sb.viewHeightTarget = int(shotViewHeight);
            sb.ground = {cam.pos.x, cam.pos.y, cam.pos.z - float(sb.viewHeightTarget)};
            sb.yaw = cam.yaw, sb.pitch = cam.pitch;
            // Debug: IW2_SHOT_BODY_MOVE=<forward>,<right> (units per second, default none) and IW2_SHOT_BODY_SECONDS (default 1): the
            // body moves that way for that long, stepped at 60 Hz of render time before the shot, so the shot shows a walking pose.
            if (const char* mvs = std::getenv("IW2_SHOT_BODY_MOVE")) {
                float fwd = 0, rgt = 0;
                std::sscanf(mvs, "%f,%f", &fwd, &rgt);
                const float yr = cam.yaw * float(M_PI) / 180.0f;
                sb.vx = fwd * std::cos(yr) + rgt * std::sin(yr), sb.vy = fwd * std::sin(yr) - rgt * std::cos(yr);
            }
            const float bodySeconds = std::getenv("IW2_SHOT_BODY_SECONDS") ? std::stof(std::getenv("IW2_SHOT_BODY_SECONDS")) : 1.0f;
            const int64_t bodyEnd = cgNowMs(ctx) + int64_t(bodySeconds * 1000.0f);
            for (int64_t t = cgNowMs(ctx); t < bodyEnd; t += 16) sb.renderMs = t, (void)updateShadowBody(ctx, sb);
            sb.renderMs = bodyEnd;
            addShadowBody(ctx, sb);
            // IW2_BENCH frames and the shot after them: the body goes on in render time (16 ms per frame), so the frames show it moving.
            shotBodyStep = [&, sb]() mutable { sb.renderMs += 16, sb.ground = {cam.pos.x, cam.pos.y, cam.pos.z - float(sb.viewHeightTarget)}, sb.yaw = cam.yaw, addShadowBody(ctx, sb); };
        }
        std::cout << "effect particles: " << fxSystem.count() << "\n";
        for (const auto& l : fxSystem.lights()) std::cout << "fx light " << l.origin[0] << "," << l.origin[1] << "," << l.origin[2] << " radius " << l.radius << " rgb " << l.rgb[0] << "," << l.rgb[1] << "," << l.rgb[2] << "\n"; // dynamic lights submitted this frame (not rendered yet)
        if (atExitMarks) std::cout << "marks: " << scene.marks.marks().size() << "\n";
        updateWaterMaps(scene, dev, world ? float(cgNowMs(ctx)) / 1000.0f : 0.0f);
        renderer.fog = (world ? world->clientFog.consts(cgNowMs(ctx)) : game::FogConsts{});
        std::cout << "fog: " << game::fogSummary(renderer.fog) << "\n"; // the scene's fog as drawn (tests/iw2view_fog.sh)
        renderer.farDist = rendererFarDist(ctx);
        applyTextureFilter(renderer);
        renderer.dlights.clear(); for (const auto& d : selectDlights(fxSystem.lights(), cam.pos, dlightLimitFrom(uiCvars), fxSystem.viewPlanes)) renderer.dlights.push_back({{d[0], d[1], d[2]}, d[3], {d[4], d[5], d[6]}});
        hudKillcam = killcamView;
        forcedBlur = std::max(forcedBlur, worldMenuBlur(ctx));
        renderer.gamma = gammaFrom(uiCvars), renderer.zFeather = zFeatherFrom(uiCvars), lodDvarsFrom(uiCvars, renderer.lodScaleDvar, renderer.lodBiasDvar);
        renderer.renderTimeMs = world ? cgNowMs(ctx) : 0;
        renderer.adsFrac = pweapon.adsFrac(); // enhanced depth of field while aiming (--ads)
        // IW2_BENCH=N (docs/debug-flags.md): draws the shot's frame N times into an offscreen target, each one gathered again
        // (entity skinning, culls) and waited for on the GPU, and prints the median times and what was submitted.
        if (const char* bn = std::getenv("IW2_BENCH"); bn && std::atoi(bn) > 0) {
            const int n = std::atoi(bn);
            if (const char* bf = std::getenv("IW2_BENCH_FOV")) cam.fovX43 = float(std::atof(bf)); // the 4:3 field of view of the bench frames
            SDL_GPUTextureCreateInfo ti{};
            ti.type = SDL_GPU_TEXTURETYPE_2D;
            ti.format = renderer.edrOut ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
            ti.width = width;
            ti.height = height;
            ti.layer_count_or_depth = 1;
            ti.num_levels = 1;
            SDL_GPUTexture* benchTarget = SDL_CreateGPUTexture(dev, &ti);
            if (!benchTarget) sdlFail("bench target");
            const std::vector<Quad2D> benchHud = std::getenv("IW2_NO_HUD") ? std::vector<Quad2D>{} : buildHud(ctx, width, height, cam);
            std::vector<double> gatherMs, encodeMs, gpuMs, totalMs;
            for (int i = 0; i < n; ++i) {
                static std::map<std::string, std::pair<int, uint64_t>> byName;
                byName.clear();
                g_skinStats = {};
                if (std::getenv("IW2_BENCH_SKINLIST")) g_skinStats.byName = &byName;
                if (const char* bt = std::getenv("IW2_BENCH_TURN")) cam.yaw += float(std::atof(bt)); // debug: turn the camera every bench frame
                if (const char* bs = std::getenv("IW2_BENCH_STEP")) { // debug: move the camera (and the shadow body under it) every bench frame
                    float d[3] = {0, 0, 0};
                    std::sscanf(bs, "%f,%f,%f", &d[0], &d[1], &d[2]);
                    cam.pos.x += d[0], cam.pos.y += d[1], cam.pos.z += d[2];
                }
                const uint64_t t0 = SDL_GetTicksNS();
                if (shotBodyStep) shotBodyStep();
                auto benchItems = killcamView ? gatherKillcamItems(ctx, cam, 1.0f) : gatherItems(ctx, cam);
                benchItems.insert(benchItems.end(), shotVmItems.begin(), shotVmItems.end());
                const uint64_t t1 = SDL_GetTicksNS();
                renderer.stats = {};
                SDL_GPUCommandBuffer* bcmd = SDL_AcquireGPUCommandBuffer(dev);
                renderer.draw(bcmd, benchTarget, width, height, scene, cam, benchItems, benchHud, forcedBlur);
                SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(bcmd);
                const uint64_t t2 = SDL_GetTicksNS();
                SDL_WaitForGPUFences(dev, true, &fence, 1);
                SDL_ReleaseGPUFence(dev, fence);
                const uint64_t t3 = SDL_GetTicksNS();
                if (std::getenv("IW2_DYNRES_BENCH")) renderer.dynResTick(60.0f); // debug: dynamic resolution moves during the bench
                gatherMs.push_back(double(t1 - t0) * 1e-6);
                encodeMs.push_back(double(t2 - t1) * 1e-6);
                gpuMs.push_back(double(t3 - t2) * 1e-6);
                totalMs.push_back(double(t3 - t0) * 1e-6);
            }
            // IW2_BENCH_GPU=M: then M frames of the same items encoded and submitted back to back, waited for once at the end, so the GPU
            // stays busy at full clock: the mean time per frame is the GPU-bound frame time (or the encode time when that is larger).
            double gpuBoundMs = 0.0;
            if (const char* bg = std::getenv("IW2_BENCH_GPU"); bg && std::atoi(bg) > 0) {
                const int m = std::atoi(bg);
                if (shotBodyStep) shotBodyStep();
                auto benchItems = killcamView ? gatherKillcamItems(ctx, cam, 1.0f) : gatherItems(ctx, cam);
                benchItems.insert(benchItems.end(), shotVmItems.begin(), shotVmItems.end());
                const uint64_t g0 = SDL_GetTicksNS();
                SDL_GPUFence* last = nullptr;
                for (int i = 0; i < m; ++i) {
                    SDL_GPUCommandBuffer* bcmd = SDL_AcquireGPUCommandBuffer(dev);
                    renderer.draw(bcmd, benchTarget, width, height, scene, cam, benchItems, benchHud, forcedBlur);
                    if (i + 1 < m) SDL_SubmitGPUCommandBuffer(bcmd);
                    else last = SDL_SubmitGPUCommandBufferAndAcquireFence(bcmd);
                }
                SDL_WaitForGPUFences(dev, true, &last, 1);
                SDL_ReleaseGPUFence(dev, last);
                gpuBoundMs = double(SDL_GetTicksNS() - g0) * 1e-6 / double(m);
            }
            SDL_ReleaseGPUTexture(dev, benchTarget);
            if (gpuBoundMs > 0.0) std::printf("bench: gpu-bound %.2f ms per frame\n", gpuBoundMs);
            if (g_skinStats.byName)
                for (const auto& [nm, cv] : *g_skinStats.byName) std::printf("bench skinned %s x%d %llu vertices\n", nm.c_str(), cv.first, static_cast<unsigned long long>(cv.second));
            auto median = [](std::vector<double> v) { std::sort(v.begin(), v.end()); return v[v.size() / 2]; };
            std::printf("bench: %d frames %ux%u cam %.1f,%.1f,%.1f yaw %.1f pitch %.1f fov %.1f: total %.2f ms (gather %.2f, encode %.2f, gpu wait %.2f), "
                        "%llu draws, %llu triangles (floatz %llu, lit %llu, %zu dlights %llu), %zu items, skinned %llu models %llu vertices\n", n, width, height, double(cam.pos.x), double(cam.pos.y), double(cam.pos.z), double(cam.yaw),
                        double(cam.pitch), double(cam.fovX43), median(totalMs), median(gatherMs), median(encodeMs), median(gpuMs),
                        static_cast<unsigned long long>(renderer.stats.draws), static_cast<unsigned long long>(renderer.stats.triangles),
                        static_cast<unsigned long long>(renderer.stats.phaseTriangles[1]), static_cast<unsigned long long>(renderer.stats.phaseTriangles[2]),
                        renderer.dlights.size(), static_cast<unsigned long long>(renderer.stats.phaseTriangles[3]), shotItems.size(),
                        static_cast<unsigned long long>(g_skinStats.models), static_cast<unsigned long long>(g_skinStats.vertices));
            std::printf("bench: cull: %u / %u world soups, %u / %u static models drawn (%u beyond their LOD distance), camera cell %d, %d cell "
                        "visits, %d portals taken, far %.0f\n", renderer.cullStats.soupsVisible, renderer.cullStats.soups, renderer.cullStats.modelsVisible,
                        renderer.cullStats.models, renderer.cullStats.modelsBeyond, renderer.cullStats.cell, renderer.cullStats.visits,
                        renderer.cullStats.portals, double(renderer.farDist));
            if (renderer.enh.enabled)
                std::printf("bench: enhanced: %d shadow casters (%u triangles per cascade set), %d items with a light-grid lattice (%d points), "
                            "%d world cascades re-rendered in the last frame\n",
                            renderer.enhStats.casters, renderer.enhStats.casterTriangles, renderer.enhStats.latticeItems, renderer.enhStats.latticePoints,
                            renderer.enhStats.cascadeRenders);
        }
        screenshot(dev, renderer, scene, cam, width, height, shot, shotItems, std::getenv("IW2_NO_HUD") ? std::vector<Quad2D>{} : buildHud(ctx, width, height, cam), forcedBlur); // IW2_NO_HUD: debug, no script HUD / fade
        if (std::getenv("IW2_ENH_NANCHECK")) // the non-finite guard's count of the shot's own frame (it was waited for)
            std::cout << "nan check final: " << renderer.enhNanCountNow() << " non-finite pixels, " << renderer.nanResets << " history resets\n";
        Uploader::releasePool(dev);
        SDL_DestroyGPUDevice(dev);
        SDL_Quit();
        return 0;
    }
    return std::nullopt;
}

} // namespace iw2view
