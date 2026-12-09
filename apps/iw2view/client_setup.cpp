// iw2view client: the session: language, audio, profile and key bindings, enhanced settings, makeWorld, the effect system.
#include "client_state.h"

namespace iw2view {

int aaSamples(ClientState& ctx) {
    auto& uiCvars = ctx.setup.uiCvars;
    const auto it = uiCvars.find("r_aasamples"); return assets::parseAaSamples(it == uiCvars.end() ? "" : it->second);
} // read once, at renderer start

// Key defaults of OpenIW2 that the shipped default.cfg lacks, and the return of the screenshot key to F12 for profiles saved by
// 0.2.1 (which moved it to F11): once per profile, marked by the archived cvar iw2_keysver, so that a key the user unbinds or moves
// later stays as it is. Version 3: the one table for both modes takes the multiplayer keys of a profile written with two
// tables (config_mp.cfg) and the multiplayer-only defaults, only for actions without a key and on free keys.
// The marker is set by the call after the profile was read (below).
void upgradeKeyBindings(ClientState& ctx) {
    auto& input = ctx.setup.input;
    auto& profileKeys = ctx.setup.profileKeys;
    auto& uiCvars = ctx.setup.uiCvars;
    const auto& playersDir = ctx.setup.playersDir;
    auto& profileName = ctx.setup.profileName;
    const auto it = uiCvars.find("iw2_keysver");
    const int ver = it == uiCvars.end() ? 0 : std::atoi(it->second.c_str());
    if (ver >= 3) return;
    if (ver < 2) input.moveScreenshotBackToF12(), input.addCheatKeyDefaults();
    profileKeys.mergeProfile(input, playersDir / profileName);
    uiCvars["iw2_keysver"] = "3";
}

// Enhanced rendering mode (docs/render-enhanced.md): read once, when the renderer starts (cvar names are case-insensitive).
game::EnhancedSettings enhancedSettings(ClientState& ctx) {
    auto& uiCvars = ctx.setup.uiCvars;
    return game::enhancedSettings([&](const char* n) {
        std::string want = n;
        std::transform(want.begin(), want.end(), want.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        for (const auto& [k, v] : uiCvars) {
            std::string kl = k;
            std::transform(kl.begin(), kl.end(), kl.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (kl == want) return v;
        }
        return std::string();
    });
}

void trace(ClientState& ctx, const std::string& what, int64_t levelMs) {
    const auto& startTrace = ctx.setup.startTrace;
    const auto& traceT0 = ctx.setup.traceT0;
    if (startTrace) std::cout << "[start-trace] real " << (SDL_GetTicksNS() - traceT0) / 1000000ull << " ms, level " << levelMs << " ms: " << what << "\n";
}

std::unique_ptr<iw2::game::World> makeWorld(ClientState& ctx, const std::string& map, const script::ObjectPtr& carriedGame, const game::LoadedSave* save,
                             std::optional<game::World::CarriedPlayer> carriedPlayer) {
    auto& extraCvars = ctx.opt.extraCvars;
    auto& netClient = ctx.opt.netClient;
    auto& vfs = ctx.session.vfs;
    auto& aliases = ctx.setup.aliases;
    auto& mixer = *ctx.setup.mixer;
    auto& input = ctx.setup.input;
    auto& subtitles = ctx.setup.subtitles;
    auto& uiCvars = ctx.setup.uiCvars;
    auto& mpMenuBots = ctx.setup.mpMenuBots;
    auto& worldGeneration = ctx.setup.worldGeneration;
    ++worldGeneration;
    mixer.setLoading(true); // the level's sounds wait for the end of the load (see Mixer::setLoading)
    // mp/<map>: offline multiplayer (docs/spec/mp.md), gametype from IW2_MP_GAMETYPE (default dm).
    const bool mp = map.rfind("mp/", 0) == 0;
    auto w = std::make_unique<game::World>(vfs, mp ? map.substr(3) : map, mp);
    trace(ctx, "world created", 0);
    for (const auto& [k, v] : uiCvars) w->cvars[k] = v;
    for (const auto& [k, v] : extraCvars) w->cvars[k] = v;
    // The Cheats option (OpenIW2 page): sv_cheats 1 for a single-player mission; never in multiplayer (the server keeps sv_cheats 0).
    if (const std::string sv = ui::missionSvCheats(uiCvars.count("iw2_cheats") && std::atoi(uiCvars["iw2_cheats"].c_str()) != 0, mp || bool(netClient)); !sv.empty()) w->cvars["sv_cheats"] = sv;
    w->print = [](const std::string& m) { std::cout << "[script] " << m << "\n"; };
    w->playSound = [&mixer, &subtitles, &ctx, wp = w.get()](const std::string& alias, const game::Vec3* origin, float* duration, int owner) {
        float dur = 0;
        // The level script's first sounds start before the client has a view (the map load): the first cgame frame (0x402ac0)
        // plays them with the listener at the first snapshot's view, so the player's spawn stands in for it; at the origin
        // a dialogue line would be culled by distance (0x4424e6) and the script would see no sound at all.
        if (mixer.loading() && wp->player()) {
            const script::Value o = wp->player()->obj->get("origin"), an = wp->player()->obj->get("angles");
            if (o.isVector()) {
                const float yaw = (an.isVector() ? an.asVector()[1] : 0.0f) * float(M_PI) / 180.0f;
                const script::Vec3 p = o.asVector();
                mixer.setListener({p[0], p[1], p[2]}, {std::cos(yaw), std::sin(yaw), 0}, {std::sin(yaw), -std::cos(yaw), 0});
            }
        }
        trace(ctx, "sound " + alias, wp->timeMs()); // [server time]
        const int handle = mixer.play(alias, origin ? std::optional<audio::Vec3>(*origin) : std::nullopt, &dur, {.owner = owner});
        if (duration) *duration = dur;
        trace(ctx, "  -> handle " + std::to_string(handle) + ", length " + std::to_string(dur) + " s", wp->timeMs()); // [server time]
        // A started alias with a subtitle column shows its caption for max(sound length, cg_subtitleMinTime 3 s) (0x4a3540).
        if (handle && !mixer.lastSubtitle().empty()) subtitles.push_back({mixer.lastSubtitle(), SDL_GetTicksNS(), dur});
        return handle;
    };
    w->stopSound = [&mixer](int h) { mixer.stop(h); };
    w->soundExists = [&aliases](const std::string& n) { return aliases.exists(n); };
    w->soundIsVoice = [&aliases](const std::string& n) {
        const auto* v = aliases.variants(n);
        return v && !v->empty() && v->front().channel == "voice";
    };
    w->playBlendSound = [&mixer](const std::string& lo, const std::string& hi, float f, const game::Vec3& o, int owner) {
        return mixer.playBlend(lo, hi, f, audio::Vec3{o[0], o[1], o[2]}, owner);
    };
    w->setBlendSound = [&mixer](int h, float f, const game::Vec3& o) { return mixer.setBlend(h, f, audio::Vec3{o[0], o[1], o[2]}); };
    if (carriedGame)
        for (const auto& [k, v] : carriedGame->fields) w->vm().game()->set(k, v);
    if (carriedPlayer) w->setCarriedPlayer(std::move(*carriedPlayer));
    w->clientInput = &input; // buttonpressed / getcommandfromkey read its key table
    // The one key table: a level load, a join or a restart never changes it (docs/spec/controls.md "Profile key tables").
    // Its bindings are reported to scripts through getkeybinding.
    for (const auto& [key, command] : input.bindings()) w->keyBindings[command].push_back(key);
    if (save) { // savegame load: map entities, then the saved state instead of the level script (docs/spec/savegame.md 5)
        w->prepareStart();
        game::restoreSave(*w, *save);
    } else if (mp) {
        if (netClient) { // network client: the server runs the gametype (docs/spec/net.md section 10)
            w->mpStartRemote();
            std::vector<std::string> menus;
            for (int i = netgame::kMenuConfigstrings; netClient->configstrings.count(i); ++i) menus.push_back(netClient->configstrings[i]);
            w->mpSetMenuNames(std::move(menus));
        } else {
        // Gametype: IW2_MP_GAMETYPE, else g_gametype (set by the create-server StartServer), else "dm" (its registered default).
        const auto gtc = uiCvars.find("g_gametype");
        w->mpStart(std::getenv("IW2_MP_GAMETYPE") ? std::getenv("IW2_MP_GAMETYPE")
                   : gtc != uiCvars.end() && !gtc->second.empty() ? gtc->second.c_str() : "dm");
        }
        if (!netClient) {
        const int c = w->mpConnect("player"); // the local client
        w->mpBegin(c);
        w->frame();
        // The gametype opens its menus (serverinfo, team, weapon) for the local client; IW2_MP_AUTOJOIN=1 skips them.
        if (std::getenv("IW2_MP_AUTOJOIN") && std::atoi(std::getenv("IW2_MP_AUTOJOIN")) != 0)
            w->mpAutoJoin(c, std::getenv("IW2_MP_WEAPON") ? std::getenv("IW2_MP_WEAPON") : "", // debug: IW2_MP_WEAPON=kar98k_mp,
                          std::getenv("IW2_MP_TEAM") ? std::getenv("IW2_MP_TEAM") : "");              // IW2_MP_TEAM=allies
        // IW2_MP_BOTS=N adds N bots (docs/spec/mp-bots.md), IW2_MP_BOT_SKILL 0..3 their skill; one connect per frame.
        const char* nb = std::getenv("IW2_MP_BOTS");
        if (nb || mpMenuBots) {
            if (const char* sk = std::getenv("IW2_MP_BOT_SKILL")) w->mpSetBotSkill(std::atoi(sk));
            else if (!nb && mpMenuBots) w->mpSetBotSkill(mpMenuBots->second);
            int n = nb ? std::atoi(nb) : mpMenuBots->first;
            // Without a cached navigation graph it is generated on a worker thread and the bots join once it is ready,
            // so the game keeps running (IW2_MP_BOT_COMBAT=0 bots are configured one by one: they wait for the graph).
            const char* bcOff = std::getenv("IW2_MP_BOT_COMBAT");
            if (n > 0 && !(bcOff && std::atoi(bcOff) == 0) && !w->mpNavReady()) {
                w->mpSetPendingBots(n);
                n = 0;
            }
            for (int i = 0; i < n; ++i) {
                const int bot = w->mpAddBot();
                if (bot < 0) break;
                // Debug: IW2_MP_BOT_COMBAT=0 bots never shoot (controlled kill / killcam shots with IW2_SHOT_MP_KILL).
                if (const char* bc = std::getenv("IW2_MP_BOT_COMBAT"); bc && std::atoi(bc) == 0) w->mpBotSetCombat(bot, false);
                w->frame();
            }
        }
        // Debug: IW2_MP_SAY="text|text..." says each line from the local client (as typed: 0x15 + text); IW2_MP_QUICK=
        // "<menu> <response>" sends a quick-message menu response (docs/spec/mp-chat.md, docs/debug-flags.md).
        if (const char* say = std::getenv("IW2_MP_SAY")) {
            const std::string all = say;
            for (size_t p = 0; p <= all.size();) {
                const size_t q = std::min(all.find('|', p), all.size());
                if (q > p) w->mpSay(c, 0, "\x15" + all.substr(p, q - p));
                p = q + 1;
            }
        }
        if (const char* qm = std::getenv("IW2_MP_QUICK")) {
            std::istringstream in(qm);
            std::string menu, response;
            in >> menu >> response;
            w->mpMenuResponse(c, menu, response);
            w->frame();
        }
        }
    } else {
        w->start();
    }
    trace(ctx, "world started", w->timeMs()); // [server time]
    return w;
}

std::shared_ptr<const assets::EfxEffect> efx(ClientState& ctx, const std::string& path) {
    auto& vfs = ctx.session.vfs;
    auto& efxCache = ctx.setup.efxCache;
    auto [it, inserted] = efxCache.try_emplace(path);
    if (inserted) {
        try {
            if (path.rfind("file:", 0) == 0) { // IW2_FX_TEST=file:<local path>: a test effect from disk (debug only)
                std::ifstream in(path.substr(5), std::ios::binary);
                const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                if (!text.empty()) it->second = std::make_shared<assets::EfxEffect>(assets::parseEfx(text));
            } else if (const auto d = vfs.read(path))
                it->second = std::make_shared<assets::EfxEffect>(
                    assets::parseEfx(std::string_view(reinterpret_cast<const char*>(d->data()), d->size())));
        } catch (const std::exception& e) {
            std::cerr << "warning: effect " << path << ": " << e.what() << "\n";
        }
    }
    return it->second;
}

// The client's per-frame clock (cg.time 0xf708dc, docs/spec/net.md section 10 "Frame clock"): everything drawn that moves
// continuously reads it. It always pairs the world time with the fraction stored by the same frame's tick loop, so it gives
// the same value before the loop (the camera reads last frame's pair) as at the end of the previous frame and never goes
// back across a tick. It runs up to one server frame behind the world time: stamp on this clock whatever is read on it; a
// stamp from the game (level time) is read through game::elapsedMs. Everything the client draws reads it: the view impulses
// (0x4ae3ce, 0x4ae62f, 0x4addb1), the HUD fades and hudelems (0x4a9bd0, 0x4c1f30), fog (0x4a5770), screen fade (0x4bda70),
// shellshock (0x4b24a0) and the refdef time the renderer uses (0x4afc99). It advances every drawn frame, so a visual evaluated
// at the 20 Hz server time moves in 50 ms steps. Read the server time in this file only for simulation and debug output,
// marked "[server time]" on the line (checked by test_renderclock).
int64_t cgNowMs(ClientState& ctx) {
    auto& world = ctx.setup.world;
    auto& lerpFrac = ctx.setup.lerpFrac;
    return world ? game::clientRenderTimeMs(world->timeMs(), lerpFrac) : 0;
}

int64_t fxTime(ClientState& ctx) {
    auto& fxTimeOverride = ctx.setup.fxTimeOverride;
    if (fxTimeOverride) return *fxTimeOverride;
    return cgNowMs(ctx);
}

void endWorldFx(ClientState& ctx) {
    auto& fxSystem = ctx.setup.fxSystem;
    auto& drawnTags = ctx.setup.drawnTags;
    auto& boltTags = ctx.setup.boltTags;
    auto& worldGen = ctx.setup.worldGen;
    ++worldGen;
    fxSystem.clear();
    drawnTags.clear();
    boltTags.clear();
}

void recordDrawnTags(ClientState& ctx, int number, const BoneMap& bones, const Vec3& ov, const Vec3& av) {
    auto& drawnTags = ctx.setup.drawnTags;
    auto& boltTags = ctx.setup.boltTags;
    auto& renderStamp = ctx.setup.renderStamp;
    // tag_flash / tag_brass always (a flash event of this frame is drained after the entity loop, before its bolt is
    // known), plus any other tag a bolted world effect of this entity uses.
    std::set<std::string> tags{"tag_flash", "tag_brass"};
    if (const auto bt = boltTags.find(number); bt != boltTags.end()) tags.insert(bt->second.begin(), bt->second.end());
    const Mat4 m = entityTransform(ov, av);
    for (const std::string& tag : tags) {
        const auto it = bones.find(lowerName(tag));
        if (it == bones.end()) continue;
        auto toWorld = [&](const std::array<float, 3>& v, float w) {
            return game::FVec{m[0] * v[0] + m[4] * v[1] + m[8] * v[2] + m[12] * w, m[1] * v[0] + m[5] * v[1] + m[9] * v[2] + m[13] * w,
                              m[2] * v[0] + m[6] * v[1] + m[10] * v[2] + m[14] * w};
        };
        DrawnTag d;
        d.stamp = renderStamp;
        d.tag.origin = toWorld(it->second.first, 1.0f);
        d.tag.hasAxes = true;
        for (int k = 0; k < 3; ++k) {
            std::array<float, 3> u{0, 0, 0};
            u[size_t(k)] = 1;
            d.tag.axes[size_t(k)] = toWorld(assets::rotate(it->second.second, u), 0.0f);
        }
        drawnTags[{number, tag}] = d;
    }
}

// World effect / tracer events are played when taken: per rendered frame, per server frame in --shot mode (effect time =
// cg.time, 0x486b30). The killcam's seed began ev.ageMs ago.
void playWorldFx(ClientState& ctx) {
    auto& world = ctx.setup.world;
    auto& scene = ctx.setup.scene;
    auto& fxSystem = ctx.setup.fxSystem;
    auto& drawnTags = ctx.setup.drawnTags;
    auto& boltTags = ctx.setup.boltTags;
    auto& renderStamp = ctx.setup.renderStamp;
    auto& worldGen = ctx.setup.worldGen;
    if (!world) return;
    if (world->takeFxReset()) fxSystem.clear(); // killcam start / end
    scene.marks.syncKillcam(world->mpKillcamShownMs(cgNowMs(ctx)));
    for (const auto& ev : world->takeFxEvents()) {
        if (std::getenv("IW2_MARK_DEBUG")) std::cerr << "fx event " << ev.path << "\n";
        if (ev.entity >= 0 && !ev.tag.empty()) {
            // Bolted (0x4853f0 attachment): the tag position is re-read while relative particles live (cached per world time).
            game::World* wp = world.get();
            // 0x48abb0: the tag orientation (origin + axes), refreshed once per frame stamp (cached per world time here).
            boltTags[ev.entity].insert(ev.tag);
            auto bolt = std::make_shared<game::FxBolt>([wp, &worldGen, gen = worldGen, &drawnTags, &renderStamp, n = ev.entity, tag = ev.tag, lastT = int64_t(-1), last = game::FxTag{}, ok = false](game::FxTag& out) mutable {
                if (gen != worldGen) return false; // the world this bolt was made for is gone
                if (const auto dt = drawnTags.find({n, tag}); dt != drawnTags.end() && dt->second.stamp == renderStamp) {
                    out = dt->second.tag; // the drawn pose of this rendered frame
                    return true;
                }
                if (wp->timeMs() != lastT) { // [server time]
                    lastT = wp->timeMs(); // [server time]
                    game::Vec3 p{};
                    std::array<game::Vec3, 3> ax{};
                    bool hasAxes = false;
                    ok = wp->entityTagOrientation(n, tag, p, ax, hasAxes);
                    if (ok) {
                        last = game::FxTag{};
                        last.origin = {p[0], p[1], p[2]};
                        last.hasAxes = hasAxes;
                        if (hasAxes)
                            for (int k = 0; k < 3; ++k) last.axes[size_t(k)] = {ax[size_t(k)][0], ax[size_t(k)][1], ax[size_t(k)][2]};
                    }
                }
                out = last;
                return ok;
            });
            game::FVec f{ev.forward[0], ev.forward[1], ev.forward[2]};
            const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
            f = fl > 0 ? game::FVec{f[0] / fl, f[1] / fl, f[2] / fl} : game::FVec{0, 0, 1};
            game::FVec r = std::fabs(f[2]) < 0.99f ? game::FVec{f[1], -f[0], 0} : game::FVec{1, 0, 0};
            const float rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
            r = {r[0] / rl, r[1] / rl, r[2] / rl};
            const game::FVec up{r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
            fxSystem.playBolted(efx(ctx, ev.path), bolt, game::FxAxes{f, r, up}, fxTime(ctx) - ev.ageMs - (std::getenv("IW2_FX_MS") ? std::atoi(std::getenv("IW2_FX_MS")) : 0));
            continue;
        }
        fxSystem.noImmediateMarks = ev.noMarks;
        fxSystem.onlyMarks = ev.marksOnly;
        fxSystem.play(efx(ctx, ev.path), ev.origin, ev.forward, fxTime(ctx) - ev.ageMs);
        fxSystem.noImmediateMarks = false;
        fxSystem.onlyMarks = false;
    }
    for (const auto& te : world->takeTracerEvents())
        fxSystem.addTracer({te.from[0], te.from[1], te.from[2]}, {te.to[0], te.to[1], te.to[2]}, fxTime(ctx), 0);
}

// The renderer's far plane distance (FarDist 0x1000aaa0: linear fog far or setculldist, whichever is larger; r_zfar 0), 0 = none.
float rendererFarDist(ClientState& ctx) {
    auto& world = ctx.setup.world;
    if (!world) return 0.0f;
    const game::FogParams fogNow = world->clientFog.current(cgNowMs(ctx));
    return game::farPlaneDistance(fogNow.active && !fogNow.exponential, fogNow.farDist, 0.0f, world->cullDist());
}

void setupSession(ClientState& ctx) {
    auto& args = ctx.opt.args;
    auto& shot = ctx.opt.shot;
    auto& audioOn = ctx.opt.audioOn;
    auto& menuMode = ctx.opt.menuMode;
    auto& language = ctx.opt.language;
    auto& scripts = ctx.opt.scripts;
    auto& spawnAll = ctx.opt.spawnAll;
    auto& extraCvars = ctx.opt.extraCvars;
    auto& renderer = ctx.opt.renderer;
    auto& homeDir = ctx.opt.homeDir;
    auto& vfs = ctx.session.vfs;
    if (language.empty()) { // the shipped game keeps one localized_<language>_iw*.iwd set per install
        language = "english";
        std::error_code ec;
        for (const auto& e : std::filesystem::directory_iterator(args[0], ec)) {
            const std::string n = e.path().filename().string();
            if (n.rfind("localized_", 0) != 0) continue;
            const size_t end = n.find("_iw", 10);
            if (end != std::string::npos) { language = n.substr(10, end - 10); break; }
        }
    }
    if (const char* overlay = std::getenv("IW2_OVERLAY")) vfs.mountDirectory(overlay); // debug: loose test scripts override the game files

    if (!SDL_Init(SDL_INIT_VIDEO | (shot.empty() && audioOn ? SDL_INIT_AUDIO : 0))) sdlFail("SDL_Init");

    // Sound: aliases for this level, a software mixer and an SDL audio stream that pulls from it.
    [[maybe_unused]] auto& aliases = ctx.setup.aliases;
    if (menuMode) aliases.load(vfs, "menu"); // front-end sounds (loadspec "menu")
    else if (args[1].rfind("mp/", 0) == 0) aliases.loadLevel(vfs, args[1].substr(3), "all_mp"); // MP: the bare map name, mode tag all_mp (docs/spec/mp.md, sound.md)
    else aliases.loadLevel(vfs, args[1]); // plus the interface rows: the pause menu's music and clicks work on a direct level start
    constexpr int kAudioRate = 48000;
    [[maybe_unused]] auto& mixer = ctx.setup.mixer.emplace(vfs, aliases, kAudioRate);
    if (const char* rf = std::getenv("IW2_ROOM_FX")) mixer.roomFx = std::atoi(rf) != 0; // the room-effect approximation (audio/roomfx.h)
    mixer.logPlays = std::getenv("IW2_SOUND_LOG") != nullptr;
    mixer.logPositions = std::getenv("IW2_SOUND_LOG") && std::atoi(std::getenv("IW2_SOUND_LOG")) >= 2; // [snd-pos] lines // debug: one [snd] line per sound request (docs/debug-flags.md)
    [[maybe_unused]] auto& audioStream = ctx.setup.audioStream = nullptr;
    if (shot.empty() && audioOn) {
        const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kAudioRate};
        audioStream = SDL_OpenAudioDeviceStream(
            SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
            [](void* user, SDL_AudioStream* stream, int additional, int) {
                auto* m = static_cast<audio::Mixer*>(user);
                std::vector<float> buf(size_t(additional / int(sizeof(float))) & ~size_t(1));
                if (buf.empty()) return;
                m->mix(buf.data(), int(buf.size() / 2));
                SDL_PutAudioStreamData(stream, buf.data(), int(buf.size() * sizeof(float)));
            },
            &mixer);
        if (audioStream) SDL_ResumeAudioStreamDevice(audioStream);
        else std::cerr << "warning: no audio: " << SDL_GetError() << "\n";
    }
    std::cout << "sound aliases: " << aliases.size() << "\n";
    [[maybe_unused]] auto& dev = ctx.setup.dev = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_MSL, false, nullptr);
    if (!dev) sdlFail("SDL_CreateGPUDevice");
    [[maybe_unused]] const auto& metalCaps = ctx.setup.metalCaps = metal::query(dev); // stage 5 (docs/render-enhanced.md): MetalFX and ray tracing
    renderer.metalCaps = metalCaps;
    ui::setEnhancedAvailability(metalCaps.metalFx, metalCaps.rayTracing); // the Enhanced graphics page shows only what this Mac has
    std::cout << "metal: " << (metalCaps.handles ? metalCaps.gpu : std::string("no native handles (SDL without the openiw2 patch)"))
              << (metalCaps.handles ? std::string(", MetalFX ") + (metalCaps.metalFx ? "yes" : "no") + ", ray tracing " + (metalCaps.rayTracing ? "yes" : "no") : "")
              << "\n";

    // Key bindings, one table for single player and multiplayer (openiw2 deviation, docs/spec/controls.md "Profile key tables"):
    // the game's default.cfg (default_localize.cfg only changes the console key) plus the multiplayer-only binds of
    // default_mp.cfg, then the profile's config.cfg (src/game/profilekeys.h, loaded below).
    [[maybe_unused]] auto& input = ctx.setup.input;
    if (!vfs.exists("default.cfg")) std::cerr << "warning: default.cfg not found, no key bindings\n";
    [[maybe_unused]] auto& profileKeys = ctx.setup.profileKeys;
    profileKeys.loadDefaults([&vfs](const std::string& n) -> std::optional<std::string> {
        const auto f = vfs.read(n);
        return f ? std::optional<std::string>(std::string(f->begin(), f->end())) : std::nullopt;
    });
    [[maybe_unused]] auto& subtitles = ctx.setup.subtitles; // cg subtitle lines (cgame 0x4a3540 → console channel → 0x4bf2e0)
    // HUD fade "touch" times (world ms; 0 = never touched = hidden when the fade dvar is non-zero): ammo display 0xf79a40 and
    // compass 0xf79a38 (touched by 0x4a6130 / 0x4be5f0 / weapon changes 0x4b76f2, 0x4b8391), and the weapon change time 0xf796e4.
    [[maybe_unused]] auto& compassSpring = ctx.setup.compassSpring; // angle spring of the compass face (0x4b09a0)
    [[maybe_unused]] auto& pointerSpring = ctx.setup.pointerSpring; // springy pointer yaw (0x4b0ce0, cg_hudCompassSpringyPointers)
    [[maybe_unused]] auto& cursorHint = ctx.setup.cursorHint; // the held cursor hint and its fade; one state for the icon and the text
    [[maybe_unused]] auto& hudFade = ctx.setup.hudFade;
    [[maybe_unused]] auto& mpSb = ctx.setup.mpSb;
    [[maybe_unused]] auto& netControlsFrozen = ctx.setup.netControlsFrozen = false; // network client: the server set pm_flags 0x8000 (freezecontrols): no look, no move or weapon buttons
    [[maybe_unused]] auto& mpIntermissionView = ctx.setup.mpIntermissionView = false; // the local client's session state is intermission (pm_type 5)
    [[maybe_unused]] auto& uiCvars = ctx.setup.uiCvars; // client-side (menu) cvars, kept across levels and handed to each new world
    // Player profile: <game dir>/players/<name>/config.cfg (exe strings players/%s/, config.cfg; TODO(spec): [app folder is a deliberate choice, exe default not traced] the real base path
    // and the profile name when none is chosen, here "default").
    // The app start keeps profiles and saves in its preference folder, so the game folder may stay read-only.
    [[maybe_unused]] const auto& prefBase = ctx.setup.prefBase = homeDir;
    [[maybe_unused]] const auto& playersDir = ctx.setup.playersDir = prefBase / "players";
    // Screenshots (screenshotJpeg / screenshot) go under the same writable base as profiles and saves, never into the game folder.
    [[maybe_unused]] const auto& shotBase = ctx.setup.shotBase = prefBase;
    [[maybe_unused]] auto& profileName = ctx.setup.profileName = "default";
    if (std::ifstream af(playersDir / "active.txt"); af) { std::string n; std::getline(af, n); if (!n.empty()) profileName = n; }
    [[maybe_unused]] auto& profileCfg = ctx.setup.profileCfg = playersDir / profileName / "config.cfg";
    [[maybe_unused]] auto& profileDirty = ctx.setup.profileDirty = false;
    [[maybe_unused]] auto& profiles = ctx.setup.profiles.emplace(playersDir); // FEEDER_PLAYER_PROFILES (src/ui/profilelist.h)
    if (std::ifstream cf(profileCfg); cf) {
        const std::string cfgText(std::istreambuf_iterator<char>(cf), {});
        uiCvars = ui::parseConfig(cfgText);
    }
    game::enhMapResolve(uiCvars); // an older config's "as the preset" values (docs/render-enhanced.md "Presets")
    profileKeys.load(input, playersDir / profileName); // saved key bindings replace the defaults
    logProfileCvars("profile loaded", uiCvars, input.bindings().size());
    upgradeKeyBindings(ctx);
    // renderer dvars live in the menu store; r_texturemode / r_anisotropy are not passed on: the filter is forced (applyTextureFilter)
    // A --cvar r_enhPreset is applied first, like picking it on the page, then the other --cvar options (which may make it custom).
    for (const bool presetPass : {true, false})
        for (const auto& [k, v] : extraCvars) {
            const bool preset = game::enhNameIs(k.c_str(), "r_enhPreset");
            if (preset != presetPass) continue;
            if (preset || k.rfind("r_enh", 0) == 0) game::enhMapSetOption(uiCvars, k, v);
            else if (k == "r_gamma" || k == "r_ignorehwgamma" || k == "r_aasamples") uiCvars[k] = v;
        }
    for (const char* k : {"snd_slavefadetime", "snd_slaveFadeTime"}) if (uiCvars.count(k)) mixer.slaveFadeMs = std::clamp(std::atoi(uiCvars[k].c_str()), 0, 5000);
    mixer.masterVolume = uiCvars.count("snd_volume") ? std::clamp(float(std::atof(uiCvars["snd_volume"].c_str())), 0.0f, 1.0f) * 0.75f : mixer.masterVolume;
    // Debug IW2_START_TRACE=1: level start timing (real ms since this point, level time, sound starts, load end, first frames).
    [[maybe_unused]] const auto& startTrace = ctx.setup.startTrace = std::getenv("IW2_START_TRACE") != nullptr;
    [[maybe_unused]] const auto& traceT0 = ctx.setup.traceT0 = SDL_GetTicksNS();
    [[maybe_unused]] auto& firstFramePending = ctx.setup.firstFramePending = false; // the first frame after a load (pipeline and upload warm-up) is not frame time either
    [[maybe_unused]] auto& traceFramesAfterLoad = ctx.setup.traceFramesAfterLoad = -1; // >= 0: counting presented frames since the load ended
    // Bots of a listen server started from the multiplayer create-server screen (openiw2 extension, docs/spec/mp-ui.md):
    // {count, skill}; IW2_MP_BOTS / IW2_MP_BOT_SKILL take precedence.
    [[maybe_unused]] auto& mpMenuBots = ctx.setup.mpMenuBots;
    // Dedicated start (docs/spec/mp-ui.md "Dedicated start"): StartServer with the dedicated choice ends the client; the
    // process goes on as the server with this console window after the window, renderer and audio are gone.
    [[maybe_unused]] auto& dedicatedStart = ctx.setup.dedicatedStart;
    [[maybe_unused]] auto& worldGeneration = ctx.setup.worldGeneration = 0; // counts the levels built; a new level may reuse the old World's address
    [[maybe_unused]] auto& currentMap = ctx.setup.currentMap = menuMode ? std::string() : args[1];
    [[maybe_unused]] auto& world = ctx.setup.world;
    // Listen server (docs/spec/net.md section 11): a local MP game started from the menu (createserver) takes network clients,
    // a map started otherwise only with IW2_LISTEN=1; port net_port / IW2_LISTEN_PORT, default 28960.
    [[maybe_unused]] auto& listenWanted = ctx.setup.listenWanted = std::getenv("IW2_LISTEN") && std::atoi(std::getenv("IW2_LISTEN")) != 0;
    [[maybe_unused]] auto& listenGame = ctx.setup.listenGame;
    [[maybe_unused]] auto& listenServer = ctx.setup.listenServer;
    [[maybe_unused]] auto& listenWorldGeneration = ctx.setup.listenWorldGeneration = -1; // the level the listen server serves
    if (scripts && !menuMode) {
        world = makeWorld(ctx, currentMap, nullptr);
        if (spawnAll) std::cout << "spawned " << world->spawnAllActors() << " actors\n";
    }
    gRebakeWanted = enhancedSettings(ctx).enabled && enhancedSettings(ctx).rebake;
    gRebakeAsync = shot.empty(); // a single shot waits for the bake; a window shows the shipped lightmaps until it is done
    [[maybe_unused]] auto& scene = ctx.setup.scene = menuMode ? emptyScene(dev) : loadScene(dev, vfs, args[1], !world);
    // Objective and other on-screen messages from the level script (client commands obj_update/obj_complete).
    using game::ScreenMessage;
    [[maybe_unused]] auto& screenMessages = ctx.setup.screenMessages;
    // MP centre print (0x4c8020 / 0x4c8360, docs/spec/mp-hud.md): text (with 0x14 / 0x15 segments) and its start (world ms).
    [[maybe_unused]] auto& mpCenterText = ctx.setup.mpCenterText;
    [[maybe_unused]] auto& mpCenterStartMs = ctx.setup.mpCenterStartMs = -1;
    // MP crosshair name (0x4c97c0): the client the crosshair trace last hit and when (world ms).
    [[maybe_unused]] auto& mpCrossClient = ctx.setup.mpCrossClient = -1;
    [[maybe_unused]] auto& mpCrossMs = ctx.setup.mpCrossMs = -1;
    // MP chat (docs/spec/mp-chat.md): the chat lines (client 0x4d0e10) and the message field (chatmodepublic / chatmodeteam).
    [[maybe_unused]] auto& chatBuffer = ctx.setup.chatBuffer;
    // OpenIW2 addition: the session's chat history panel (docs/spec/mp-chat.md "Chat history"); kept across level loads, cleared on disconnect.
    [[maybe_unused]] auto& chatHistory = ctx.setup.chatHistory;
    [[maybe_unused]] auto& chatField = ctx.setup.chatField;
    // Death screen client state (docs/spec/campaign.md "Death screen"): opendeadscreen start (world time,
    // 0xf7966c), time_slow (real ms, 0xf7965c..0xf79668 → frame scale 0x747edc).
    [[maybe_unused]] auto& deadScreenMs = ctx.setup.deadScreenMs = 0;
    [[maybe_unused]] auto& slowStartNs = ctx.setup.slowStartNs = 0;
    [[maybe_unused]] auto& slowEndNs = ctx.setup.slowEndNs = 0;
    [[maybe_unused]] auto& clientSnd = ctx.setup.clientSnd; // mu_play voice (cgame music slot 0); ambient voice (slots 1/2, 0x443080); shell shock and heartbeat loops
    [[maybe_unused]] auto& slowFrom = ctx.setup.slowFrom = 1;
    [[maybe_unused]] auto& slowTo = ctx.setup.slowTo = 1;
    [[maybe_unused]] auto& slowmo = ctx.setup.slowmo = 1;
    [[maybe_unused]] auto& screenFade = ctx.setup.screenFade; // scr_fade (0x4bec70, 0x4bda70)
    // The "fog" server command (client 0x4a5770) goes to World::clientFog: the renderer fog state that a savegame carries.
    [[maybe_unused]] auto& screenBlur = ctx.setup.screenBlur; // scr_blur / clear_blur (0x4beb80, 0x4bebf0), updated per frame (0x4beea0)

    // Effects started by scripts (playfx & co.), simulated by FxSystem and drawn as sprites.
    [[maybe_unused]] auto& fxSystem = ctx.setup.fxSystem;
    {
        auto cache = std::make_shared<std::unordered_map<std::string, std::pair<int, int>>>();
        fxSystem.atlas = [cache, &vfs](const std::string& name) {
            auto it = cache->find(name);
            if (it == cache->end()) {
                std::pair<int, int> rc{1, 1};
                if (const auto md = vfs.read("materials/" + name); md && md->size() > 0x10) rc = {(*md)[0xe], (*md)[0xf]};
                it = cache->emplace(name, rc).first;
            }
            return it->second;
        };
    }
    [[maybe_unused]] auto& efxCache = ctx.setup.efxCache;
    fxSystem.loader = [&ctx](auto&&... v) -> decltype(auto) { return efx(ctx, std::forward<decltype(v)>(v)...); };
    // usePhysics elements trace the world (0x486f70 -> CM_BoxTrace 0x417640: model 0, contents 1, the useBBox box).
    fxSystem.trace = [&world](const game::FVec& a, const game::FVec& b, const game::FVec& mins, const game::FVec& maxs, float& frac, game::FVec& n) {
        if (!world) return false;
        const game::TraceResult tr = world->collision().traceWorld(a, b, mins, maxs, game::Contents::Solid);
        if (tr.startSolid || tr.allSolid || tr.fraction >= 1.0f) return false;
        frac = tr.fraction;
        n = tr.normal;
        return true;
    };
    [[maybe_unused]] auto& fxRight = ctx.setup.fxRight = Vec3{0, -1, 0};
    [[maybe_unused]] auto& fxUp = ctx.setup.fxUp = Vec3{0, 0, 1};
    [[maybe_unused]] auto& viewFlash = ctx.setup.viewFlash = std::make_shared<ViewFlash>();

    // Entity models currently visible in the game world.
    // Client interpolation state: entity origin/angles before the latest server frame and the fraction of the
    // next frame already elapsed (cg.frameInterpolation).
    [[maybe_unused]] auto& levelCaches = ctx.setup.levelCaches; // the caches below and the shadow body: one reset (game::ClientLevelCaches::reset)
    [[maybe_unused]] auto& lerpPrev = *(ctx.setup.lerpPrev = &(levelCaches.lerpPrev));
    // Anim state before the last server frame: the drawn pose is that state advanced by the interpolation fraction, so poses move
    // smoothly with the lerped origin instead of stepping at 20 Hz (the original advances anim time per client frame, 0x4afb70).
    [[maybe_unused]] auto& prevAnim = *(ctx.setup.prevAnim = &(levelCaches.prevAnim));
    [[maybe_unused]] auto& prevTurret = *(ctx.setup.prevTurret = &(levelCaches.prevTurret)); // turret pitch/yaw before the last server frame (drawn interpolated)
    [[maybe_unused]] auto& prevTexScroll = *(ctx.setup.prevTexScroll = &(levelCaches.prevTexScroll)); // vehicle tread accumulator (entityState +0x5c) before the last server frame
    [[maybe_unused]] auto& lerpFrac = ctx.setup.lerpFrac = 1.0f;
    [[maybe_unused]] auto& netClockOffset = ctx.setup.netClockOffset; // network client: server time to this clock (game::heldClockOffset)
    // The effect system's time of this rendered frame: cg.time (0xf708dc) fed in each frame by 0x486b30 (copy +0x4 that plays read,
    // e.g. 0x4855e4); the view flash play (0x4b6c37 -> 0x4853f0) and the particle draw use it. The shot-script steps override it.
    [[maybe_unused]] auto& fxTimeOverride = ctx.setup.fxTimeOverride;
    // r_swapInterval (bool, default 0, latched; gfx 0x100115a3: the D3D presentation interval is 1 when set, else immediate):
    // applied when the window is created and on vid_restart.
    [[maybe_unused]] auto& presentModeDirty = ctx.setup.presentModeDirty = true;
    // The player's turret pose of this rendered frame (pitch, yaw), from the pre-kick view; the gun is drawn with it and
    // the eye (tag_player) is taken at the same pair.
    [[maybe_unused]] auto& playerTurretPose = ctx.setup.playerTurretPose;
    [[maybe_unused]] auto& followTurretPose = ctx.setup.followTurretPose;
    [[maybe_unused]] auto& renderFrameNo = ctx.setup.renderFrameNo = 0;
    [[maybe_unused]] auto& followShake = ctx.setup.followShake; // the screen shake of this rendered frame, for the killcam camera
    [[maybe_unused]] auto& drawnTags = ctx.setup.drawnTags;
    [[maybe_unused]] auto& boltTags = ctx.setup.boltTags; // tags of bolted world effects per entity (filled when played)
    [[maybe_unused]] auto& renderStamp = ctx.setup.renderStamp = 0;
    // World generation: bumped whenever the world is destroyed. A bolt callback of an older generation never touches
    // the (freed) world; endWorldFx also drops every effect and cached tag of the old level.
    [[maybe_unused]] auto& worldGen = ctx.setup.worldGen = 0;
}

} // namespace iw2view
