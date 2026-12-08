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
//   renderer.h         draw items and the Renderer (pipelines, passes); renderer_enhanced.cpp: the enhanced mode passes
//   appstart.h/.cpp    the app start (game folder), key names, the dedicated console, the session log header
//   main.cpp           main(): the arguments, the window, the cinematics, the reset lambdas and the frame loop
//   main_*.inc         the rest of main(), textually included in order. main() is one function whose pieces are lambdas
//                      over its locals (the world, the menu environment, the player state), so these parts cannot be
//                      units of their own; each one is a contiguous part of main() (see its first lines).

#include <chrono>

#include "view_common.h"
#include "gfx_types.h"
#include "scene.h"
#include "renderer.h"
#include "appstart.h"

using namespace iw2;
using namespace iw2view;

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0); // line-buffered, so a log written to a file is current while playing
    startClientLog(argc, argv);
    std::vector<std::string> args;
    std::string shot;
    std::optional<Vec3> pos;
    std::optional<float> yaw, pitch;
    uint32_t width = 1600, height = 900;
    float walkSeconds = 0;
    float simSeconds = 0;
    float fireSeconds = 0;
    bool atExitMarks = false;
    float forcedBlur = 0; // --blur N: force the composed blur radius (debug)
    int shootMarks = 0; // --shoot N: with --shot, the player fires N bullets along the view (fanned 1° apart) before the shot
    bool audioOn = true;
    bool skipIntro = false; // --no-intro: no start-up movies in the front end
    bool menuMode = false; // --menu: start in the front end (main menu) without a level
    float shotViewHeight = 60;
    float shotLean = 0;
    bool shotAds = false;
    bool pendingF10 = false; // F10: god -> demigod -> off through the cheat commands
    bool pendingGod = false, pendingDemigod = false, pendingNotarget = false; // --god / --demigod / --notarget, F10 = god: the cheat commands (0x4e9f90 / 0x4ea030 / 0x4ea0d0; need sv_cheats)
    bool pendingNoclip = false, pendingUfo = false; // --noclip / --ufo: the cheat commands run once when the level is up (need sv_cheats)
    bool shotUse = false; // --shot: press F (+activate) after the simulated seconds
    std::string language; // empty: detected from the localized_<language>_*.iwd packs in the game directory (see below)
    bool scripts = true;
    std::string connectAddr; // +connect host[:port]: join a network game (docs/spec/net.md section 10)
    bool spawnAll = false;
    std::string homeFlag; // --home <dir>: the folder for profiles, saves and screenshots (src/ui/userhome.h)
    std::vector<std::pair<std::string, std::string>> extraCvars; // --cvar name=value (e.g. start=ride)
    const auto cheatsOn = [&extraCvars]() {
        bool on = false;
        for (const auto& [k, v] : extraCvars) if (k == "sv_cheats") on = std::atoi(v.c_str()) != 0;
        return on;
    };
    std::optional<std::array<float, 2>> rideDrive; // --ride F,R: with --shot, drive the player's vehicle (forward, right in -1..1) after --ride-after
    float rideAfter = 0;
    uint32_t rideButtons = 0; // --ride-fire sets the attack button
    int followVehicle = -2; // -2 off, -1 list only, N the Nth entity with vehicle state
    float followDist = 400.0f, followYaw = 180.0f, followPitch = 12.0f;
    std::optional<std::array<float, 2>> forceTurret, forceJolt;
    Renderer renderer;
    // No arguments (or only the -psn_ argument older macOS versions pass to apps): the app start (appStartup above).
    std::optional<AppStart> app;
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
    std::filesystem::path homeDir;
    bool homeChosen = false; // --home, IW2_HOME or a temporary home: saves go there too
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
    std::unique_ptr<net::GameClient> netClient;
    netgame::RemoteView remoteView;
    // IW2_NET_TRACE / IW2_FRAME_TRACE (docs/debug-flags.md): the frame's start (real microseconds) and the client time its
    // snapshot pair was taken at; the swapchain wait and the whole length of the previous frame.
    uint64_t netTraceFrameUs = 0, netTracePrevWaitUs = 0, netTracePrevFrameUs = 0;
    int64_t netTraceClock = 0;
    double netDrawnTime = 0; // the drawn time of the network client's frame (GameClient::drawTime)
    // Network killcam: the followed client's view between the drawn snapshots (RemoteView::killcamView), for the view
    // model and the HUD as in the local killcam.
    game::World::MpKillcamView netKillcam;
    net::LanBrowser lanBrowser;
    auto netNowMs = [] { return int64_t(SDL_GetTicksNS() / 1000000ull); };
    // A refused or lost connection (docs/spec/net.md section 14): back to the MP main menu with error_popmenu.
    std::optional<netgame::ErrorDialog> netError;
    int netConnection = 0; // counts the connections: per-connection state is keyed by it, not by the client's address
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
        fs::Vfs vfs;
        vfs.mountDirectory(args[0]);
#include "main_setup.inc" // session setup: language, audio, profile and key bindings, enhanced settings, makeWorld, the effect system
#include "main_items.inc" // the frame's draw items: world models, the view weapon, the shadow body and the killcam
#include "main_console.inc" // console and cvar glue: menu environment cvars, execText, the server console, the profile file
#include "main_join.inc" // server join and connect pumping (pendingJoin, pumpJoin, pumpConnect) and the server browser
#include "main_frontend.inc" // front end: UI scripts, feeders, owner draw, the front-end transitions
#include "main_commands.inc" // server command handling: chat, menu and console commands
#include "main_hudtext.inc" // HUD helpers: HUD menu items, text drawing, the multiplayer scoreboard, screenshots
#include "main_hud.inc" // buildHud: the whole HUD and menu overlay of a frame
#include "main_shot.inc" // the --shot path: the scripted screenshot run, which ends the process
        SDL_Window* window = SDL_CreateWindow(app ? "OpenIW2" : ("iw2view - " + (menuMode ? std::string("menu") : args[1])).c_str(), int(width), int(height),
                                              SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!window) sdlFail("SDL_CreateWindow");
        logDisplay(window, language);
        if (!SDL_ClaimWindowForGPUDevice(dev, window)) sdlFail("SDL_ClaimWindowForGPUDevice");
        renderer.enh = enhancedSettings();
        // Enhanced mode with r_enhEdr: an extended linear swapchain where the system offers one (docs/render-enhanced.md "EDR output").
        SDL_GPUSwapchainComposition composition = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
        if (renderer.enh.enabled && renderer.enh.edr &&
            SDL_WindowSupportsGPUSwapchainComposition(dev, window, SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR) &&
            SDL_SetGPUSwapchainParameters(dev, window, SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR, SDL_GPU_PRESENTMODE_VSYNC)) {
            composition = SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR;
            renderer.edrOut = true;
        }
        if (renderer.enh.enabled)
            std::cout << "enhanced rendering: preset " << renderer.enh.preset << ", sun shadows " << renderer.enh.sunShadows << ", MetalFX "
                      << (renderer.enh.metalFx ? "on" : "off") << ", output " << (renderer.edrOut ? "EDR" : "SDR") << "\n";
        renderer.init(dev, SDL_GetGPUSwapchainTextureFormat(dev, window), aaSamples());
        if (renderer.enh.enabled) std::cout << "scene samples: " << renderer.sceneSamples << "\n";
        SDL_SetWindowRelativeMouseMode(window, true);

        if (menuMode) frontStack.open("main"); // UI_SetActiveMenu(MAIN) opens "main" (0x4c6520)
        uint64_t last = SDL_GetTicksNS();
        bool running = true;
        bool walk = true;
        uint32_t prevButtons = 0;
        int64_t lastWeaponCycleMs = 0; // 0xf796e4, zeroed by CG_Init on every map load
        std::string cgOffhand; // 0xf79700: the offhand as of the last frame, which a pickup event still sees
        float gameClock = 0;
        // The camera of a player placed by a link or a vehicle is drawn interpolated like the entities (they lag one server frame): the
        // player origin before the last server frame and whether the camera follows the link this frame. TODO(spec): [no original rule found yet] the original's rule.
        script::Vec3 prevPlayerO{0, 0, 0};
        // The view turn a player link made in the last server frame, shown over the server interval (linkview.h).
        game::LinkViewSmoother linkView;
        bool camLinkLerp = false;
        float camLinkHeight = 60.0f;
        game::PlayerState ps;
        log::PlayerWatch playerWatch; // event lines of the own player (docs/logging.md), afresh for each level
        ps.origin = {cam.pos.x, cam.pos.y, cam.pos.z - 60.0f + 8.0f};
        game::markSpawned(ps);
        bool wasDead = false;
        std::array<float, 2> bobAngles{0, 0};
        float deadYaw = 0, deadPitch = 0;
        game::MoveRecorder moveRecorder;
        bool fellOut = false;
        std::array<game::Vec3, 3> prevBody{};
        bool havePrevBody = false;
        // The driven vehicle's body axes at the previous server frame (set with prevPlayerO): the client draws the vehicle and
        // the player from the two last snapshots by the frame fraction (CG_InterpolatePlayerState 0x4b9940, entity lerp
        // 0x4a4c10), so the driver's view origin and body turn are interpolated too instead of stepping at 20 Hz.
        std::array<game::Vec3, 3> tickBodyPrev{};
        bool haveTickBodyPrev = false;
        const game::MoveParams mp;
        game::MantleAnims mantleAnims;
        for (int i = 1; i < 11; ++i) mantleAnims.anims[size_t(i)] = viewAnim(vfs, game::mantleAnimName(i));
        netgame::setMantleAnims(mantleAnims.loaded() ? &mantleAnims : nullptr); // the network prediction climbs like the server
        // Window pixels to the 640x480 virtual screen (4:3 area centred horizontally, as the HUD).
        auto toVirtual = [&](float wx, float wy) {
            int pw = 0, ph = 0, ww = 0, wh = 0;
            SDL_GetWindowSizeInPixels(window, &pw, &ph);
            SDL_GetWindowSize(window, &ww, &wh);
            const float sc = float(ph) / 480.0f;
            const float left = (float(pw) - 640.0f * sc) * 0.5f;
            return std::array<float, 2>{(wx * float(pw) / float(std::max(ww, 1)) - left) / sc, wy * float(ph) / float(std::max(wh, 1)) / sc};
        };
        // Cinematic playback (docs/spec/video.md), modelled on CL_PlayCinematic_f (0x49e690) and the per-frame run (0x49dcc0): modal; the
        // movie fills the 640x480 area (letterbox: y 105, height 270, 0x49e722); the clock is wall time with frozen hitches (a frame delta
        // over 100 ms moves the start time, 0x49dd91), the shown frame is elapsed * fps / 1000 and late frames are decoded and dropped;
        // audio is queued when its frame is decoded. Any key or mouse button skips it when skippable (`cinematic` sets the skippable
        // byte 0x59a0d0, `unskippablecinematic` clears it). `loop` restarts it at the end (the command's flag '2', 0x49ded8).
        // Returns false when the window was closed.
        // The client's stop-all (0x444730 with flags 0, docs/spec/sound.md "Stopping sounds"); defined once the voice handles exist.
        std::function<void()> stopAllSounds;
        auto playCinematic = [&](const std::string& rawName, bool skippable, bool letterbox, bool loop) {
            std::string name = rawName;
            for (char& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
            const auto data = vfs.read("video/" + name + ".roq");
            if (!data) { std::cerr << "cinematic: no video/" << name << ".roq\n"; return true; }
            std::unique_ptr<video::RoqDecoder> dec;
            try { dec = std::make_unique<video::RoqDecoder>(*data); } catch (const std::exception& e) { std::cerr << "cinematic " << name << ": " << e.what() << "\n"; return true; }
            // CL_PlayCinematic_f (0x49e690): once the movie opened, every playing sound ends (0x49e752) and the master fade returns to
            // full (0x49e75d..0x49e775) - a level's music does not resume behind or after the movie.
            stopAllSounds();
            mixer.fade(1.0f, 1);
            std::cout << "cinematic " << name << (skippable ? "" : " (unskippable)") << (letterbox ? " letterbox" : "") << (loop ? " loop" : "") << "\n";
            const bool stats = std::getenv("IW2_CINEMATIC_STATS") != nullptr;
            Scene movieScene = emptyScene(dev);
            SDL_GPUTexture* tex = nullptr;
            int tw = 0, th = 0;
            SDL_AudioStream* snd = nullptr;
            if (audioOn) {
                const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, video::RoqDecoder::kAudioRate};
                snd = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
                if (snd) SDL_ResumeAudioStreamDevice(snd);
            }
            // The mixer's own stream must not talk over the movie.
            if (audioStream) SDL_PauseAudioStreamDevice(audioStream);
            const uint64_t t0 = SDL_GetTicksNS();
            uint64_t lastNs = t0, startShiftNs = 0;
            bool more = true, skipped = false;
            int64_t shown = -1, dropped = 0, audioPut = 0;
            double syncSum = 0, syncMax = 0, syncMin = 1e9;
            int64_t syncN = 0;
            while (more && !skipped && running) {
                SDL_Event e;
                while (SDL_PollEvent(&e)) {
                    if (e.type == SDL_EVENT_QUIT) running = false;
                    else if (skippable && (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN)) skipped = true;
                }
                const uint64_t nowNs = SDL_GetTicksNS();
                if (const char* lim = std::getenv("IW2_EXIT_AFTER"))
                    if (nowNs > uint64_t(std::atof(lim) * 1e9)) { running = false; break; } // debug: leave after N seconds, movie included
                if (nowNs - lastNs > 100000000ull) startShiftNs += nowNs - lastNs; // a hitch over 100 ms freezes the movie clock (0x49dd91)
                lastNs = nowNs;
                const double elapsed = double(nowNs - t0 - startShiftNs) * 1e-9;
                const int64_t due = int64_t(elapsed * dec->fps()) + 1; // frames that should have been shown
                bool fresh = false;
                while (more && dec->frameIndex() < due) {
                    const bool hadFrame = dec->frameIndex() > 0;
                    more = dec->nextFrame();
                    if (!more) break;
                    fresh = true;
                    if (hadFrame && dec->frameIndex() < due) ++dropped;
                    auto pcm = dec->takeAudio();
                    if (snd && !pcm.empty()) {
                        if (dec->audioChannels() == 1) {
                            std::vector<int16_t> st(pcm.size() * 2);
                            for (size_t i = 0; i < pcm.size(); ++i) st[i * 2] = st[i * 2 + 1] = pcm[i];
                            pcm = std::move(st);
                        }
                        SDL_PutAudioStreamData(snd, pcm.data(), int(pcm.size() * sizeof(int16_t)));
                        audioPut += int64_t(pcm.size() / 2);
                    }
                }
                if (!more && loop && !skipped) { // restart (0x49d490)
                    dec = std::make_unique<video::RoqDecoder>(*data);
                    more = true;
                    continue;
                }
                if (dec->width() == 0) break;
                if (!tex || tw != dec->width() || th != dec->height()) {
                    if (tex) SDL_ReleaseGPUTexture(dev, tex);
                    tw = dec->width(), th = dec->height();
                    tex = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, uint32_t(tw), uint32_t(th), 1);
                    movieScene.textures.resize(1);
                    movieScene.textures.push_back(tex);
                    fresh = true;
                }
                if (fresh) {
                    Uploader up(dev, false);
                    up.texture(tex, 0, 0, uint32_t(tw), uint32_t(th), dec->rgba().data(), uint32_t(dec->rgba().size()));
                    shown = dec->frameIndex();
                }
                if (stats && snd && audioPut > 0) {
                    // Sync measurement: the picture time (shown frame / fps) against the audio actually played by the device stream
                    // (samples put minus samples still queued), both in seconds since the start.
                    const double played = double(audioPut - SDL_GetAudioStreamQueued(snd) / 4) / video::RoqDecoder::kAudioRate;
                    const double picture = double(std::max<int64_t>(shown, 0)) / dec->fps();
                    if (elapsed > 1.0) { // the first second includes the device start-up
                        const double d = picture - played; // > 0: the picture is ahead of the sound
                        syncSum += d, syncMax = std::max(syncMax, d), syncMin = std::min(syncMin, d), ++syncN;
                    }
                }
                SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(dev);
                SDL_GPUTexture* swap = nullptr;
                uint32_t w = 0, h = 0;
                if (SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &swap, &w, &h) && swap) {
                    const float sc = float(h) / 480.0f, left = (float(w) - 640.0f * sc) * 0.5f;
                    const float y0 = letterbox ? 105.0f : 0.0f, y1 = letterbox ? 105.0f + 270.0f : 480.0f;
                    Quad2D q{left, y0 * sc, left + 640.0f * sc, y1 * sc};
                    q.texture = 1;
                    renderer.fog = {};
                    std::vector<Quad2D> quads;
                    if (letterbox) { // black bars outside the picture
                        Quad2D bar{0, 0, float(w), float(h)};
                        bar.rgba[0] = bar.rgba[1] = bar.rgba[2] = 0;
                        quads.push_back(bar);
                    }
                    quads.push_back(q);
                    renderer.gamma = gammaFrom(uiCvars), renderer.zFeather = zFeatherFrom(uiCvars), lodDvarsFrom(uiCvars, renderer.lodScaleDvar, renderer.lodBiasDvar);
                    renderer.draw(cmd, swap, w, h, movieScene, cam, {}, quads, 0.0f);
                }
                SDL_SubmitGPUCommandBuffer(cmd);
            }
            if (stats) {
                const double wall = double(SDL_GetTicksNS() - t0) * 1e-9;
                std::cout << "cinematic stats: " << name << " " << tw << "x" << th << " " << dec->fps() << " fps; wall " << wall << " s, last frame "
                          << shown << " (" << double(shown) / dec->fps() << " s), dropped " << dropped << ", audio " << double(audioPut) / video::RoqDecoder::kAudioRate
                          << " s queued"
                          << (syncN ? "; picture minus audio played (after 1 s) mean " + std::to_string(syncSum / double(syncN) * 1000.0) + " ms, min " + std::to_string(syncMin * 1000.0) + ", max " + std::to_string(syncMax * 1000.0) + " ms over " + std::to_string(syncN) + " draws" : std::string())
                          << (skipped ? "; skipped" : "") << "\n";
            }
            if (snd) SDL_DestroyAudioStream(snd);
            stopAllSounds(); // the stop routine of a cinematic (0x49e800 -> 0x49e816) ends all sounds again
            if (audioStream) SDL_ResumeAudioStreamDevice(audioStream);
            SDL_WaitForGPUIdle(dev);
            releaseScene(dev, movieScene);
            return running;
        };
        game::ShockEndSound shockEnd; // shellshock_end / shellshock_end_abort (0x4b1f90, 0x4b1e90)
        // Hold-breath sounds (0x4b6840) and the hold_breath channel volumes (cgame registration 0x4a3140 loads
        // shock/hold_breath.shock into record 16, 0xf5741c; its volumes drive sound volume slot 2 via 0x4b6700).
        game::BreathSounds breathSnd;
        game::ShockRecord holdBreathRec;
        // Sound volume slot 1 (setchannelvol, docs/spec/campaign.md "Victory screen"): the channel volumes of shock/victoryscreen.shock,
        // reached linearly over `ms` (slot fade 0x4431f0: a per-channel step of (target - current output) / max(ms, 1), advanced by the elapsed ms and clamped at the target; the start is the current output of the highest slot, which is full volume here).
        audio::ChannelVolumeSlots volSlots; // slot 1 doubles as the victory-screen volume (cleared on level load, 0x444730)
        struct { game::ShockRecord rec; uint64_t startNs = 0; int ms = 1; } victoryVol;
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
        float frameDt = 0.016f; // last frame time, for the shell shock mouse speed limit
        float mouseAccX = 0, mouseAccY = 0, mousePrevX = 0, mousePrevY = 0; // CL_MouseMove slots (0x621538 / 0x621540)
        uint64_t fpsSince = SDL_GetTicksNS();
        int fpsFrames = 0;
        // The scripted `cinematic <name> 0` (flags 0): skippable, no letterbox, no loop.
        auto playScripted = [&](const std::string& n) { return playCinematic(n, true, false, false); };
        if (const char* mv = std::getenv("IW2_PLAY_CINEMATIC")) { // debug: play video/<name>.roq (e.g. "iw_logo" or "legal!" for unskippable) first
            std::string n = mv;
            const bool unskippable = !n.empty() && n.back() == '!';
            if (unskippable) n.pop_back();
            playCinematic(n, !unskippable, std::getenv("IW2_CINEMATIC_LETTERBOX") != nullptr, std::getenv("IW2_CINEMATIC_LOOP") != nullptr);
        }
        // Start-up movie chain of the front end (Com_Init 0x42dee0, 0x42e7d5): `unskippablecinematic legal`, then, while com_introPlayed is
        // 0, `cinematic atvi; set nextmap "cinematic IW_logo; set nextmap cinematic cod_intro"`. A movie that is missing or ends runs
        // nextmap; a skip stops the current movie only. The dvar pointer has three references in the exe (registration, its store, this read) and its name occurs once, so
        // nothing in the exe sets com_introPlayed; only developer .cfg files of the game files mention it, none is auto-executed.
        if (menuMode && running && !std::getenv("IW2_SKIP_INTRO") && !skipIntro) {
            playCinematic("legal", false, false, false);
            for (const char* m : {"atvi", "IW_logo", "cod_intro"})
                if (running && !playCinematic(m, true, false, false)) break;
        }
        // IW2_PROF=N: print per-frame CPU timings (ms) every N frames and quit after the second report.
        const int profEvery = std::getenv("IW2_PROF") ? std::atoi(std::getenv("IW2_PROF")) : 0;
        double profWater = 0, profDraw = 0, profFrame = 0, profWait = 0;
        int profFrames = 0, profReports = 0;
        uint64_t profT0 = SDL_GetTicksNS();
        int binocDamageEvent = 0; // ps+0x104 != 0 for the frame that took damage (0x4e711a)
        // The client's state that belongs to one level or one connection, and its one reset. A disconnect (the player's own, a server
        // drop or an error), a connect to another server and a level load all end the level the state was built in: cgame is shut down,
        // the client state cleared and every sound stopped (CL_Disconnect 0x40cd10 and the map load both call the cgame shutdown 0x4b2490
        // and the sound stop-all 0x44f940 with no keep flags; docs/spec/net.md section 14). Times in here are the old level's
        // clock, which restarts with the next one: nothing may survive but what is kept across levels on purpose (the menu cvars, the
        // profile, the loaded assets). The World itself is freed by the caller. Returns the number of voices it stopped.
        game::FogConfigTracker netFog; // configstring 12 of the server: a joined game never runs the level script that sets the fog
        netgame::AmbientConfigTracker netAmbient; // configstring 3 of the server (docs/spec/sound.md "Ambient on a network client")
        // The client state that is bound to one level instance: its entities (by number), its animation data (the player's shadow
        // body and the interpolation caches hold animation states that point into it) and what is drawn or kept of them (effects with
        // their bolts, the view weapon, the killcam, the predicted weapon). It is the one reset of a level that ends or restarts: a
        // level change and a disconnect (resetClientState), the host's in-place fast restart and a network client's server command
        // B / n (the restart block of the frame loop) all run it, so nothing the old level's data was read from survives. The
        // World may have been rebuilt in the same object (World::instanceId() differs), so no cache here may be keyed by its address.
        auto resetLevelBoundState = [&]() {
            shadowBody.dropLevel();
            levelCaches.reset(); // the interpolation caches and the shadow body
            endWorldFx();
            havePrevBody = false;
            haveTickBodyPrev = false;
            pweapon = game::PlayerWeapon{};
            weaponSelect.clear();
            weaponWritten.clear();
            prevSelect.clear();
            viewImp.reset();
            *viewFlash = ViewFlash{};
            killcamRig = KillcamRig{};
            hudKillcam.reset();
            damageIcons = {};
            lastDamageEvent = 0;
            lastLandSeq = 0;
            lastEventSeq = 0;
            netPredictedWeapon.clear();
            netPredictedTurret.clear();
            netWeaponSnapshot = -1;
        };
        auto resetClientState = [&](const char* why) {
            const int voices = mixer.active();
            // Sound: the stop-all (every voice: music, ambient, loops, the menu loop; the handles to them; the volume slots), then
            // the rest of the per-level mixer state: the reverb, the pause flags (0x40cc80) and the channel scales.
            stopAllSounds();
            shockEnd = {};
            mixer.reverb = audio::EnvReverb{};
            mixer.resetPausable();
            for (float& v : mixer.channelScale) v = 1;
            mixer.fade(1.0f, 0);
            victoryVol = {};
            breathSnd.reset();
            // Screen and HUD: the old level's fades, blur, messages and hint hold.
            screenFade.clear();
            screenBlur.clear();
            cursorHint.reset();
            hudFade = HudFade{};
            compassSpring = {};
            pointerSpring = {};
            subtitles.clear();
            screenMessages.clear();
            mpCenterText.clear();
            mpCenterStartMs = -1;
            mpCrossClient = -1;
            mpCrossMs = -1;
            chatBuffer = {};
            chatField = {};
            // Debug: IW2_CHATFIELD="<text>" keeps the message field open with that text after every level load in live play (also +connect).
            if (const char* cf = std::getenv("IW2_CHATFIELD")) chatField = {true, false, cf};
            if (std::string(why) == "disconnect") chatHistory.clear(); // a level load keeps the history, a new session starts empty
            mpSb = {};
            mpIntermissionView = false;
            invalidCmd = {};
            mantleHint = false;
            hudAimSpread = 255.0f;
            hudViewHeight = 60.0f;
            binocDamageEvent = 0;
            deadScreenMs = 0;
            slowStartNs = slowEndNs = 0;
            slowFrom = slowTo = slowmo = 1;
            // The first-person view: weapon, motion, springs, impulses, effects. CG_Init (0x4a5c10) zeroes 0xf5bd00..0xf7eb4c on every
            // map load: the last weapon cycle time 0xf796e4 among them (kept from the previous map, whose clock ran far ahead, it blocked
            // weapnext / weapprev until the new map's clock caught up), the selected offhand 0xf79700, the HUD fade touches and the
            // invalid-command hint (a touch time from the previous map would be "in the future" of the new map's clock).
            lastWeaponCycleMs = 0;
            cgOffhand.clear();
            drawnGunAim = {};
            gunAimDelay.reset();
            netWeaponSelection.clear();
            hostWeaponStatePrev = 0;
            vmMotion = game::ViewWeaponMotion{};
            recoil.reset();
            viewShake.reset();
            aimBlend.reset();
            aimBlendWeapon.clear();
            gunBobAngles = {0, 0, 0};
            rawGunBob = rawGunBobPrev = {0, 0, 0};
            breathWeapon = false;
            input.clearAds(); // the toggled aim ends with the level (0x40e821)
            input.setStance(0);
            menuEnv.setCvar("cl_paused", "0");
            menuEnv.setCvar("cl_bypassMouseInput", "0");
            // The network client's view of the server it left.
            netAmbient.reset(); // a level's track starts again from the configstring of the next level
            netFog.reset();
            netPredictor.reset();
            netPredictorFor = {nullptr, -1};
            netClockOffset.reset();
            netKillcam = {};
            remoteView = netgame::RemoteView{};
            // Effects, the interpolation caches, the view weapon and the shadow body of the old level.
            resetLevelBoundState();
            gameClock = 0;
            lerpFrac = 0.0f;
            wasDead = false;
            bobAngles = {0, 0};
            camLinkLerp = false;
            std::cout << "[reset] client state (" << why << "): " << voices << " voice(s) stopped\n";
            return voices;
        };
        while (running) {
            ++renderFrameNo;
            if (dedicatedStart) break; // StartServer with the dedicated choice: the client ends here
            if (profEvery > 0 && ++profFrames > profEvery) {
                const double n = double(profFrames - 1);
                std::cout << "prof: frame " << profFrame / n << " ms, waterUpdate " << profWater / n << ", draw " << profDraw / n
                          << ", swapchainWait " << profWait / n << ", wall " << double(SDL_GetTicksNS() - profT0) * 1e-6 / n << " ms/frame\n";
                profFrames = 1; profWater = profDraw = profFrame = profWait = 0; profT0 = SDL_GetTicksNS();
                if (++profReports >= 2) running = false;
            }
            const uint64_t profFrameStart = SDL_GetTicksNS();
            netTraceFrameUs = profFrameStart / 1000; // IW2_NET_TRACE: the frame's start, in a local game as well
#include "main_loop_net.inc" // frame loop: the listen server and the network client pump
#include "main_loop_input.inc" // frame loop: text input and the SDL event pump (keys, mouse, window)
#include "main_loop_player.inc" // frame loop: frame timing, the player command, prediction, turret and cheats
#include "main_loop_world.inc" // frame loop: the world step, scripts, sounds, HUD events
#include "main_loop_transitions.inc" // frame loop: disconnect, load, level change and the debug hooks
#include "main_loop_render.inc" // frame loop: view effects, the render submit and the present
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
