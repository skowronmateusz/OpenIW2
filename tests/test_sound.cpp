// Tests for WAV parsing and the mixer's distance attenuation, with synthetic data.

#include <set>
#include <unistd.h>
#include <string>
#include "audio/decode.h"
#include "audio/reverb.h"
#include "audio/sound.h"

#include "fs/vfs.h"
#include <random>

#include <cmath>
#include <cstdlib>
#include <string>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <iostream>

namespace {

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

void put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i))); }
void put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(uint8_t(x)); v.push_back(uint8_t(x >> 8)); }

std::vector<uint8_t> makeWav(const std::vector<int16_t>& samples, int rate) {
    std::vector<uint8_t> v{'R', 'I', 'F', 'F'};
    put32(v, uint32_t(36 + samples.size() * 2));
    for (char c : std::string("WAVEfmt ")) v.push_back(uint8_t(c));
    put32(v, 16);
    put16(v, 1); put16(v, 1); put32(v, uint32_t(rate)); put32(v, uint32_t(rate * 2)); put16(v, 2); put16(v, 16);
    for (char c : std::string("data")) v.push_back(uint8_t(c));
    put32(v, uint32_t(samples.size() * 2));
    for (int16_t s : samples) put16(v, uint16_t(s));
    return v;
}

void writeFile(const std::filesystem::path& p, const std::string& text) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

// Distance falloff curves (0x441590 / 0x420b40) and master/slave ducking (0x443bb0 / 0x4a0cf0) through the real mixer.
void testMixer() {
    namespace fsys = std::filesystem;
    const fsys::path dir = fsys::temp_directory_path() / ("iw2_test_sound_main_" + std::to_string(::getpid()));
    fsys::remove_all(dir);
    const auto wav = makeWav(std::vector<int16_t>(48000, 16384), 48000);
    fsys::create_directories(dir / "sound");
    std::ofstream(dir / "sound" / "c.wav", std::ios::binary).write(reinterpret_cast<const char*>(wav.data()), std::streamsize(wav.size()));
    writeFile(dir / "soundaliases" / "t.vfcurve", "SNDCURVE\n3\n0 1\n0.5 0.2\n1 0\n");
    writeFile(dir / "soundaliases" / "t.csv",
              "name,file,vol_min,vol_max,dist_min,dist_max,volumefalloffcurve,masterslave\n"
              "curved,c.wav,1,1,100,300,t,\n"
              "linear,c.wav,1,1,100,300,,\n"
              "boss,c.wav,1,1,,,,master\n"
              "minion,c.wav,1,1,,,,0.5\n");
    writeFile(dir / "soundaliases" / "p.csv",
              "name,file,vol_min,vol_max,dist_min,dist_max,channel,type,loop,startdelay,secondaryaliasname,lfe percentage,speakermap\n"
              "w3d,c.wav,1,1,100,200,weapon,,,,,,\n"
              "v3d,c.wav,1,1,100,200,voice,,,,,,\n"
              "bodyx,c.wav,1,1,100,200,body,,,,,0.5,radio\n"
              "stream,c.wav,1,1,100,200,voice,streamed,,,,,\n"
              "lp,c.wav,1,1,100,200,weapon,,looping,,,,\n"
              "dly,c.wav,1,1,100,200,local,,,10,,,\n"
              "sec,c.wav,1,1,100,200,weapon,,,,secsub,,\n"
              "secsub,c.wav,1,1,100,200,weapon,,,,,,\n"
              "bl0,c.wav,0,0,1,500,auto,,looping,,,,\n"
              "bl1,c.wav,0.5,0.5,30,700,auto,,looping,,,,\n");
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(dir);
    iw2::audio::SoundAliases al;
    al.load(vfs, "test");
    CHECK(al.exists("curved") && al.exists("minion"));

    auto level = [&](const char* alias, float distance) {
        iw2::audio::Mixer m(vfs, al, 48000);
        m.masterVolume = 1.0f;
        m.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
        m.play(alias, iw2::audio::Vec3{distance, 0, 0});
        std::vector<float> out(2 * 64);
        m.mix(out.data(), 64);
        return out[2 * 63] / 0.25f; // 0.5 full scale wav, mono centre pan = half per channel
    };
    CHECK(std::fabs(level("curved", 50) - 1.0f) < 1e-3f);   // inside dist_min
    CHECK(std::fabs(level("curved", 200) - 0.2f) < 1e-3f);  // t = 0.5 -> knot (0.5, 0.2)
    CHECK(std::fabs(level("curved", 150) - 0.6f) < 1e-3f);  // t = 0.25 -> halfway between 1 and 0.2
    CHECK(level("curved", 300) == 0.0f);                    // t >= 1
    CHECK(std::fabs(level("linear", 200) - 0.5f) < 1e-3f);  // default curve (0,1)-(1,0)

    // Pan: a source on the left (listener right = -y, so +y is left) plays only in the left channel at full level.
    {
        iw2::audio::Mixer m(vfs, al, 48000);
        m.masterVolume = 1.0f;
        m.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
        m.play("curved", iw2::audio::Vec3{0, 50, 0});
        std::vector<float> out(2 * 64);
        m.mix(out.data(), 64);
        CHECK(std::fabs(out[2 * 63] - 0.5f) < 1e-3f && std::fabs(out[2 * 63 + 1]) < 1e-3f);
    }

    // The start offset (the start routine's time shift; docs/spec/sound.md "Shell shock end sounds"): a sound starts that far into
    // its sample, and one whose length the offset reaches is not started. c.wav is one second long.
    {
        iw2::audio::Mixer so(vfs, al, 48000);
        so.masterVolume = 1.0f;
        so.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
        iw2::audio::PlayOptions late;
        late.startOffsetMs = 1000;
        CHECK(so.play("stream", iw2::audio::Vec3{50, 0, 0}, nullptr, late) == 0 && so.active() == 0);
        late.startOffsetMs = 7983;
        CHECK(so.play("stream", iw2::audio::Vec3{50, 0, 0}, nullptr, late) == 0 && so.active() == 0);
        late.startOffsetMs = 900;
        CHECK(so.play("stream", iw2::audio::Vec3{50, 0, 0}, nullptr, late) != 0 && so.active() == 1);
        std::vector<float> o(2 * 4800);
        so.mix(o.data(), 2400);
        CHECK(so.active() == 1 && o[2 * 2399] != 0.0f); // 50 ms on: still the last tenth of the sample
        so.mix(o.data(), 4800);
        CHECK(so.active() == 0);                        // 150 ms on: over, where a sound started at 0 has 850 ms left
        CHECK(so.play("stream", iw2::audio::Vec3{50, 0, 0}) != 0);
        so.mix(o.data(), 4800);
        so.mix(o.data(), 4800);
        CHECK(so.active() == 1);
    }

    // Ducking: a slave (0.5) is lowered by 1 - duck * 0.5 while a master plays; the duck builds over snd_slaveFadeTime.
    iw2::audio::Mixer m(vfs, al, 48000);
    m.masterVolume = 1.0f;
    m.slaveFadeMs = 100;
    m.play("minion");
    std::vector<float> out(2 * 2400);
    m.mix(out.data(), 2400);
    CHECK(std::fabs(out[2 * 2399] - 0.25f) < 1e-3f); // no master yet
    m.play("boss");
    m.mix(out.data(), 2400); // half the fade time: duck 0.5 -> slave factor 0.75, plus the master at 0.5
    CHECK(std::fabs(out[2 * 2399] - (0.25f * 0.75f + 0.25f)) < 1e-3f);
    m.mix(out.data(), 2400); // full duck: slave factor 0.5
    CHECK(std::fabs(out[2 * 2399] - (0.25f * 0.5f + 0.25f)) < 1e-3f);
    // Slot pools, steal priority, culling, channel exclusivity, loop refresh/sweep, startdelay (0x4423d0 family).
    {
        using iw2::audio::Mixer;
        iw2::audio::Mixer p(vfs, al, 48000);
        p.masterVolume = 1.0f;
        p.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
        const iw2::audio::Vec3 near{50, 0, 0};
        CHECK(al.exists("bodyx"));
        // culled beyond dist_max (200): no voice, handle 0; a local-channel sound is never culled
        CHECK(p.play("w3d", iw2::audio::Vec3{500, 0, 0}) == 0 && p.active() == 0);
        CHECK(p.play("dly", iw2::audio::Vec3{500, 0, 0}) != 0);
        p.stop(1);
        // 3D pool of 8: the ninth equal-priority sound steals the earliest-ending one; a lower-priority (voice=4 vs weapon=3 is higher) rules:
        for (int i = 0; i < Mixer::kPool3D; i++) CHECK(p.play("v3d", near) != 0);
        CHECK(p.play("w3d", near) == 0); // weapon (3) < voice (4): nothing stealable
        CHECK(p.active() == Mixer::kPool3D);
        CHECK(p.play("v3d", near) != 0 && p.active() == Mixer::kPool3D); // equal priority steals
        std::vector<float> o2(2 * 480);
        p.mix(o2.data(), 480);
        iw2::audio::Mixer q(vfs, al, 48000);
        q.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
        for (int i = 0; i < Mixer::kPool3D; i++) q.play("w3d", near);
        CHECK(q.play("v3d", near) != 0 && q.active() == Mixer::kPool3D); // voice (4) steals a weapon (3) voice
        // owner preference: with the pool full, a sound steals the voice of its own owner first
        iw2::audio::Mixer r(vfs, al, 48000);
        r.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
        std::vector<int> hs;
        for (int i = 0; i < Mixer::kPool3D; i++) hs.push_back(r.play("bodyx", near, nullptr, {.owner = 100 + i}));
        const int fresh = r.play("bodyx", near, nullptr, {.owner = 105});
        CHECK(fresh != 0);
        r.mix(o2.data(), 1); // the owner-105 voice (index 5) is gone, owner 100 (first, lowest) stayed
        r.stop(hs[5]); // already replaced by the same-owner exclusivity: no change
        CHECK(r.active() == Mixer::kPool3D);
        r.stop(hs[0]);
        CHECK(r.active() == Mixer::kPool3D - 1);
        // channel exclusivity: same owner + channel replaces; auto / secondary-less rule
        iw2::audio::Mixer x(vfs, al, 48000);
        x.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
        x.play("w3d", near, nullptr, {.owner = 7});
        x.play("w3d", near, nullptr, {.owner = 7});
        CHECK(x.active() == 1);
        x.play("w3d", near, nullptr, {.owner = 8});
        CHECK(x.active() == 2);
        x.play("sec", near, nullptr, {.owner = 9}); // secondary first, the primary (with a secondary) does not stop it
        CHECK(x.active() == 4);
        // stream pool of 10; dedicated music/ambient voices are outside it
        iw2::audio::Mixer y(vfs, al, 48000);
        y.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
        for (int i = 0; i < 3; i++) y.play("stream", near, nullptr, {.dedicated = true});
        for (int i = 0; i < Mixer::kPoolStream; i++) CHECK(y.play("stream", near) != 0);
        CHECK(y.active() == 3 + Mixer::kPoolStream);
        CHECK(y.play("stream", near) != 0 && y.active() == 3 + Mixer::kPoolStream);
        // Stop-all (0x444730) at a level load: flags 0 end the music track, both ambient tracks, the shared streams, the 2D/3D
        // samples and loops alike, and deactivate reverb layers 1 and 2 (bug: the decoytown music played on into the next map).
        {
            iw2::audio::Mixer s(vfs, al, 48000);
            s.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
            auto fill = [&] {
                s.play("stream", near, nullptr, {.dedicated = true, .music = true}); // music slot
                s.play("stream", near, nullptr, {.dedicated = true});                // ambient slot
                s.play("stream", near);                                              // shared stream
                s.play("w3d", near, nullptr, {.owner = 7});                          // 3D sample
                s.play("lp", near, nullptr, {.owner = 3, .refresh = true});          // loop
                s.reverb.activateCommand(1, "cave", 1.0f, 0.5f, 0.0f);
            };
            fill();
            CHECK(s.active() == 5 && s.reverb.activeSlot() == 1);
            s.stopAll(0);
            CHECK(s.active() == 0 && s.reverb.activeSlot() == 0);
            // flag bits keep their group: 2 music, 4 ambient, 8 samples (streams still close), 1 reverb
            fill();
            s.stopAll(iw2::audio::kKeepMusic);
            CHECK(s.active() == 1);
            s.stopAll(0);
            fill();
            s.stopAll(iw2::audio::kKeepAmbient);
            CHECK(s.active() == 1);
            s.stopAll(0);
            fill();
            s.stopAll(iw2::audio::kKeepSamples | iw2::audio::kKeepReverb);
            CHECK(s.active() == 2 && s.reverb.activeSlot() == 1);
            s.stopAll(0);
            CHECK(s.active() == 0 && s.reverb.activeSlot() == 0);
            // a voice started after the stop-all (the new level's script) plays normally
            CHECK(s.play("stream", near, nullptr, {.dedicated = true, .music = true}) != 0 && s.active() == 1);
        }
        // loop refresh / sweep (0x441f80, 0x443510)
        iw2::audio::Mixer l(vfs, al, 48000);
        l.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
        const int h1 = l.play("lp", near, nullptr, {.owner = 3, .refresh = true});
        CHECK(h1 != 0 && l.play("lp", near, nullptr, {.owner = 3, .refresh = true}) == h1 && l.active() == 1); // refreshed, not restarted
        CHECK(l.play("lp", near, nullptr, {.owner = 4, .refresh = true}) != h1 && l.active() == 2);       // another owner: its own loop
        l.sweepLoops(10); // both carry the initial stamp: survive; the stamp becomes 10
        CHECK(l.active() == 2);
        l.play("lp", near, nullptr, {.owner = 3, .refresh = true}); // refresh owner 3 only
        l.sweepLoops(20);
        CHECK(l.active() == 1);
        l.sweepLoops(30);
        CHECK(l.active() == 0);
        // low/high blend (0x4ac8a0 -> 0x4423d0): culled beyond the lerped dist_max (500..700), volume lerped, a culled running voice is gone
        iw2::audio::Mixer bm(vfs, al, 48000);
        bm.masterVolume = 1.0f;
        bm.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
        CHECK(bm.playBlend("bl0", "bl1", 0.5f, {650, 0, 0}) == 0 && bm.active() == 0); // lerp(500, 700) = 600
        const int bh = bm.playBlend("bl0", "bl1", 0.5f, {550, 0, 0}, 12);
        CHECK(bh != 0 && bm.active() == 1);
        CHECK(bm.setBlend(bh, 0.9f, {650, 0, 0}) && bm.active() == 1); // lerp(500, 700, 0.9) = 680
        CHECK(!bm.setBlend(bh, 0.1f, {650, 0, 0}) && bm.active() == 0); // 520 < 650: culled
        CHECK(!bm.setBlend(bh, 0.1f, {10, 0, 0}));                      // gone stays gone
        // 14 tanks with two blend helpers each fit the 3D pool: no helper steals another one's voice, so no loop restarts (libya).
        std::vector<int> tanks;
        for (int i = 0; i < 28; i++) tanks.push_back(bm.playBlend("bl0", "bl1", 0.5f, {100, 0, 0}, 0x1000 + i));
        for (int frame = 0; frame < 3; frame++)
            for (int h : tanks) CHECK(h != 0 && bm.setBlend(h, 0.5f, {100, 0, 0}));
        // startdelay 10 ms: silent for 480 frames at 48 kHz, then plays
        iw2::audio::Mixer d(vfs, al, 48000);
        d.masterVolume = 1.0f;
        d.play("dly");
        std::vector<float> od(2 * 960);
        d.mix(od.data(), 960);
        CHECK(od[2 * 479] == 0.0f && od[2 * 480 + 2] > 0.1f);
    }

    // snd_fade (0x4431a0 / 0x443a21): the master scale moves linearly to the target over the given ms and stops there.
    m.fade(0.0f, 1000);
    m.mix(out.data(), 2400); // 50 ms of 1000
    CHECK(std::fabs(m.fadeVolume - 0.95f) < 1e-3f);
    for (int i = 0; i < 25; i++) m.mix(out.data(), 2400);
    CHECK(m.fadeVolume == 0.0f);
    m.fade(1.0f, 0); // 0 ms sets it at once
    CHECK(m.fadeVolume == 1.0f);
    fsys::remove_all(dir);
}

} // namespace

// Channel volume slots (0x793a34): the highest active slot wins; the stop-all routine (0x444730) clears slots 1..4, so the victory
// screen's channel volumes do not leak into the next level (bug: nothing but music and menu was audible after demolition).
static void testVolumeSlots() {
    iw2::audio::ChannelVolumeSlots s;
    float out[11];
    s.resolve(out);
    CHECK(out[5] == 1.0f);
    float victory[11], shock[11];
    for (int c = 0; c < 11; ++c) victory[c] = c == 8 ? 1.0f : 0.0f, shock[c] = 0.5f;
    s.set(1, victory);
    s.resolve(out);
    CHECK(out[5] == 0.0f && out[8] == 1.0f);
    s.set(4, shock);
    s.resolve(out);
    CHECK(out[5] == 0.5f);
    s.clear(4);
    s.resolve(out);
    CHECK(out[5] == 0.0f);
    s.clearAll();
    s.resolve(out);
    for (int c = 0; c < 11; ++c) CHECK(out[c] == 1.0f);
}

// The room effect (audio/roomfx.h, an openiw2 approximation of the Miles room DSP): only rooms with parameters are rendered (the
// shell-shock room "underwater"); a voice feeds it by its wet level, an alias with `nowetlevel` does not, and the dry signal is
// unchanged.
static void testRoomFx() {
    namespace fsys = std::filesystem;
    CHECK(iw2::audio::roomFxParams(iw2::audio::EnvReverb::roomIndex("underwater")).has_value());
    CHECK(!iw2::audio::roomFxParams(iw2::audio::EnvReverb::roomIndex("generic")).has_value());
    CHECK(!iw2::audio::roomFxParams(iw2::audio::EnvReverb::roomIndex("stonecorridor")).has_value());
    {
        // An impulse comes back as a decaying tail after the predelay; silence stays silent.
        iw2::audio::RoomFx fx(48000);
        const auto p = *iw2::audio::roomFxParams(iw2::audio::EnvReverb::roomIndex("underwater"));
        std::vector<float> send(48000, 0.0f), out(2 * 48000, 0.0f);
        send[0] = 1.0f;
        fx.process(send.data(), out.data(), 48000, p);
        auto energy = [&](int from, int to) {
            double e = 0;
            for (int i = from; i < to; ++i) e += double(out[size_t(i) * 2]) * out[size_t(i) * 2];
            return e;
        };
        CHECK(energy(0, 400) == 0.0);                       // within the predelay
        CHECK(energy(2400, 9600) > 0.0);                    // the tail
        CHECK(energy(38400, 48000) < energy(2400, 9600));   // it decays
        CHECK(out[2 * 4000] == out[2 * 4000 + 1]);          // the same in both channels
        std::fill(send.begin(), send.end(), 0.0f);
        fx.reset();
        std::fill(out.begin(), out.end(), 0.0f);
        fx.process(send.data(), out.data(), 48000, p);
        CHECK(energy(0, 48000) == 0.0);
    }
    const fsys::path dir = fsys::temp_directory_path() / ("iw2_test_roomfx_" + std::to_string(::getpid()));
    fsys::remove_all(dir);
    const auto wav = makeWav(std::vector<int16_t>(4800, 16384), 48000); // 0.1 s
    fsys::create_directories(dir / "sound");
    std::ofstream(dir / "sound" / "c.wav", std::ios::binary).write(reinterpret_cast<const char*>(wav.data()), std::streamsize(wav.size()));
    writeFile(dir / "soundaliases" / "r.csv",
              "name,file,vol_min,vol_max,channel,reverb\n"
              "say,c.wav,1,1,voice,\n"
              "click,c.wav,1,1,menu,nowetlevel\n");
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(dir.string());
    iw2::audio::SoundAliases al;
    al.load(vfs, "test");
    // Output of one alias: the first 0.05 s (while it plays) and the 0.1 s after it ended.
    auto run = [&](const char* alias, const char* room, float wet, bool fxOn, float& during, double& tail) {
        iw2::audio::Mixer m(vfs, al, 48000);
        m.masterVolume = 1.0f;
        m.roomFx = fxOn;
        if (room) m.reverbCommand(2, room, 1.0f, wet, 0.0f);
        m.play(alias);
        std::vector<float> out(2 * 2400);
        m.mix(out.data(), 240);
        during = out[2 * 100];
        m.mix(out.data(), 2400);
        m.mix(out.data(), 2400); // the voice ends at frame 4800
        m.mix(out.data(), 2400); // frames 5040..7440: only the room tail
        tail = 0;
        for (size_t i = 0; i < out.size(); ++i) tail += double(out[i]) * out[i];
    };
    float dryPlain = 0, dryFx = 0, d = 0;
    double tailPlain = 0, tailFx = 0, t = 0;
    run("say", nullptr, 0, true, dryPlain, tailPlain);
    run("say", "underwater", 1.0f, true, dryFx, tailFx);
    CHECK(tailPlain == 0.0 && tailFx > 0.0);       // the voice's wet send rings on after it ended
    CHECK(dryFx == dryPlain && dryPlain != 0.0f);  // the dry signal is unchanged (before the predelay ends)
    run("say", "underwater", 0.0f, true, d, t);
    CHECK(t == 0.0);                               // wet 0: no send
    run("say", "underwater", 1.0f, false, d, t);
    CHECK(t == 0.0);                               // switched off (IW2_ROOM_FX=0)
    run("say", "generic", 1.0f, true, d, t);
    CHECK(t == 0.0);                               // a room without parameters is not rendered
    run("click", "underwater", 1.0f, true, d, t);
    CHECK(t == 0.0);                               // nowetlevel alias
    std::error_code ec;
    fsys::remove_all(dir, ec);
}

int main() {
    testRoomFx();
    testVolumeSlots();
    const auto bytes = makeWav({100, -200, 16384}, 22050);
    const auto w = iw2::audio::parseWav(bytes);
    CHECK(w.rate == 22050 && w.channels == 1 && w.frames() == 3);
    CHECK(w.samples[2] == 16384);

    bool threw = false;
    try { iw2::audio::parseWav(std::vector<uint8_t>{1, 2, 3}); } catch (const std::exception&) { threw = true; }
    CHECK(threw);

    // decodeSound picks the parser by extension: WAV data under a .wav name, the MP3 decoder for .mp3.
    CHECK(iw2::audio::decodeSound(bytes, "a/b.WAV").frames() == 3);
    threw = false;
    try { iw2::audio::decodeSound(std::vector<uint8_t>(64, 0), "music/x.MP3"); } catch (const std::exception&) { threw = true; }
    CHECK(threw);

    testMixer();

    {
        using iw2::audio::EnvReverb;
        CHECK(EnvReverb::roomIndex("generic") == 0 && EnvReverb::roomIndex("psychotic") == 25 && EnvReverb::roomIndex("x") == -1);
        EnvReverb r;
        CHECK(r.wet() == 0 && r.activeSlot() == 0);
        // level slot: wet ramps 0 -> 0.5 over 1000 ms
        CHECK(r.activateCommand(1, "cave", 1.0f, 0.5f, 1.0f));
        CHECK(r.activeSlot() == 1 && r.roomType() == 8);
        r.tick(500);
        CHECK(std::fabs(r.wet() - 0.25f) < 1e-4f);
        // shellshock outranks level; the level one stays stored
        CHECK(r.activate(2, 22, 1.0f, 1.0f, 0));
        CHECK(r.activeSlot() == 2 && r.roomType() == 22);
        r.tick(1);
        CHECK(r.wet() == 1.0f);
        // a lower slot while a higher is active only stores
        CHECK(r.activate(1, 3, 1.0f, 0.1f, 0) && r.activeSlot() == 2);
        // deactivating the active slot falls back to the level slot, wet moves to its target
        CHECK(r.deactivate(2, 100) && r.activeSlot() == 1 && r.roomType() == 3);
        r.tick(200);
        CHECK(std::fabs(r.wet() - 0.1f) < 1e-4f);
        CHECK(r.deactivate(1, 0) && r.activeSlot() == 0);
        r.tick(5);
        CHECK(r.wet() == 0.0f);
        CHECK(!r.activate(1, 0, 1.5f, 0.5f, 0) && !r.activate(1, 99, 1, 0.5f, 0) && !r.activate(0, 0, 1, 0.5f, 0));
        CHECK(r.voiceWet(true) == 0.0f && r.voiceWet(false, false) == 0.0f);
    }

    // Real data (IW2_MAIN): one-shot player sounds end; nothing stays in the mixer.
    if (const char* main = std::getenv("IW2_MAIN")) {
        iw2::fs::Vfs vfs;
        vfs.mountDirectory(main);
        iw2::audio::SoundAliases al;
        al.load(vfs, "toujane");
        // German battle chatter (docs/spec/sound.md "Battle chatter notify"): the aliases are in the shipped tables and their files
        // open through the case-insensitive VFS (aliases name battlechatter/ge/..., the localized packs store Sound/Battlechatter/GE/...).
        // The "Missing Sound" print comes from distance-culled lines, as in the original, not from a missing alias or file.
        {
            iw2::audio::SoundAliases ge;
            ge.loadLevel(vfs, "elalamein");
            std::mt19937 rng(1);
            // A variant stamp (audio::soundVariantName) picks the same variant every time, whatever the random state; stamp 0 is
            // the plain name; different stamps reach every variant of a line with several.
            {
                const std::string line = "GE_0_inform_attacking_grenade";
                const auto* vars = ge.variants(line);
                CHECK(vars && vars->size() > 1);
                CHECK(iw2::audio::soundVariantName(line, 0) == line);
                std::set<const iw2::audio::SoundAlias*> reached;
                for (int stamp = 1; stamp < 400; stamp += 50) {
                    const iw2::audio::SoundAlias* first = ge.pick(iw2::audio::soundVariantName(line, stamp), rng);
                    for (int k = 0; k < 8; ++k) CHECK(ge.pick(iw2::audio::soundVariantName(line, stamp), rng) == first);
                    reached.insert(first);
                }
                CHECK(vars && reached.size() > 1);
            }
            for (const char* a : {"GE_3_inform_reloading_generic", "GE_0_inform_killconfirm_infantry", "GE_1_taunt"}) {
                const iw2::audio::SoundAlias* p = ge.pick(a, rng);
                CHECK(p != nullptr);
                if (p) CHECK(vfs.read("sound/" + p->file).has_value());
            }
        }
        // A level start (also the first one, `iw2view <main> trainyard`) must carry the interface rows too: the pause menu plays
        // mouse_over / mouse_click and its soundLoop (music_mainmenu) in game. Loading only the level's rows left them silent
        // until the first restart.
        {
            iw2::audio::SoundAliases only, lv;
            only.load(vfs, "trainyard");
            lv.loadLevel(vfs, "trainyard");
            for (const char* a : {"mouse_over", "mouse_click", "music_mainmenu"}) {
                CHECK(!only.exists(a));
                CHECK(lv.exists(a));
            }
            CHECK(lv.exists("bullet_small_flesh")); // level rows are still there
            iw2::audio::Mixer lm(vfs, lv, 48000);
            CHECK(lm.play("mouse_click") != 0);
            CHECK(lm.play("music_mainmenu") != 0);
        }
        iw2::audio::Mixer m(vfs, al, 48000);
        for (const char* a : {"land_plr_dirt", "step_run_plr_dirt", "gear_rattle_plr_run", "land_damage"}) {
            const int h = m.play(a);
            CHECK(h != 0 || std::string(a) == "gear_rattle_plr_run");
        }
        std::vector<float> buf(2 * 1024);
        for (int i = 0; i < 48000 * 4 / 1024; ++i) m.mix(buf.data(), 1024);
        std::cout << "voices after 4 s: " << m.active() << "\n";
        CHECK(m.active() == 0);
        // Pause (0x442a30): a game-channel voice holds its position while paused and finishes after the resume.
        CHECK(m.play("land_plr_dirt") != 0);
        m.setPaused(true);
        for (int i = 0; i < 48000 * 2 / 1024; ++i) m.mix(buf.data(), 1024);
        CHECK(m.active() == 1);
        m.setPaused(false);
        for (int i = 0; i < 48000 * 2 / 1024; ++i) m.mix(buf.data(), 1024);
        CHECK(m.active() == 0);
        // Level load (Mixer::setLoading): a voice the script starts during the load keeps its position until the load ends, and when the
        // level then opens the pregame (cl_paused 1) it stays held until the click.
        CHECK(m.play("land_plr_dirt") != 0);
        m.setLoading(true);
        for (int i = 0; i < 48000 * 2 / 1024; ++i) m.mix(buf.data(), 1024);
        CHECK(m.active() == 1);
        m.setPaused(true);
        m.setLoading(false);
        for (int i = 0; i < 48000 * 2 / 1024; ++i) m.mix(buf.data(), 1024);
        CHECK(m.active() == 1);
        m.setPaused(false);
        for (int i = 0; i < 48000 * 2 / 1024; ++i) m.mix(buf.data(), 1024);
        CHECK(m.active() == 0);
        // Hill 400 (defend) opening: Randall's first line is a 3D voice-channel sound at his position. With the listener still at the
        // origin of an unset view it is culled by distance (handle 0, length 0, so the script sees no sound); with the listener at the
        // player's spawn it starts and reports its length.
        {
            iw2::audio::SoundAliases ha;
            ha.load(vfs, "hill400_defend");
            iw2::audio::Mixer hm(vfs, ha, 48000);
            const iw2::audio::Vec3 randall{20000.0f, 20000.0f, 0.0f};
            float len = 0;
            CHECK(hm.play("hill400_defend_rnd_intro1", randall, &len) == 0 && len == 0.0f);
            hm.setListener({20100.0f, 20000.0f, 0.0f}, {1, 0, 0}, {0, -1, 0});
            CHECK(hm.play("hill400_defend_rnd_intro1", randall, &len) != 0 && len > 1.0f);
        }
        // openvictoryscreen (0x4a6d7f) clears the music flag: voices on a non-pausable channel keep playing while cl_paused is set.
        for (bool& f : m.channelPausable) f = false;
        CHECK(m.play("land_plr_dirt") != 0);
        m.setPaused(true);
        for (int i = 0; i < 48000 * 2 / 1024; ++i) m.mix(buf.data(), 1024);
        CHECK(m.active() == 0);
        m.setPaused(false);
        m.resetPausable();
        // Multiplayer mode tag (docs/spec/sound.md): rows with loadspec all_mp (the Trench Gun's fire and pump sounds) load only
        // with the MP tag; the SP tag drops them and keeps all_sp rows.
        {
            iw2::audio::SoundAliases mpA, spA;
            mpA.load(vfs, "toujane", false, "all_mp");
            spA.load(vfs, "toujane");
            CHECK(mpA.exists("weap_shotgun_fire_pump_plr") && mpA.exists("weap_shotgun_pump") && mpA.exists("weap_shotgun_reload_loop"));
            CHECK(!spA.exists("weap_shotgun_fire_pump_plr"));
            iw2::audio::Mixer mm(vfs, mpA, 48000);
            CHECK(mm.play("weap_shotgun_fire_pump_plr") != 0);
        }
        // The level-end theme (music channel) under the victory screen: pausable flags as openvictoryscreen leaves them, cl_paused set.
        iw2::audio::SoundAliases ra;
        ra.load(vfs, "88ridge");
        iw2::audio::Mixer rm(vfs, ra, 48000);
        for (int c = 0; c < 11; ++c) rm.channelPausable[c] = c != 2 && c != 8;
        const int mh = rm.play("ridge88_victory_music", std::nullopt, nullptr, {.dedicated = true});
        CHECK(mh != 0);
        rm.pausedChannels = true;
        rm.setPaused(true);
        double energy = 0;
        for (int i = 0; i < 48000 * 3 / 1024; ++i) {
            rm.mix(buf.data(), 1024);
            for (float x : buf) energy += double(x) * x;
        }
        std::cout << "victory theme energy while paused: " << energy << " active " << rm.active() << "\n";
        CHECK(energy > 0.0 && rm.active() == 1);
    }
    if (failures) return 1;
    std::cout << "sound tests passed\n";
    return 0;
}
