// iw2view: fly through a single-player map with its textures and lightmaps (SDL3 GPU / Metal).
//
//   iw2view <main-dir> <map-name> [--shot out.png] [--pos x,y,z] [--yaw deg] [--pitch deg]
//           [--size WxH] [--lm-scale s] [--lm-weights a,b,c,d] [--sim-seconds s] [--use]
//
// Controls: the game's own bindings from default.cfg (W/A/S/D move, mouse look, MOUSE1 fire, MOUSE2 toggleads,
// R reload, F use, SHIFT melee / hold breath, G or MOUSE3 frag, 4 smoke, 1/2 next weapon, SPACE stand up / jump,
// C crouch, CTRL prone, Q/E lean). Viewer keys: V toggles walk/fly (fly: Space up, C down, Shift faster),
// L fullbright, P prints the camera position, Esc quits.
//
// The source is split by responsibility:
//   view_common.h      the includes every unit shares
//   gfx_types.h        vectors, camera, GPU uploader, batch / material types, Scene
//   scene.h/.cpp       loading a level into a Scene, its models, the lighting re-bake
//   renderer.h         draw items and the Renderer's declaration; renderer.cpp (setup, targets, captures), renderer_draw.cpp
//                      (the frame), renderer_runtime.cpp (dynamic resolution, GPU errors, ray tracing scene), renderer_enhanced.cpp
//   appstart.h/.cpp    the app start (game folder), key names, the dedicated console, the session log header
//   main.cpp           main(): the arguments, the order of the setup steps, the window and the frame loop
//   client_state.h     what main() keeps (LaunchOptions, ClientState by area, one FrameState per frame) and the functions over it;
//                      client_types.h: their types. A function binds the state it uses to local references at its top.
//   client_*.cpp       setup, draw items, console, join, front end, commands, HUD, the --shot run, the window's movies and
//                      resets (client_session.cpp) and the phases of the frame loop (client_loop_*.cpp)

#include "view_common.h"
#include "gfx_types.h"
#include "scene.h"
#include "renderer.h"
#include "appstart.h"
#include "client_state.h"

using namespace iw2;
using namespace iw2view;

int main(int argc, char** argv) {
    LaunchOptions opt;
    std::setvbuf(stdout, nullptr, _IOLBF, 0); // line-buffered, so a log written to a file is current while playing
    startClientLog(argc, argv);
    [[maybe_unused]] auto& args = opt.args;
    [[maybe_unused]] auto& shot = opt.shot;
    [[maybe_unused]] auto& pos = opt.pos;
    [[maybe_unused]] auto& yaw = opt.yaw;
    [[maybe_unused]] auto& pitch = opt.pitch;
    [[maybe_unused]] auto& width = opt.width = 1600;
    [[maybe_unused]] auto& height = opt.height = 900;
    [[maybe_unused]] auto& walkSeconds = opt.walkSeconds = 0;
    [[maybe_unused]] auto& simSeconds = opt.simSeconds = 0;
    [[maybe_unused]] auto& fireSeconds = opt.fireSeconds = 0;
    [[maybe_unused]] auto& atExitMarks = opt.atExitMarks = false;
    [[maybe_unused]] auto& forcedBlur = opt.forcedBlur = 0; // --blur N: force the composed blur radius (debug)
    [[maybe_unused]] auto& shootMarks = opt.shootMarks = 0; // --shoot N: with --shot, the player fires N bullets along the view (fanned 1° apart) before the shot
    [[maybe_unused]] auto& audioOn = opt.audioOn = true;
    bool skipIntro = false; // --no-intro: no start-up movies in the front end
    [[maybe_unused]] auto& menuMode = opt.menuMode = false; // --menu: start in the front end (main menu) without a level
    [[maybe_unused]] auto& shotViewHeight = opt.shotViewHeight = 60;
    [[maybe_unused]] auto& shotLean = opt.shotLean = 0;
    [[maybe_unused]] auto& shotAds = opt.shotAds = false;
    [[maybe_unused]] auto& pendingF10 = opt.pendingF10 = false; // F10: god -> demigod -> off through the cheat commands
    [[maybe_unused]] auto& pendingGod = opt.pendingGod = false;
    [[maybe_unused]] auto& pendingDemigod = opt.pendingDemigod = false;
    [[maybe_unused]] auto& pendingNotarget = opt.pendingNotarget = false; // --god / --demigod / --notarget, F10 = god: the cheat commands (0x4e9f90 / 0x4ea030 / 0x4ea0d0; need sv_cheats)
    [[maybe_unused]] auto& pendingNoclip = opt.pendingNoclip = false;
    [[maybe_unused]] auto& pendingUfo = opt.pendingUfo = false; // --noclip / --ufo: the cheat commands run once when the level is up (need sv_cheats)
    [[maybe_unused]] auto& shotUse = opt.shotUse = false; // --shot: press F (+activate) after the simulated seconds
    [[maybe_unused]] auto& language = opt.language; // empty: detected from the localized_<language>_*.iwd packs in the game directory (see below)
    [[maybe_unused]] auto& scripts = opt.scripts = true;
    std::string connectAddr; // +connect host[:port]: join a network game (docs/spec/net.md section 10)
    [[maybe_unused]] auto& spawnAll = opt.spawnAll = false;
    std::string homeFlag; // --home <dir>: the folder for profiles, saves and screenshots (src/ui/userhome.h)
    [[maybe_unused]] auto& extraCvars = opt.extraCvars; // --cvar name=value (e.g. start=ride)
    [[maybe_unused]] auto& rideDrive = opt.rideDrive; // --ride F,R: with --shot, drive the player's vehicle (forward, right in -1..1) after --ride-after
    [[maybe_unused]] auto& rideAfter = opt.rideAfter = 0;
    [[maybe_unused]] auto& rideButtons = opt.rideButtons = 0; // --ride-fire sets the attack button
    [[maybe_unused]] auto& followVehicle = opt.followVehicle = -2; // -2 off, -1 list only, N the Nth entity with vehicle state
    [[maybe_unused]] auto& followDist = opt.followDist = 400.0f;
    [[maybe_unused]] auto& followYaw = opt.followYaw = 180.0f;
    [[maybe_unused]] auto& followPitch = opt.followPitch = 12.0f;
    [[maybe_unused]] auto& forceTurret = opt.forceTurret;
    [[maybe_unused]] auto& forceJolt = opt.forceJolt;
    [[maybe_unused]] auto& renderer = opt.renderer;
    // No arguments (or only the -psn_ argument older macOS versions pass to apps): the app start (appStartup above).
    [[maybe_unused]] auto& app = opt.app;
    // Options only (`open OpenIW2.app --args --cvar sv_cheats=1`) also take the app start; the options are parsed below.
    const bool optionsOnly = argc >= 2 && std::string(argv[1]).rfind("--", 0) == 0;
    if (argc == 1 || (argc == 2 && std::string(argv[1]).rfind("-psn_", 0) == 0) || optionsOnly) {
        app.emplace();
        if (!appStartup(*app)) { SDL_Quit(); return 0; }
        args = {app->mainDir};
        language = app->language;
        menuMode = true;
        if (app->width && app->height) width = app->width, height = app->height;
        if (!optionsOnly) argc = 1;
    }
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + a);
            return argv[++i];
        };
        try {
            if (a == "--shot") shot = next();
            else if (a == "--follow-vehicle") followVehicle = std::stoi(next()); // debug: the shot is taken from behind vehicle N
            else if (a == "--cvar") { const std::string kv = next(); const auto eq = kv.find('='); extraCvars.emplace_back(kv.substr(0, eq), eq == std::string::npos ? "1" : kv.substr(eq + 1)); }
            else if (a == "--ride") { auto v = parseFloats(next()); rideDrive = {v.at(0), v.at(1)}; }
            else if (a == "--ride-after") rideAfter = std::stof(next());
            else if (a == "--ride-fire") rideButtons = 1;
            else if (a == "--follow-pitch") followPitch = std::stof(next());
            else if (a == "--force-turret") { auto v = parseFloats(next()); forceTurret = {v.at(0), v.at(1)}; } // debug: pitch,yaw of every vehicle
            else if (a == "--force-jolt") { auto v = parseFloats(next()); forceJolt = {v.at(0), v.at(1)}; } // debug: tag_body pitch,roll
            else if (a == "--follow-dist") followDist = std::stof(next());
            else if (a == "--follow-yaw") followYaw = std::stof(next()); // degrees added to the vehicle yaw (orbit)
            else if (a == "--pos") { auto v = parseFloats(next()); pos = Vec3{v.at(0), v.at(1), v.at(2)}; }
            else if (a == "--yaw") yaw = std::stof(next());
            else if (a == "--pitch") pitch = std::stof(next());
            else if (a == "--size") { const std::string s = next(); width = uint32_t(std::stoul(s)); height = uint32_t(std::stoul(s.substr(s.find('x') + 1))); }
            else if (a == "--lm-scale") renderer.lmScale = std::stof(next());
            else if (a == "--walk-seconds") walkSeconds = std::stof(next());
            else if (a == "--sim-seconds") simSeconds = std::stof(next());
            else if (a == "--fire-seconds") fireSeconds = std::stof(next());
            else if (a == "--blur") forcedBlur = std::stof(next());
            else if (a == "--shoot") shootMarks = std::stoi(next());
            else if (a == "--no-audio") audioOn = false;
            else if (a == "--god") pendingGod = true;
            else if (a == "--demigod") pendingDemigod = true;
            else if (a == "--notarget") pendingNotarget = true;
            else if (a == "--noclip") pendingNoclip = true;
            else if (a == "--ufo") pendingUfo = true;
            else if (a == "--stance") { const std::string st = next(); shotViewHeight = st == "prone" ? 11.0f : st == "crouch" ? 40.0f : 60.0f; }
            else if (a == "--ads") shotAds = true;
            else if (a == "--use") shotUse = true;
            else if (a == "--lean") shotLean = std::stof(next());
            else if (a == "--language") language = next();
            else if (a == "--no-scripts") scripts = false;
            else if (a == "--menu") menuMode = true;
            else if (a == "--home") homeFlag = next();
            else if (a == "+connect" || a == "--connect") connectAddr = next();
            else if (a == "--no-intro") skipIntro = true;
            else if (a == "--spawn-all") spawnAll = true;
            else if (a == "--lm-weights") { auto v = parseFloats(next()); for (int k = 0; k < 4; ++k) renderer.lmWeights[k] = v.at(size_t(k)); }
            else args.push_back(a);
        } catch (const std::exception& e) {
            std::cerr << "error: " << e.what() << "\n";
            return 2;
        }
    }
    if (args.size() < (menuMode || !connectAddr.empty() ? 1u : 2u)) {
        std::cerr << "usage: iw2view <main-dir> <map-name> [--shot out.png] [--pos x,y,z] [--yaw d] [--pitch d] [--size WxH]\n";
        return 2;
    }
    if (const std::string e = fs::mainDirError(args[0]); !e.empty()) { // a command-line path is not checked by the app start
        std::cerr << "iw2view: error: " << e << "\n";
        SDL_Quit();
        return 1;
    }
    // The user home (src/ui/userhome.h): --home, IW2_HOME, a temporary one for a shot or a bench, else the normal folder. A test
    // or bench run thus never reads or changes the player's profile, saves or screenshots.
    std::optional<ui::TemporaryHome> tempHome;
    [[maybe_unused]] auto& homeDir = opt.homeDir;
    [[maybe_unused]] auto& homeChosen = opt.homeChosen = false; // --home, IW2_HOME or a temporary home: saves go there too
    {
        ui::HomeChoice hc = ui::chooseHome(homeFlag, std::getenv("IW2_HOME"), !shot.empty(), app ? app->pref : commandLineBase(args[0]));
        try {
            if (hc.source == ui::HomeSource::Temporary) hc.dir = tempHome.emplace().dir();
        } catch (const std::exception& e) {
            std::cerr << "iw2view: error: " << e.what() << "\n";
            SDL_Quit();
            return 1;
        }
        homeDir = hc.dir;
        homeChosen = hc.source != ui::HomeSource::Normal;
        if (hc.source != ui::HomeSource::Normal) std::cout << "home (" << ui::homeSourceName(hc.source) << "): " << homeDir.string() << "\n";
    }

    // Network client (docs/spec/net.md section 10): the handshake runs before the level loads; the gamestate names the map.
    [[maybe_unused]] auto& netClient = opt.netClient;
    [[maybe_unused]] auto& remoteView = opt.remoteView;
    // IW2_NET_TRACE / IW2_FRAME_TRACE (docs/debug-flags.md): the frame's start (real microseconds) and the client time its
    // snapshot pair was taken at; the swapchain wait and the whole length of the previous frame.
    [[maybe_unused]] auto& netTraceFrameUs = opt.netTraceFrameUs = 0;
    [[maybe_unused]] auto& netTracePrevWaitUs = opt.netTracePrevWaitUs = 0;
    [[maybe_unused]] auto& netTracePrevFrameUs = opt.netTracePrevFrameUs = 0;
    [[maybe_unused]] auto& netTraceClock = opt.netTraceClock = 0;
    [[maybe_unused]] auto& netDrawnTime = opt.netDrawnTime = 0; // the drawn time of the network client's frame (GameClient::drawTime)
    // Network killcam: the followed client's view between the drawn snapshots (RemoteView::killcamView), for the view
    // model and the HUD as in the local killcam.
    [[maybe_unused]] auto& netKillcam = opt.netKillcam;
    [[maybe_unused]] auto& lanBrowser = opt.lanBrowser;
    // A refused or lost connection (docs/spec/net.md section 14): back to the MP main menu with error_popmenu.
    [[maybe_unused]] auto& netError = opt.netError;
    [[maybe_unused]] auto& netConnection = opt.netConnection = 0; // counts the connections: per-connection state is keyed by it, not by the client's address
    if (!connectAddr.empty()) {
        net::NetAddress to;
        const bool resolved = net::resolveBlocking(connectAddr, to, net::kDefaultPort, net::Resolver::kTimeoutMs); // docs/spec/mp-ui.md "Addresses and name lookup"
        if (!resolved) {
            std::cerr << "error: bad address " << connectAddr << "\n";
            netError = netgame::errorDialog(false, "\x14" "EXE_BADSERVERADDRESS");
            menuMode = true;
        }
        else {
        netClient = std::make_unique<net::GameClient>();
        ++netConnection;
        netClient->name = ui::profilePlayerName(homeDir / "players", "");
        if (const char* n = std::getenv("IW2_NET_NAME")) netClient->name = n;
        for (const auto& [k, v] : extraCvars) if (k == "password") netClient->password = v; // --cvar password=...
        if (!netClient->connect(to, netNowMs())) {
            std::cerr << "error: " << netClient->error << "\n";
            return 1;
        }
        std::cout << "connecting to " << connectAddr << "\n";
        netClient->waitForHandshake(netNowMs, 20);
        if (netClient->state() == net::ClientState::Disconnected) {
            std::cerr << "error: " << netClient->error << "\n";
            log::Event("net") << "connect failed: " << netClient->error; // event lines (docs/logging.md)
            netError = netgame::errorDialog(netClient->dropFromServer, netClient->dropReason);
            netClient.reset();
            menuMode = true;
        }
        }
    }
    if (netClient) {
        const std::string map = net::infoValueForKey(netClient->configstrings[0], "mapname");
        std::cout << "connected as client " << netClient->clientNum << ", map " << map << "\n";
        log::Event("net") << "connected as client " << netClient->clientNum << ", map " << map;
        args.resize(1);
        args.push_back("mp/" + map);
        menuMode = false;
    }

    try {
        ClientState ctx{opt};
        [[maybe_unused]] auto& vfs = ctx.session.vfs;
        vfs.mountDirectory(args[0]);
        setupSession(ctx);
        setupItems(ctx);
        setupConsole(ctx);
        setupJoin(ctx);
        setupFrontEnd(ctx);
        setupCommands(ctx);
        setupHudText(ctx);
        setupHud(ctx);
        if (const std::optional<int> done = runShot(ctx)) return *done;
        auto& mixer = *ctx.setup.mixer;
        auto& audioStream = ctx.setup.audioStream;
        auto& dev = ctx.setup.dev;
        auto& dedicatedStart = ctx.setup.dedicatedStart;
        auto& world = ctx.setup.world;
        auto& listenServer = ctx.setup.listenServer;
        auto& clientSnd = ctx.setup.clientSnd;
        auto& renderFrameNo = ctx.setup.renderFrameNo;
        auto& menuLoopHandle = ctx.console.menuLoopHandle;
        auto& frontStack = *ctx.frontend.frontStack;
        auto& cam = ctx.hud.cam;
        [[maybe_unused]] auto& window = ctx.window.window = SDL_CreateWindow(app ? "OpenIW2" : ("iw2view - " + (menuMode ? std::string("menu") : args[1])).c_str(), int(width), int(height),
                                              SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!window) sdlFail("SDL_CreateWindow");
        logDisplay(window, language);
        if (!SDL_ClaimWindowForGPUDevice(dev, window)) sdlFail("SDL_ClaimWindowForGPUDevice");
        renderer.enh = enhancedSettings(ctx);
        // Enhanced mode with r_enhEdr: an extended linear swapchain where the system offers one (docs/render-enhanced.md "EDR output").
        [[maybe_unused]] auto& composition = ctx.window.composition = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
        if (renderer.enh.enabled && renderer.enh.edr &&
            SDL_WindowSupportsGPUSwapchainComposition(dev, window, SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR) &&
            SDL_SetGPUSwapchainParameters(dev, window, SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR, SDL_GPU_PRESENTMODE_VSYNC)) {
            composition = SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR;
            renderer.edrOut = true;
        }
        if (renderer.enh.enabled)
            std::cout << "enhanced rendering: preset " << renderer.enh.preset << ", sun shadows " << renderer.enh.sunShadows << ", MetalFX "
                      << (renderer.enh.metalFx ? "on" : "off") << ", output " << (renderer.edrOut ? "EDR" : "SDR") << "\n";
        renderer.init(dev, SDL_GetGPUSwapchainTextureFormat(dev, window), aaSamples(ctx));
        if (renderer.enh.enabled) std::cout << "scene samples: " << renderer.sceneSamples << "\n";
        SDL_SetWindowRelativeMouseMode(window, true);

        if (menuMode) frontStack.open("main"); // UI_SetActiveMenu(MAIN) opens "main" (0x4c6520)
        [[maybe_unused]] auto& last = ctx.window.last = SDL_GetTicksNS();
        [[maybe_unused]] auto& running = ctx.window.running = true;
        [[maybe_unused]] auto& walk = ctx.window.walk = true;
        [[maybe_unused]] auto& prevButtons = ctx.window.prevButtons = 0;
        [[maybe_unused]] auto& lastWeaponCycleMs = ctx.window.lastWeaponCycleMs = 0; // 0xf796e4, zeroed by CG_Init on every map load
        [[maybe_unused]] auto& cgOffhand = ctx.window.cgOffhand; // 0xf79700: the offhand as of the last frame, which a pickup event still sees
        [[maybe_unused]] auto& gameClock = ctx.window.gameClock = 0;
        // The camera of a player placed by a link or a vehicle is drawn interpolated like the entities (they lag one server frame): the
        // player origin before the last server frame and whether the camera follows the link this frame. TODO(spec): [no original rule found yet] the original's rule.
        [[maybe_unused]] auto& prevPlayerO = ctx.window.prevPlayerO = script::Vec3{0, 0, 0};
        // The view turn a player link made in the last server frame, shown over the server interval (linkview.h).
        [[maybe_unused]] auto& linkView = ctx.window.linkView;
        [[maybe_unused]] auto& camLinkLerp = ctx.window.camLinkLerp = false;
        [[maybe_unused]] auto& camLinkHeight = ctx.window.camLinkHeight = 60.0f;
        [[maybe_unused]] auto& ps = ctx.window.ps;
        [[maybe_unused]] auto& playerWatch = ctx.window.playerWatch; // event lines of the own player (docs/logging.md), afresh for each level
        ps.origin = {cam.pos.x, cam.pos.y, cam.pos.z - 60.0f + 8.0f};
        game::markSpawned(ps);
        [[maybe_unused]] auto& wasDead = ctx.window.wasDead = false;
        [[maybe_unused]] auto& bobAngles = ctx.window.bobAngles = std::array<float, 2>{0, 0};
        [[maybe_unused]] auto& deadYaw = ctx.window.deadYaw = 0;
        [[maybe_unused]] auto& deadPitch = ctx.window.deadPitch = 0;
        [[maybe_unused]] auto& moveRecorder = ctx.window.moveRecorder;
        [[maybe_unused]] auto& fellOut = ctx.window.fellOut = false;
        [[maybe_unused]] auto& prevBody = ctx.window.prevBody;
        [[maybe_unused]] auto& havePrevBody = ctx.window.havePrevBody = false;
        // The driven vehicle's body axes at the previous server frame (set with prevPlayerO): the client draws the vehicle and
        // the player from the two last snapshots by the frame fraction (CG_InterpolatePlayerState 0x4b9940, entity lerp
        // 0x4a4c10), so the driver's view origin and body turn are interpolated too instead of stepping at 20 Hz.
        [[maybe_unused]] auto& tickBodyPrev = ctx.window.tickBodyPrev;
        [[maybe_unused]] auto& haveTickBodyPrev = ctx.window.haveTickBodyPrev = false;
        [[maybe_unused]] const auto& mp = ctx.window.mp;
        [[maybe_unused]] auto& mantleAnims = ctx.window.mantleAnims;
        for (int i = 1; i < 11; ++i) mantleAnims.anims[size_t(i)] = viewAnim(vfs, game::mantleAnimName(i));
        netgame::setMantleAnims(mantleAnims.loaded() ? &mantleAnims : nullptr); // the network prediction climbs like the server
        // Cinematic playback (docs/spec/video.md), modelled on CL_PlayCinematic_f (0x49e690) and the per-frame run (0x49dcc0): modal; the
        // movie fills the 640x480 area (letterbox: y 105, height 270, 0x49e722); the clock is wall time with frozen hitches (a frame delta
        // over 100 ms moves the start time, 0x49dd91), the shown frame is elapsed * fps / 1000 and late frames are decoded and dropped;
        // audio is queued when its frame is decoded. Any key or mouse button skips it when skippable (`cinematic` sets the skippable
        // byte 0x59a0d0, `unskippablecinematic` clears it). `loop` restarts it at the end (the command's flag '2', 0x49ded8).
        // Returns false when the window was closed.
        // The client's stop-all (0x444730 with flags 0, docs/spec/sound.md "Stopping sounds"); defined once the voice handles exist.
        [[maybe_unused]] auto& stopAllSounds = ctx.window.stopAllSounds;
        [[maybe_unused]] auto& shockEnd = ctx.window.shockEnd; // shellshock_end / shellshock_end_abort (0x4b1f90, 0x4b1e90)
        // Hold-breath sounds (0x4b6840) and the hold_breath channel volumes (cgame registration 0x4a3140 loads
        // shock/hold_breath.shock into record 16, 0xf5741c; its volumes drive sound volume slot 2 via 0x4b6700).
        [[maybe_unused]] auto& breathSnd = ctx.window.breathSnd;
        [[maybe_unused]] auto& holdBreathRec = ctx.window.holdBreathRec;
        // Sound volume slot 1 (setchannelvol, docs/spec/campaign.md "Victory screen"): the channel volumes of shock/victoryscreen.shock,
        // reached linearly over `ms` (slot fade 0x4431f0: a per-channel step of (target - current output) / max(ms, 1), advanced by the elapsed ms and clamped at the target; the start is the current output of the highest slot, which is full volume here).
        [[maybe_unused]] auto& volSlots = ctx.window.volSlots; // slot 1 doubles as the victory-screen volume (cleared on level load, 0x444730)
        [[maybe_unused]] auto& victoryVol = ctx.window.victoryVol;
        // 0x444730 with flags 0: every voice, the music and both ambient slots included, ends at once; reverb layers 1 and 2 and the
        // volume slots 1..4 are cleared. The handles the client code holds for those voices go with them.
        stopAllSounds = [&] {
            clientSnd.stopAll(mixer); // Mixer::stopAll(0) and the handles of the music, ambient, shell shock and heartbeat voices
            volSlots.clearAll();
            menuLoopHandle = 0;
            frontStack.soundsStopped();
        };
        if (const auto hb = vfs.read("shock/hold_breath.shock")) holdBreathRec = game::parseShockFile(std::string(hb->begin(), hb->end()));
        else std::cerr << "Couldn't find shock file [hold_breath.shock]\n"; // 0x57e240 (the exe then raises an error)
        [[maybe_unused]] auto& frameDt = ctx.window.frameDt = 0.016f; // last frame time, for the shell shock mouse speed limit
        [[maybe_unused]] auto& mouseAccX = ctx.window.mouseAccX = 0;
        [[maybe_unused]] auto& mouseAccY = ctx.window.mouseAccY = 0;
        [[maybe_unused]] auto& mousePrevX = ctx.window.mousePrevX = 0;
        [[maybe_unused]] auto& mousePrevY = ctx.window.mousePrevY = 0; // CL_MouseMove slots (0x621538 / 0x621540)
        [[maybe_unused]] auto& fpsSince = ctx.window.fpsSince = SDL_GetTicksNS();
        [[maybe_unused]] auto& fpsFrames = ctx.window.fpsFrames = 0;
        if (const char* mv = std::getenv("IW2_PLAY_CINEMATIC")) { // debug: play video/<name>.roq (e.g. "iw_logo" or "legal!" for unskippable) first
            std::string n = mv;
            const bool unskippable = !n.empty() && n.back() == '!';
            if (unskippable) n.pop_back();
            playCinematic(ctx, n, !unskippable, std::getenv("IW2_CINEMATIC_LETTERBOX") != nullptr, std::getenv("IW2_CINEMATIC_LOOP") != nullptr);
        }
        // Start-up movie chain of the front end (Com_Init 0x42dee0, 0x42e7d5): `unskippablecinematic legal`, then, while com_introPlayed is
        // 0, `cinematic atvi; set nextmap "cinematic IW_logo; set nextmap cinematic cod_intro"`. A movie that is missing or ends runs
        // nextmap; a skip stops the current movie only. The dvar pointer has three references in the exe (registration, its store, this read) and its name occurs once, so
        // nothing in the exe sets com_introPlayed; only developer .cfg files of the game files mention it, none is auto-executed.
        if (menuMode && running && !std::getenv("IW2_SKIP_INTRO") && !skipIntro) {
            playCinematic(ctx, "legal", false, false, false);
            for (const char* m : {"atvi", "IW_logo", "cod_intro"})
                if (running && !playCinematic(ctx, m, true, false, false)) break;
        }
        // IW2_PROF=N: print per-frame CPU timings (ms) every N frames and quit after the second report.
        [[maybe_unused]] const auto& profEvery = ctx.window.profEvery = std::getenv("IW2_PROF") ? std::atoi(std::getenv("IW2_PROF")) : 0;
        [[maybe_unused]] auto& profWater = ctx.window.profWater = 0;
        [[maybe_unused]] auto& profDraw = ctx.window.profDraw = 0;
        [[maybe_unused]] auto& profFrame = ctx.window.profFrame = 0;
        [[maybe_unused]] auto& profWait = ctx.window.profWait = 0;
        [[maybe_unused]] auto& profFrames = ctx.window.profFrames = 0;
        [[maybe_unused]] auto& profReports = ctx.window.profReports = 0;
        [[maybe_unused]] auto& profT0 = ctx.window.profT0 = SDL_GetTicksNS();
        [[maybe_unused]] auto& binocDamageEvent = ctx.window.binocDamageEvent = 0; // ps+0x104 != 0 for the frame that took damage (0x4e711a)
        // The client's state that belongs to one level or one connection, and its one reset. A disconnect (the player's own, a server
        // drop or an error), a connect to another server and a level load all end the level the state was built in: cgame is shut down,
        // the client state cleared and every sound stopped (CL_Disconnect 0x40cd10 and the map load both call the cgame shutdown 0x4b2490
        // and the sound stop-all 0x44f940 with no keep flags; docs/spec/net.md section 14). Times in here are the old level's
        // clock, which restarts with the next one: nothing may survive but what is kept across levels on purpose (the menu cvars, the
        // profile, the loaded assets). The World itself is freed by the caller. Returns the number of voices it stopped.
        [[maybe_unused]] auto& netFog = ctx.window.netFog; // configstring 12 of the server: a joined game never runs the level script that sets the fog
        [[maybe_unused]] auto& netAmbient = ctx.window.netAmbient; // configstring 3 of the server (docs/spec/sound.md "Ambient on a network client")
        while (running) {
            FrameState fr;
            ++renderFrameNo;
            if (dedicatedStart) break; // StartServer with the dedicated choice: the client ends here
            if (profEvery > 0 && ++profFrames > profEvery) {
                const double n = double(profFrames - 1);
                std::cout << "prof: frame " << profFrame / n << " ms, waterUpdate " << profWater / n << ", draw " << profDraw / n
                          << ", swapchainWait " << profWait / n << ", wall " << double(SDL_GetTicksNS() - profT0) * 1e-6 / n << " ms/frame\n";
                profFrames = 1; profWater = profDraw = profFrame = profWait = 0; profT0 = SDL_GetTicksNS();
                if (++profReports >= 2) running = false;
            }
            [[maybe_unused]] const auto& profFrameStart = fr.profFrameStart = SDL_GetTicksNS();
            netTraceFrameUs = profFrameStart / 1000; // IW2_NET_TRACE: the frame's start, in a local game as well
            loopNet(ctx, fr);
            loopInput(ctx, fr);
            loopPlayer(ctx, fr);
            loopWorld(ctx, fr);
            loopTransitions(ctx, fr);
            loopRender(ctx, fr);
        }
        if (netClient) netClient->disconnect();
        if (audioStream) SDL_DestroyAudioStream(audioStream);
        SDL_ReleaseWindowFromGPUDevice(dev, window);
        SDL_DestroyWindow(window);
        Uploader::releasePool(dev);
        SDL_DestroyGPUDevice(dev);
        SDL_Quit();
        if (dedicatedStart) { // the client is down; the server runs on in this process (docs/spec/mp-ui.md "Dedicated start")
            netClient.reset();
            if (listenServer) listenServer->shutdown("EXE_SERVERQUIT");
            listenServer.reset();
            world.reset();
            return runDedicatedConsole(vfs, *dedicatedStart);
        }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
