// Sounds: PCM .wav files, sound aliases (soundaliases/*.csv) and a small software mixer (docs/spec/sound.md).
#pragma once

#include "audio/reverb.h"
#include "audio/roomfx.h"
#include "fs/vfs.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace iw2::audio {

struct Wav {
    int rate = 0;
    int channels = 0;
    std::vector<int16_t> samples; // interleaved
    size_t frames() const { return channels ? samples.size() / size_t(channels) : 0; }
};

// Parses a RIFF WAVE file with 16-bit PCM data. Throws std::runtime_error otherwise.
Wav parseWav(std::span<const uint8_t> data);

struct SoundAlias {
    std::string name;
    std::string file;          // relative to sound/
    float volMin = 1, volMax = 1;
    float pitchMin = 1, pitchMax = 1;
    float distMin = 120, distMax = 0; // distMax 0: not given
    std::string channel;       // "local" plays without position
    bool loop = false;
    bool master = false;       // masterslave column "master" (alias flag 0x2)
    float slavePct = -1;       // masterslave column number 0..1 (alias flag 0x4, +0x30); -1 = not a slave
    bool noWetLevel = false;   // `reverb` column contains "nowetlevel" (alias flag 0x10, 0x429130): the voice gets no reverb send
    bool fullDryLevel = false; // `reverb` column contains "fulldrylevel" (alias flag 0x8); no consumer in the exe, kept for completeness
    // volumefalloffcurve (soundaliases/<name>.vfcurve, alias +0x40): knots (x = normalised distance 0..1, y = gain); an empty
    // column keeps the built-in default curve (0,1)-(1,0) (0x428d22).
    std::vector<std::array<float, 2>> curve{{0, 1}, {1, 0}};
    bool streamed = false;     // `type` column "streamed" (alias +0x12c = 2; empty/"loaded" = 1, 0x428e70): plays from the stream slot pool
    int startDelayMs = 0;      // `startdelay` column (atoi, 0x429579 -> alias +0x3c): the sample starts this many ms after the play call
    float lfePct = 0;          // `lfe percentage` (clamped 0..1, 0x42959d -> alias +0x38); no consumer in the exe
    // `speakermap` (radio/announcer/ambience/music) is read by no parser case (column handler 0x4295c3 is empty): ignored.
    std::string secondary;     // secondaryaliasname
    std::string subtitle;      // `subtitle` column: localised caption key (e.g. SUBTITLE_MOSCOW_RS1_PICKUPRIFLE), original case
};

class SoundAliases {
public:
    // Loads every soundaliases/*.csv; rows whose loadspec excludes `level` (or names other levels) are skipped.
    // Adds the aliases allowed for `level`. With `menuOnly` only rows whose loadspec names "menu" are taken (the front-end and
    // pause-menu sounds).
    // modeTag: the whole-mode loadspec ("all_sp" in single player, "all_mp" in multiplayer; docs/spec/sound.md).
    void load(const fs::Vfs& vfs, const std::string& level, bool menuOnly = false, const std::string& modeTag = "all_sp");
    // The aliases of a level start: the level's own rows plus the interface rows (loadspec "menu") that the pause menu plays
    // in game. Every level start (first map, restart, level change) must go through this, see docs/spec/sound.md.
    void loadLevel(const fs::Vfs& vfs, const std::string& level, const std::string& modeTag = "all_sp") {
        load(vfs, level, false, modeTag);
        load(vfs, "menu", true, modeTag);
    }
    void clear() { aliases_.clear(); }
    // One of the variants with this name (random), nullptr if unknown. A name with a variant stamp ("alias#stamp",
    // soundVariantName) picks the variant from the stamp instead, so every play of that stamp is the same variant.
    const SoundAlias* pick(const std::string& name, std::mt19937& rng) const;
    bool exists(const std::string& name) const;
    // Every variant with this name (tests, tools), nullptr if unknown.
    const std::vector<SoundAlias>* variants(const std::string& name) const;
    size_t size() const { return aliases_.size(); }

private:
    std::map<std::string, std::vector<SoundAlias>> aliases_; // lower-case names
};

using Vec3 = std::array<float, 3>;

// Per-play options of the generic play 0x4423d0 (all defaults keep the plain behaviour).
// An alias name whose variant follows from `stamp` (openiw2: a script sound event played live and again by the killcam
// sounds the same, docs/spec/mp-hud.md "Script sounds in the killcam"); stamp 0 leaves the pick random.
inline std::string soundVariantName(const std::string& alias, int stamp) {
    return stamp == 0 ? alias : alias + "#" + std::to_string(uint32_t(stamp));
}

struct PlayOptions {
    int owner = -1;          // slot owner (entity number, slot +0): sounds of one owner and channel replace each other (0x441b50), and a
                             // new sound prefers to steal its own owner's voice when the pool is full (0x441910). -1 = none (no exclusivity).
    bool dedicated = false;  // music / ambient slots (stream slots 32..34, 0x442df0): outside the shared pools
    bool music = false;      // with `dedicated`: the music slot (stream slot 32, mu_play); a dedicated voice without it is an ambient slot (33 / 34)
    int startOffsetMs = 0;   // start this far into the sample (the start routine's time shift). A streamed sound whose length the offset
                             // reaches is not started at all (stream start 0x4b7325..0x4b7350 in the MP client, docs/spec/sound.md).
    bool refresh = false;    // the caller re-plays a looping alias every frame (0x441f80): the same alias+owner refreshes the running voice,
                             // and sweepLoops() removes it once a frame passes without a refresh
};

// Mixes playing sounds into interleaved stereo float samples. play()/stop()/setListener() run on the game
// thread, mix() on the audio thread.
// The five channel-volume slots of the sound system (0x793a34; set 0x4431f0, clear 0x443390). The scales of the highest active slot apply,
// none active means 1. Slot 1 is the level-end "setchannelvol" (victory screen), 2 the hold-breath blend, 4 shell shock. The stop-all
// routine 0x444730 clears slots 1..4 unless its flag 0x10 is set; it runs on every level load and disconnect (0x40cc80, 0x40ccbd), so a
// slot set by the previous level never reaches the next one.
struct ChannelVolumeSlots {
    static constexpr int kSlots = 5;
    bool active[kSlots] = {};
    float scale[kSlots][11] = {};
    void set(int slot, const float* s) {
        active[slot] = true;
        for (int c = 0; c < 11; ++c) scale[slot][c] = s[c];
    }
    void clear(int slot) { active[slot] = false; }
    void clearAll() { for (int i = 1; i < kSlots; ++i) active[i] = false; }
    void resolve(float* out) const {
        for (int c = 0; c < 11; ++c) out[c] = 1.0f;
        for (int i = kSlots - 1; i >= 0; --i)
            if (active[i]) {
                for (int c = 0; c < 11; ++c) out[c] = scale[i][c];
                return;
            }
    }
};

// Flags of the stop-all routine 0x444730 (docs/spec/sound.md "Stopping sounds"): a set bit keeps that part running.
enum StopAllFlags : unsigned {
    kKeepReverb = 1,      // reverb priority layers 1 and 2 stay active
    kKeepMusic = 2,       // the music stream slot (32) stays open
    kKeepAmbient = 4,     // the two ambient stream slots (33, 34) stay open
    kKeepSamples = 8,     // the 2D and 3D sample voices stay (only the streams are closed)
    kKeepVolumeSlots = 0x10 // the channel-volume slots 1..4 stay set (ChannelVolumeSlots, handled by the caller)
};

class Mixer {
public:
    Mixer(const fs::Vfs& vfs, const SoundAliases& aliases, int outputRate);

    // Starts an alias; `origin` empty plays it at full volume without panning. Returns a handle (0 = nothing).
    int play(const std::string& alias, std::optional<Vec3> origin = std::nullopt, float* duration = nullptr, PlayOptions opt = {});
    // Debug (iw2view IW2_SOUND_LOG=1): prints `[snd] <alias>` for every play() request (`(unknown)` / `(culled)` when nothing starts).
    bool logPlays = false;
    bool logPositions = false; // with logPlays: a [snd-pos] line with the origin, listener distance and distance gain of each 3D start
    // Frame sweep (0x443510..0x4436bc, called once per client frame; not while paused): stops every refresh-mode loop whose stamp is not the
    // previous sweep's time, then makes `soundTimeMs` (0x793db4) the stamp new/refreshed loops get (0x793db8).
    void sweepLoops(int soundTimeMs);
    // Slot pools (0x49eb80: 8 2D samples, 13 streams of which 3 are the dedicated music/ambient slots; the 3D sample count is the Miles provider's
    // "Maximum supported samples", capped at 32 by 0x49ecec: TODO(spec) what the default provider reports, the cap is used).
    static constexpr int kPool3D = 32, kPoolStream = 10, kPool2D = 8;
    // The subtitle key of the alias started by the last play() call (empty when none).
    const std::string& lastSubtitle() const { return lastSubtitle_; }
    void stop(int handle);
    // Stop-all (0x444730): ends every voice except the groups named in `flags` (StopAllFlags), at once and without a fade, and
    // deactivates the reverb layers 1 and 2 unless kKeepReverb. The volume slots are the caller's (ChannelVolumeSlots::clearAll).
    // Runs on every level load (0x40c9c0 at the start of the map load, the cgame init 0x4a5c10), on disconnect and when a cinematic
    // starts or ends, with flags 0. The MP client's CL_Disconnect (0x40cd10 in the patch 1.3 MP executable) calls its stop-all
    // (0x44f940) with no keep flags as well: the dedicated music and ambient streams and the loops go with the rest. `fade`
    // (snd_fade) and the channel scales are the client's per-level state and are reset by its owner.
    void stopAll(unsigned flags = 0);
    void fadeOut(int handle, int ms);
    void fadeIn(int handle, int ms);
    // A looping low/high alias pair blended by fraction f (vehicle engine, cgame 0x4ac8a0 -> 0x4423d0): volume =
    // lerp(low.volMin, high.volMin, f), pitch lerped only at the start; plays the high alias' file (identical to the
    // low one for the shipped vehicle pairs). Returns a handle (0 = nothing).
    int playBlend(const std::string& low, const std::string& high, float f, const Vec3& origin, int owner = -1);
    // Updates a live blend voice (0x441f80 / SetVolume 0x442114) and its position.
    bool setBlend(int handle, float f, const Vec3& origin);
    void setListener(const Vec3& origin, const Vec3& forward, const Vec3& right);
    void mix(float* out, int frames);

    int active() const;
    // Debug: one line per live voice (alias, pool, priority, owner, loop, remaining seconds).
    std::vector<std::string> describeVoices() const;
    // snd_slaveFadeTime (default 500 ms, 0..5000): how long the duck of slave aliases takes to build up / release (0x443bb0).
    int slaveFadeMs = 500;
    float masterVolume = 0.75f; // snd_volume (default 1.0, 0..1) * 0.75 (0x443ab3 -> 0x793a24)
    // Per-channel volume scales (the exe's slot table at 0x793a34 holds {cur,target,step} per channel, applied as
    // master * slot.cur * voice volume, see docs/spec/sound.md) in the port's name-indexed order auto, auto2d, menu, body, item, weapon, voice, local, music, announcer,
    // shellshock (the shell shock channel volumes, shellshock.h); 1 = unchanged.
    float channelScale[11] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    // Pause (0x442dc0 / 0x442df0 / 0x444690: when cl_paused changes, 0x442a30 pauses and 0x442bf0 resumes the playing samples whose
    // channel flag 0x793d6f[channel] is set). The flags are reset to the defaults 0x793d64 (every channel but menu) at sound init and
    // client (re)connects (0x444ba5, 0x40cc80, 0x401610, 0x402940); `openvictoryscreen` (0x4a6d7f) also clears music.
    bool channelPausable[11] = {true, true, false, true, true, true, true, true, true, true, true};
    bool pausedChannels = false;
    void resetPausable() { for (int c = 0; c < 11; ++c) channelPausable[c] = c != 2; }
    // snd_fade (0x4431a0): volume scale moving linearly to `fadeTarget` at `fadeRate` per ms (fadeStep advances it).
    float fadeVolume = 1.0f, fadeTarget = 1.0f, fadeRate = 0.0f;
    void fade(float target, int ms);
    // cl_paused (sound update 0x442dc0 / 0x444660 compare it with the paused flag 0x793a02): pausing (0x442a30) stops every playing
    // voice whose alias channel is pausable (table 0x793d6f, default all but "menu", 0x444ba5..0x444bc9) and marks it; resuming
    // (0x442bf0) continues the marked voices where they stopped. Voices started while paused play.
    void setPaused(bool paused);
    bool paused() const { return paused_; }
    // Level load (docs/spec/campaign.md "Level start timing"): the server spawn (0x4488b0) runs the level's main thread and its first frame
    // during the map load, but the client's first sound update only comes at the end of the load (0x449340 calls 0x402ac0 right
    // before client state 4), so a voice started by the script during the load does not advance until then. While `loading` is set
    // every voice holds its position (a started voice still gets its handle and length); clearing it releases them.
    void setLoading(bool loading);
    bool loading() const { return loading_; }
    void fadeStep(float ms);
    // Environment effects (reverb) state, see audio/reverb.h. `enableReverb` is the dvar snd_enableReverb (default 1).
    // The reverb DSP is Miles' (mss32.dll, third-party), so only the state is modelled.
    void reverbCommand(int prio, const std::string& room, float dry, float wet, float fadeSeconds);
    void deactivateReverbCommand(int prio, float fadeSeconds);
    // Reverb send of a voice (0 without the handle's wet level): the exe passes this to AIL_set_sample_reverb_levels.
    float voiceWetLevel(int handle) const;
    EnvReverb reverb;
    bool enableReverb = true;
    // openiw2 approximation of the room effect (audio/roomfx.h): voices feed it by their wet level while the active room
    // has parameters (the shell-shock room "underwater"). Off: the room effect stays silent as before (env IW2_ROOM_FX=0).
    bool roomFx = true;

private:
    std::string lastSubtitle_;
    bool paused_ = false;
    bool loading_ = false;
    struct Voice {
        int handle = 0;
        std::shared_ptr<const Wav> wav;
        double pos = 0;
        double step = 1; // source frames per output frame
        float volume = 1;
        std::optional<Vec3> origin;
        float distMin = 0, distMax = 0;
        bool loop = false;
        bool blend = false;
        float gain = 1, fadeRate = 0; // per-voice fade (fadeRate = gain lost per output frame, negative = fade in)
        bool master = false;
        float slavePct = -1;
        bool noWet = false;
        bool held = false;
        int owner = -1;           // slot +0
        int prio = 0;             // slot +4: the exe channel number (auto 0, auto2d 1, menu 2, weapon 3, voice 4, item 5, body 6, local 7, music 8, announcer 9, shellshock 10)
        int pool = 0;             // 0 = 2D, 1 = 3D, 2 = stream (0x441ce0 / 0x441e10)
        bool dedicated = false;
        bool music = false;       // dedicated voice of the music slot
        bool refresh = false;
        int stamp = 0;            // slot +0xc (0x793dc8)
        std::string name, name2;  // alias names compared by 0x441f80
        double delayFrames = 0;   // alias startdelay, in output frames // paused by setPaused (the exe's per-voice paused byte)
        int chan = -1; // index into kChannels (the alias `channel` column), -1 = unknown
        float volLow = 0, volHigh = 0;
        float dmaxLow = 0, dmaxHigh = 0; // blend voices: dist_max of the two aliases
        std::vector<std::array<float, 2>> curve{{0, 1}, {1, 0}};
    };
    std::shared_ptr<const Wav> load(const std::string& file);
    void gains(const Voice& v, float& left, float& right) const;
    static float falloff(const Voice& v, float dist);
    bool blendCulled(const Voice& v, float f, const Vec3& origin) const;

    const fs::Vfs& vfs_;
    const SoundAliases& aliases_;
    int rate_;
    std::mt19937 rng_{1234};
    std::map<std::string, std::shared_ptr<const Wav>> cache_;
    mutable std::mutex mutex_;
    std::vector<Voice> voices_;
    Vec3 listener_{0, 0, 0}, forward_{1, 0, 0}, right_{0, -1, 0};
    int nextHandle_ = 1;
    double reverbMs_ = 0;
    RoomFx roomFx_;
    int roomFxRoom_ = -1;      // room type the room effect state belongs to (-1 none)
    std::vector<float> send_;  // this mix's room send (mono)
    double fadeMs_ = 0;
    int stampNow_ = 0; // 0x793db8
    int allocSlot(Voice& v);
    float duck_ = 0; // 0x793cfc: 0..1, rises while a master voice plays
};

} // namespace iw2::audio
