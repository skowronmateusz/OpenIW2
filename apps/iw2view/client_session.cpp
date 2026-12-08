// iw2view client: the window, the start-up movies and the resets of the client state.
#include "client_state.h"

namespace iw2view {

// Window pixels to the 640x480 virtual screen (4:3 area centred horizontally, as the HUD).
std::array<float, 2> toVirtual(ClientState& ctx, float wx, float wy) {
    auto& window = ctx.window.window;
    int pw = 0, ph = 0, ww = 0, wh = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    SDL_GetWindowSize(window, &ww, &wh);
    const float sc = float(ph) / 480.0f;
    const float left = (float(pw) - 640.0f * sc) * 0.5f;
    return std::array<float, 2>{(wx * float(pw) / float(std::max(ww, 1)) - left) / sc, wy * float(ph) / float(std::max(wh, 1)) / sc};
}

bool playCinematic(ClientState& ctx, const std::string& rawName, bool skippable, bool letterbox, bool loop) {
    auto& audioOn = ctx.opt.audioOn;
    auto& renderer = ctx.opt.renderer;
    auto& vfs = ctx.session.vfs;
    auto& mixer = *ctx.setup.mixer;
    auto& audioStream = ctx.setup.audioStream;
    auto& dev = ctx.setup.dev;
    auto& uiCvars = ctx.setup.uiCvars;
    auto& cam = ctx.hud.cam;
    auto& window = ctx.window.window;
    auto& running = ctx.window.running;
    auto& stopAllSounds = ctx.window.stopAllSounds;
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
}

// The scripted `cinematic <name> 0` (flags 0): skippable, no letterbox, no loop.
bool playScripted(ClientState& ctx, const std::string& n) {
    return playCinematic(ctx, n, true, false, false);
}

// The client state that is bound to one level instance: its entities (by number), its animation data (the player's shadow
// body and the interpolation caches hold animation states that point into it) and what is drawn or kept of them (effects with
// their bolts, the view weapon, the killcam, the predicted weapon). It is the one reset of a level that ends or restarts: a
// level change and a disconnect (resetClientState), the host's in-place fast restart and a network client's server command
// B / n (the restart block of the frame loop) all run it, so nothing the old level's data was read from survives. The
// World may have been rebuilt in the same object (World::instanceId() differs), so no cache here may be keyed by its address.
void resetLevelBoundState(ClientState& ctx) {
    auto& viewFlash = ctx.setup.viewFlash;
    auto& levelCaches = ctx.setup.levelCaches;
    auto& pweapon = ctx.items.pweapon;
    auto& viewImp = ctx.items.viewImp;
    auto& lastLandSeq = ctx.items.lastLandSeq;
    auto& lastEventSeq = ctx.items.lastEventSeq;
    auto& netPredictedWeapon = ctx.items.netPredictedWeapon;
    auto& netPredictedTurret = ctx.items.netPredictedTurret;
    auto& netWeaponSnapshot = ctx.items.netWeaponSnapshot;
    auto& weaponSelect = ctx.items.weaponSelect;
    auto& weaponWritten = ctx.items.weaponWritten;
    auto& prevSelect = ctx.items.prevSelect;
    auto& shadowBody = ctx.items.shadowBody;
    auto& killcamRig = ctx.items.killcamRig;
    auto& damageIcons = ctx.commands.damageIcons;
    auto& lastDamageEvent = ctx.commands.lastDamageEvent;
    auto& hudKillcam = ctx.hud.hudKillcam;
    auto& havePrevBody = ctx.window.havePrevBody;
    auto& haveTickBodyPrev = ctx.window.haveTickBodyPrev;
    shadowBody.dropLevel();
    levelCaches.reset(); // the interpolation caches and the shadow body
    endWorldFx(ctx);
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
}

int resetClientState(ClientState& ctx, const char* why) {
    auto& remoteView = ctx.opt.remoteView;
    auto& netKillcam = ctx.opt.netKillcam;
    auto& mixer = *ctx.setup.mixer;
    auto& input = ctx.setup.input;
    auto& subtitles = ctx.setup.subtitles;
    auto& compassSpring = ctx.setup.compassSpring;
    auto& pointerSpring = ctx.setup.pointerSpring;
    auto& cursorHint = ctx.setup.cursorHint;
    auto& hudFade = ctx.setup.hudFade;
    auto& mpSb = ctx.setup.mpSb;
    auto& mpIntermissionView = ctx.setup.mpIntermissionView;
    auto& screenMessages = ctx.setup.screenMessages;
    auto& mpCenterText = ctx.setup.mpCenterText;
    auto& mpCenterStartMs = ctx.setup.mpCenterStartMs;
    auto& mpCrossClient = ctx.setup.mpCrossClient;
    auto& mpCrossMs = ctx.setup.mpCrossMs;
    auto& chatBuffer = ctx.setup.chatBuffer;
    auto& chatHistory = ctx.setup.chatHistory;
    auto& chatField = ctx.setup.chatField;
    auto& deadScreenMs = ctx.setup.deadScreenMs;
    auto& slowStartNs = ctx.setup.slowStartNs;
    auto& slowEndNs = ctx.setup.slowEndNs;
    auto& slowFrom = ctx.setup.slowFrom;
    auto& slowTo = ctx.setup.slowTo;
    auto& slowmo = ctx.setup.slowmo;
    auto& screenFade = ctx.setup.screenFade;
    auto& screenBlur = ctx.setup.screenBlur;
    auto& lerpFrac = ctx.setup.lerpFrac;
    auto& netClockOffset = ctx.setup.netClockOffset;
    auto& vmMotion = ctx.items.vmMotion;
    auto& recoil = ctx.items.recoil;
    auto& hostWeaponStatePrev = ctx.items.hostWeaponStatePrev;
    auto& viewShake = ctx.items.viewShake;
    auto& aimBlend = ctx.items.aimBlend;
    auto& aimBlendWeapon = ctx.items.aimBlendWeapon;
    auto& netPredictor = ctx.items.netPredictor;
    auto& netPredictorFor = ctx.items.netPredictorFor;
    auto& breathWeapon = ctx.items.breathWeapon;
    auto& gunBobAngles = ctx.items.gunBobAngles;
    auto& rawGunBob = ctx.items.rawGunBob;
    auto& rawGunBobPrev = ctx.items.rawGunBobPrev;
    auto& netWeaponSelection = ctx.items.netWeaponSelection;
    auto& invalidCmd = ctx.console.invalidCmd;
    auto& menuEnv = ctx.console.menuEnv;
    auto& mantleHint = ctx.commands.mantleHint;
    auto& hudAimSpread = ctx.commands.hudAimSpread;
    auto& hudViewHeight = ctx.commands.hudViewHeight;
    auto& drawnGunAim = ctx.commands.drawnGunAim;
    auto& gunAimDelay = ctx.commands.gunAimDelay;
    auto& lastWeaponCycleMs = ctx.window.lastWeaponCycleMs;
    auto& cgOffhand = ctx.window.cgOffhand;
    auto& gameClock = ctx.window.gameClock;
    auto& camLinkLerp = ctx.window.camLinkLerp;
    auto& wasDead = ctx.window.wasDead;
    auto& bobAngles = ctx.window.bobAngles;
    auto& stopAllSounds = ctx.window.stopAllSounds;
    auto& shockEnd = ctx.window.shockEnd;
    auto& breathSnd = ctx.window.breathSnd;
    auto& victoryVol = ctx.window.victoryVol;
    auto& binocDamageEvent = ctx.window.binocDamageEvent;
    auto& netFog = ctx.window.netFog;
    auto& netAmbient = ctx.window.netAmbient;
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
    resetLevelBoundState(ctx);
    gameClock = 0;
    lerpFrac = 0.0f;
    wasDead = false;
    bobAngles = {0, 0};
    camLinkLerp = false;
    std::cout << "[reset] client state (" << why << "): " << voices << " voice(s) stopped\n";
    return voices;
}

} // namespace iw2view
