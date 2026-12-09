// Faces of speaking characters on real mission lines (docs/spec/facial.md; needs IW2_MAIN). Measured per 50 ms frame with
// World::debugFaceSample while the line's sound runs in an unheard mixer (real sound lengths):
//   - bergstein, the opening line of the squad leader: a lip-synced *_head animation under scripted_look_straight whose
//     `dialog` notetrack starts the sound;
//   - breakout, a scripted line without an animation: the talking filler (scripted_talking at weight 5 with the looping
//     generic talker) from the sound's start to its end.
// In both, the jaw and the lip gap move in the animation tree's pose and in the server-side skeleton (the head is an attached
// model, docs/spec/xmodel.md "Attached models").
#include <functional>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "audio/sound.h"
#include "game/world.h"

using namespace iw2::game;

static int failures = 0;
#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) { std::cout << "FAIL line " << __LINE__ << ": " #c "\n"; ++failures; } \
    } while (0)

namespace {

struct Started {
    std::string alias;
    int owner = -1;
    long long atMs = 0;
    float seconds = 0;
};

struct Frame {
    long long t = 0;
    World::FaceSample s;
};

struct Run {
    std::vector<Started> sounds;
    std::map<int, std::vector<Frame>> frames; // by entity number
    std::map<int, std::string> animname;
    std::vector<int> stopped; // handles World::stopSound was asked to stop
    std::vector<int> handles; // the handle of each entry of `sounds`
};

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

Run runMap(const char* main, const char* map, int frames, const std::function<void(World&, Run&)>& each = {}) {
    Run out;
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    World world(vfs, map);
    iw2::audio::SoundAliases aliases;
    aliases.load(vfs, map);
    iw2::audio::Mixer mixer(vfs, aliases, 44100);
    world.soundExists = [&](const std::string& n) { return aliases.exists(n); };
    world.playSound = [&](const std::string& alias, const Vec3* origin, float* duration, int owner) {
        float d = 0;
        const int h = mixer.play(alias, origin ? std::optional<iw2::audio::Vec3>(*origin) : std::nullopt, &d, {.owner = owner});
        if (duration) *duration = d;
        if (h) out.sounds.push_back({lower(alias), owner, world.timeMs(), d}), out.handles.push_back(h);
        return h;
    };
    world.stopSound = [&](int h) { out.stopped.push_back(h), mixer.stop(h); };
    world.soundIsVoice = [&](const std::string& n) {
        const auto* v = aliases.variants(n);
        return v && !v->empty() && v->front().channel == "voice";
    };
    world.vm().setLoopGuardIterations(200000u);
    world.start();
    std::vector<float> mixBuf(2205 * 2);
    for (int f = 0; f < frames; ++f) {
        world.frame();
        if (each) each(world, out);
        for (const auto& ep : world.entities()) {
            if (!ep || !ep->obj || ep->obj->removed || !ep->anim) continue;
            Frame fr;
            if (!world.debugFaceSample(*ep, fr.s)) continue;
            fr.t = world.timeMs();
            out.frames[ep->number].push_back(std::move(fr));
            out.animname[ep->number] = lower(ep->obj->get("animname").toString());
        }
        if (const auto* pl = world.player()) {
            const auto o = pl->obj->get("origin").asVector();
            mixer.setListener({o[0], o[1], o[2]}, {1, 0, 0}, {0, -1, 0});
        }
        mixer.mix(mixBuf.data(), 2205);
    }
    return out;
}

float quatDiff(const iw2::assets::Quat& a, const iw2::assets::Quat& b) {
    const float sign = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0 ? -1.0f : 1.0f;
    return std::max({std::abs(a.x - sign * b.x), std::abs(a.y - sign * b.y), std::abs(a.z - sign * b.z), std::abs(a.w - sign * b.w)});
}

// What a face did between two times.
struct Motion {
    int frames = 0;
    float jawTree = 0, jawServer = 0;         // the largest change of the jaw's rotation against the first frame
    float gapMin = 1e9f, gapMax = 0;          // lip gap in the tree pose
    float gapServerMin = 1e9f, gapServerMax = 0;
    float layerDiff = 0;                      // the largest difference between the tree's and the server's jaw / lip gap
};

Motion motion(const std::vector<Frame>& fs, long long from, long long to) {
    Motion m;
    const Frame* first = nullptr;
    for (const Frame& f : fs) {
        if (f.t < from || f.t > to) continue;
        if (!first) first = &f;
        ++m.frames;
        m.jawTree = std::max(m.jawTree, quatDiff(f.s.jawTree, first->s.jawTree));
        m.jawServer = std::max(m.jawServer, quatDiff(f.s.jawServer, first->s.jawServer));
        m.gapMin = std::min(m.gapMin, f.s.mouthGap), m.gapMax = std::max(m.gapMax, f.s.mouthGap);
        m.gapServerMin = std::min(m.gapServerMin, f.s.mouthGapServer), m.gapServerMax = std::max(m.gapServerMax, f.s.mouthGapServer);
        m.layerDiff = std::max({m.layerDiff, quatDiff(f.s.jawTree, f.s.jawServer), std::abs(f.s.mouthGap - f.s.mouthGapServer)});
    }
    return m;
}

void print(const char* what, const Motion& m) {
    std::cout << what << ": frames " << m.frames << " jaw tree " << m.jawTree << " server " << m.jawServer << " lip gap tree " << m.gapMin << ".."
              << m.gapMax << " server " << m.gapServerMin << ".." << m.gapServerMax << " layer difference " << m.layerDiff << "\n";
}

void checkMoves(const Motion& m) {
    CHECK(m.frames >= 20);
    CHECK(m.jawTree > 0.02f);                  // the jaw turns
    CHECK(m.gapMax - m.gapMin > 0.3f);         // the lips open and close (units)
    CHECK(m.jawServer > 0.02f);                // and the server-side skeleton shows the same
    CHECK(m.gapServerMax - m.gapServerMin > 0.3f);
    CHECK(m.layerDiff < 0.01f);
}

// bergstein: the head animation of the opening line.
void headAnimation(const char* main) {
    const Run r = runMap(main, "bergstein", 140); // 7 s
    const Started* line = nullptr;
    for (const Started& s : r.sounds)
        if (s.alias == "bergstein_rnd_battalionwants") { line = &s; break; }
    CHECK(line != nullptr);
    if (!line) return;
    CHECK(line->seconds > 3.0f);
    CHECK(r.frames.count(line->owner) == 1); // the speaker has a head with a jaw
    if (!r.frames.count(line->owner)) return;
    CHECK(r.animname.at(line->owner) == "randall");
    const auto& fs = r.frames.at(line->owner);
    // The head animation runs before the sound (the sound starts at its `dialog` notetrack) and for the whole line.
    long long headFrom = -1;
    float lookAtLine = 0;
    bool headDuringLine = true;
    const long long end = line->atMs + static_cast<long long>(line->seconds * 1000.0f);
    for (const Frame& f : fs) {
        const bool head = f.s.nodes.find("bergstein_rnd_sc01_01_t2_head") != std::string::npos;
        if (head && headFrom < 0) headFrom = f.t;
        if (f.t == line->atMs) lookAtLine = f.s.lookStraight;
        if (f.t >= line->atMs && f.t <= std::min<long long>(end, 6900) && !head) headDuringLine = false;
        CHECK(f.s.talk == 0); // the filler is not used for a line with a head animation
    }
    CHECK(headFrom >= 0 && headFrom <= line->atMs);
    CHECK(line->atMs - headFrom <= 500); // `dialog` is at fraction 0.0375 of 8 s
    CHECK(lookAtLine > 0.3f);            // scripted_look_straight blends in over 0.5 s
    CHECK(headDuringLine);
    const Motion m = motion(fs, line->atMs, std::min<long long>(end, 6900));
    print("bergstein head animation", m);
    checkMoves(m);
}

// breakout: a scripted line without an animation.
void talkingFiller(const char* main) {
    const Run r = runMap(main, "breakout", 200); // 10 s
    const Started* line = nullptr;
    for (const Started& s : r.sounds)
        if (s.alias == "breakout_pri_takecoverbarn") { line = &s; break; }
    CHECK(line != nullptr);
    if (!line) return;
    CHECK(r.frames.count(line->owner) == 1);
    if (!r.frames.count(line->owner)) return;
    CHECK(r.animname.at(line->owner) == "price");
    const auto& fs = r.frames.at(line->owner);
    const long long end = line->atMs + static_cast<long long>(line->seconds * 1000.0f);
    CHECK(line->seconds > 1.0f);
    for (const Frame& f : fs) {
        if (f.t < line->atMs - 500 || f.t > end + 500) continue;
        const bool talker = f.s.nodes.find("generic_talker_allies") != std::string::npos;
        if (f.t < line->atMs) CHECK(f.s.talk == 0 && !talker);                                 // silent before the line
        if (f.t >= line->atMs + 150 && f.t <= end) CHECK(std::abs(f.s.talk - 5.0f) < 1e-3f && talker); // weight 5 after the 0.1 s blend
        if (f.t >= end + 250) CHECK(f.s.talk == 0);                                            // cleared over 0.1 s after the end notify
    }
    const Motion m = motion(fs, line->atMs + 150, end);
    print("breakout talking filler", m);
    checkMoves(m);
    // Without a line the mouth is still: the second before it.
    const Motion before = motion(fs, line->atMs - 1000, line->atMs - 50);
    print("breakout before the line", before);
    CHECK(before.frames >= 15);
    CHECK(before.gapMax - before.gapMin < 0.1f);
    CHECK(before.gapServerMax - before.gapServerMin < 0.1f);
}

// OpenIW2 choice (docs/spec/sound.md "A death cuts the speaker's voice"): breakout's Price is killed half a second into his
// scripted line. The line stops at the death and the talking filler leaves his face (death.gsc:41-46 clears it over 0.3 s).
void deathCutsLine(const char* main) {
    long long killedAt = -1;
    int speaker = -1;
    const Run r = runMap(main, "breakout", 200, [&](World& w, Run& run) {
        if (killedAt >= 0) return;
        for (size_t i = 0; i < run.sounds.size(); ++i) {
            const Started& s = run.sounds[i];
            if (s.alias != "breakout_pri_takecoverbarn" || w.timeMs() < s.atMs + 500) continue;
            for (const auto& ep : w.entities()) {
                if (!ep || ep->number != s.owner || !ep->obj) continue;
                CHECK(w.debugSpeakerVoices(s.owner) == 1);
                ep->obj->set("$godmode", Value(false));
                ep->obj->set("health", Value(int32_t(1)));
                iw2::script::Thread th;
                std::vector<Value> args{Value(int32_t(100000))};
                iw2::script::CallContext cc{w.vm(), th, Value(ep->obj), std::span<Value>(args)};
                (void)w.vm().builtin("dodamage")(cc);
                killedAt = w.timeMs(), speaker = s.owner;
                CHECK(w.debugSpeakerVoices(s.owner) == 0);
            }
        }
    });
    CHECK(killedAt >= 0);
    if (killedAt < 0) return;
    int lineHandle = 0;
    for (size_t i = 0; i < r.sounds.size(); ++i)
        if (r.sounds[i].alias == "breakout_pri_takecoverbarn") lineHandle = r.handles[i];
    CHECK(lineHandle > 0 && std::count(r.stopped.begin(), r.stopped.end(), lineHandle) == 1);
    bool talkingAfter = false;
    if (r.frames.count(speaker))
        for (const Frame& f : r.frames.at(speaker))
            if (f.t >= killedAt + 500 && f.s.talk > 0) talkingAfter = true;
    CHECK(!talkingAfter);
    std::cout << "facialanim: Price killed at " << killedAt << " ms, line stopped, face cleared\n";
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "facialanim: IW2_MAIN not set, skipped\n";
        return 0;
    }
    headAnimation(main);
    talkingFiller(main);
    deathCutsLine(main);
    std::cout << (failures ? "facialanim: FAILED\n" : "facialanim: ok\n");
    return failures ? 1 : 0;
}
