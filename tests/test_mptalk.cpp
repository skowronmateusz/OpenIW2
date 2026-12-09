// OpenIW2 extra, not in the original (docs/spec/facial.md "OpenIW2 extra: MP talking faces"): a multiplayer client's mouth moves
// while one of his voice lines plays. Needs IW2_MAIN. Bots on mp_toujane: a bot chatter line and a quick message of the shipped
// script start the talking; the weight ramps on the render clock; the jaw and the lips of the head model move in the drawn pose
// and stay still in the tree and the server-side skeleton; who speaks when the sound comes without its entity.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "assets/xanim.h"
#include "assets/xmodel.h"
#include "audio/sound.h"
#include "fs/vfs.h"
#include "game/dobjpose.h"
#include "game/mpbots.h"
#include "game/world.h"

using namespace iw2;
using game::Entity;
using game::World;
using script::Value;

static int failures = 0;
#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) { std::cout << "FAIL line " << __LINE__ << ": " #c "\n"; ++failures; } \
    } while (0)

namespace {

struct Played {
    std::string alias;
    bool positional = false;
    int owner = -1;
};

// The head model of a player: the attached model with a jaw.
struct Head {
    assets::XModelParts parts;
    int jaw = -1, lipTop = -1, lipBot = -1;
};

std::optional<Head> headOf(const fs::Vfs& vfs, const Entity& e) {
    for (const auto& at : e.attachments) {
        const auto md = vfs.read(at.model);
        if (!md) continue;
        const auto xm = assets::parseXModel(*md);
        const auto pd = vfs.read("xmodelparts/" + xm.lods.at(0).name);
        if (!pd) continue;
        Head h;
        h.parts = assets::parseXModelParts(*pd);
        const auto keys = game::dobjBoneKeys(h.parts);
        for (size_t i = 0; i < keys.size(); ++i) {
            if (keys[i] == "j_jaw") h.jaw = int(i);
            if (keys[i] == "j_lip_top_le") h.lipTop = int(i);
            if (keys[i] == "j_lip_bot_le") h.lipBot = int(i);
        }
        if (h.jaw >= 0 && h.lipTop >= 0 && h.lipBot >= 0) return h;
    }
    return std::nullopt;
}

float gap(const Head& h, const assets::XPose& p) {
    const auto& a = p.position[size_t(h.lipTop)];
    const auto& b = p.position[size_t(h.lipBot)];
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

// The lip gap of the head as the viewer poses it at a render time: the tree's pose, with the talker over it while a line runs.
float drawnGap(World& w, Entity& e, const Head& h, int64_t renderMs, bool* talking = nullptr) {
    const assets::XAnim* talker = nullptr;
    float frame = 0, weight = 0;
    const bool on = w.mpTalkOverlay(e, renderMs, talker, frame, weight);
    if (talking) *talking = on;
    return gap(h, on ? e.anim->poseWithOverlay(h.parts, *talker, frame, weight) : e.anim->pose(h.parts));
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "mptalk: IW2_MAIN not set, skipped\n";
        return 0;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    audio::SoundAliases aliases;
    aliases.load(vfs, "mp_toujane", false, "all_mp");
    World w(vfs, "mp_toujane", true);
    w.vm().setLoopGuardIterations(200000u);
    w.cvars["mapname"] = "mp_toujane";
    w.mpSetDedicated();
    w.mpStart("tdm");
    (void)w.mpNav();
    std::vector<Played> played;
    float seconds = 2.0f; // every sound of this test lasts this long
    int nextHandle = 1;
    std::vector<int> handles, stopped; // the handle of each entry of `played`; the handles stopSound got
    w.playSound = [&](const std::string& name, const script::Vec3* at, float* duration, int owner) {
        played.push_back({name.substr(0, name.find('#')), at != nullptr, owner});
        if (duration) *duration = seconds;
        handles.resize(played.size());
        handles.back() = nextHandle;
        return nextHandle++;
    };
    w.stopSound = [&](int h) { stopped.push_back(h); };
    // As the viewer decides it: the alias's channel in the shipped tables.
    w.soundIsVoice = [&](const std::string& n) {
        const auto* v = aliases.variants(n);
        return v && !v->empty() && v->front().channel == "voice";
    };
    std::vector<int> bots;
    for (int i = 0; i < 4; ++i) {
        const int c = w.mpAddBot();
        CHECK(c >= 0);
        if (c < 0) return 1;
        bots.push_back(c);
        w.mpBotSetCombat(c, false);
        w.frame();
    }
    auto playing = [&](int c) {
        Entity* e = w.mpClientEntity(c);
        return e && e->obj->get("sessionstate").toString() == "playing";
    };
    auto allPlaying = [&] { return std::all_of(bots.begin(), bots.end(), playing); };
    for (int i = 0; i < 400 && !allPlaying(); ++i) w.frame();
    CHECK(allPlaying());
    if (!allPlaying()) return 1;
    w.mpBotChatterSetAuto(false); // only the lines this test asks for
    for (int i = 0; i < 20; ++i) w.frame();

    // One bot of each team.
    Entity* a = nullptr;
    Entity* b = nullptr;
    int ca = -1;
    for (int c : bots) {
        Entity* e = w.mpClientEntity(c);
        const std::string team = e->obj->get("sessionteam").toString();
        if (team == "allies" && !a) a = e, ca = c;
        if (team == "axis" && !b) b = e;
    }
    CHECK(a && b);
    if (!a || !b) return 1;
    CHECK(a->anim && b->anim);
    const auto ha = headOf(vfs, *a), hb = headOf(vfs, *b);
    CHECK(ha && hb); // every MP character has a head with a jaw and lips
    if (!ha || !hb || !a->anim || !b->anim) return 1;

    // Silent: no weight, no overlay.
    CHECK(w.mpTalkWeight(*a, w.timeMs()) == 0 && w.mpTalkWeight(*b, w.timeMs()) == 0);
    const float restGap = drawnGap(w, *a, *ha, w.timeMs());

    // A bot chatter line of the allied bot.
    played.clear();
    w.mpBotSay(ca, game::BotLine::FragOut);
    w.frame();
    const int64_t t0 = w.timeMs();
    // The line (the game may play other sounds in the same frame); the chatter rows are voice channel rows.
    played.erase(std::remove_if(played.begin(), played.end(), [&](const Played& p) { return !w.soundIsVoice(p.alias); }), played.end());
    CHECK(played.size() == 1);
    if (played.size() != 1) return 1;
    CHECK(played[0].owner == a->number);
    // The weight on the render clock: 0 -> 1 over 100 ms, 1 for the line, 1 -> 0 over the 100 ms after its end.
    CHECK(w.mpTalkWeight(*a, t0) == 0);
    CHECK(std::abs(w.mpTalkWeight(*a, t0 + 25) - 0.25f) < 1e-4f);
    CHECK(std::abs(w.mpTalkWeight(*a, t0 + 50) - 0.5f) < 1e-4f);
    CHECK(w.mpTalkWeight(*a, t0 + 100) == 1 && w.mpTalkWeight(*a, t0 + 1000) == 1 && w.mpTalkWeight(*a, t0 + 2000) == 1);
    CHECK(std::abs(w.mpTalkWeight(*a, t0 + 2030) - 0.7f) < 1e-4f);
    CHECK(w.mpTalkWeight(*a, t0 + 2100) == 0 && w.mpTalkWeight(*a, t0 + 5000) == 0);
    CHECK(w.mpTalkWeight(*b, t0 + 1000) == 0); // nobody else
    {
        // The overlay: the allied talker at weight 5 x w, looping from the line's start.
        const assets::XAnim* talker = nullptr;
        float frame = -1, weight = -1;
        CHECK(w.mpTalkOverlay(*a, t0 + 50, talker, frame, weight));
        CHECK(talker && talker->looping && talker->numFrames == 185 && talker->frameRate == 30);
        CHECK(std::abs(weight - 2.5f) < 1e-3f && std::abs(frame - 1.5f) < 1e-3f);
        CHECK(w.mpTalkOverlay(*a, t0 + 1000, talker, frame, weight));
        CHECK(std::abs(weight - 5.0f) < 1e-3f && std::abs(frame - 30.0f) < 1e-3f);
        CHECK(!w.mpTalkOverlay(*a, t0 + 2100, talker, frame, weight));
        CHECK(!w.mpTalkOverlay(*b, t0 + 1000, talker, frame, weight));
    }
    {
        // Bone motion during the line, at 60 frames per second of render time while the game steps at 20 Hz.
        float lo = 1e9f, hi = 0, treeLo = 1e9f, treeHi = 0, serverLo = 1e9f, serverHi = 0, otherLo = 1e9f, otherHi = 0;
        int changes = 0, frames = 0;
        float last = -1;
        for (int64_t t = t0 + 100; t <= t0 + 2000; t += 16) {
            while (w.timeMs() + 50 <= t) w.frame();
            bool talking = false;
            const float g = drawnGap(w, *a, *ha, t, &talking);
            CHECK(talking);
            lo = std::min(lo, g), hi = std::max(hi, g);
            if (last >= 0 && std::abs(g - last) > 1e-4f) ++changes;
            last = g;
            ++frames;
            const float tree = gap(*ha, a->anim->pose(ha->parts));
            treeLo = std::min(treeLo, tree), treeHi = std::max(treeHi, tree);
            World::FaceSample fs;
            CHECK(w.debugFaceSample(*a, fs));
            serverLo = std::min(serverLo, fs.mouthGapServer), serverHi = std::max(serverHi, fs.mouthGapServer);
            const float o = drawnGap(w, *b, *hb, t);
            otherLo = std::min(otherLo, o), otherHi = std::max(otherHi, o);
        }
        std::cout << "mptalk line: drawn lip gap " << lo << ".." << hi << " (" << changes << " changes in " << frames << " render frames), tree " << treeLo
                  << ".." << treeHi << ", server " << serverLo << ".." << serverHi << ", silent bot " << otherLo << ".." << otherHi << ", rest " << restGap << "\n";
        CHECK(hi - lo > 0.3f);              // the lips open and close (units)
        CHECK(changes > frames * 9 / 10);   // on every render frame, not once per server frame
        CHECK(treeHi - treeLo < 0.05f);     // the tree knows nothing of it
        CHECK(serverHi - serverLo < 0.05f); // nor the server-side skeleton (tag and hit box queries)
        CHECK(otherHi - otherLo < 0.05f);   // a silent player's mouth is still
    }
    // After the line the drawn pose is the tree's again.
    for (int i = 0; i < 4; ++i) w.frame();
    CHECK(std::abs(drawnGap(w, *a, *ha, w.timeMs()) - gap(*ha, a->anim->pose(ha->parts))) < 1e-5f);

    // The axis bot gets the axis talker.
    {
        const int64_t t = w.timeMs();
        w.mpTalkSound(played[0].alias, nullptr, b->number, 1.0f);
        const assets::XAnim* ta = nullptr;
        const assets::XAnim* tb = nullptr;
        float frame = 0, weight = 0;
        w.mpTalkSound(played[0].alias, nullptr, a->number, 1.0f);
        CHECK(w.mpTalkOverlay(*a, t + 500, ta, frame, weight) && w.mpTalkOverlay(*b, t + 500, tb, frame, weight));
        CHECK(ta && tb && ta != tb);
        // A new line replaces the running one: the weight starts again.
        for (int i = 0; i < 10; ++i) w.frame(); // 500 ms
        const int64_t t2 = w.timeMs();
        w.mpTalkSound(played[0].alias, nullptr, a->number, 2.0f);
        CHECK(w.mpTalkWeight(*a, t2 + 50) == 0.5f && w.mpTalkWeight(*a, t2 + 1900) == 1 && w.mpTalkWeight(*a, t2 + 2100) == 0);
        for (int i = 0; i < 50; ++i) w.frame();
    }

    // What does not start it: a sound that is not a voice row, a sound that did not start, a place with nobody near.
    {
        const int64_t t = w.timeMs();
        const script::Vec3 at = b->obj->get("origin").asVector();
        w.mpTalkSound("weap_kar98k_fire", nullptr, b->number, 2.0f);
        CHECK(!w.soundIsVoice("weap_kar98k_fire") && w.mpTalkWeight(*b, t + 500) == 0);
        w.mpTalkSound(played[0].alias, nullptr, b->number, 0.0f);
        CHECK(w.mpTalkWeight(*b, t + 500) == 0);
        // The game's own world knows the entity of every sound: one without a player's entity moves no mouth, wherever it plays.
        const script::Vec3 near{std::trunc(at[0]) + 20, std::trunc(at[1]), std::trunc(at[2])};
        w.mpTalkSound(played[0].alias, &near, World::kSpeakerUnknown, 2.0f);
        w.mpTalkSound(played[0].alias, &near, World::kSpeakerAbsent, 2.0f);
        for (int c : bots) CHECK(w.mpTalkWeight(*w.mpClientEntity(c), t + 500) == 0);
        w.mpTalkSound(played[0].alias, &near, b->number, 2.0f);
        for (int c : bots) CHECK((w.mpTalkWeight(*w.mpClientEntity(c), t + 500) == 1) == (w.mpClientEntity(c) == b));
        // A player who is not playing is not drawn and does not talk.
        b->obj->set("sessionstate", Value(std::string("spectator")));
        CHECK(w.mpTalkWeight(*b, t + 500) == 0);
        b->obj->set("sessionstate", Value(std::string("playing")));
        CHECK(w.mpTalkWeight(*b, t + 500) == 1);
        for (int i = 0; i < 50; ++i) w.frame();
    }

    // A quick message of the shipped script (maps/mp/gametypes/_quickmessages.gsc): the speaker's mouth moves for the sound's length.
    {
        played.clear();
        seconds = 1.5f;
        w.vm().start("maps/mp/gametypes/_quickmessages.gsc", "quickcommands", {Value(std::string("1"))}, Value(a->obj));
        const int64_t t = w.timeMs();
        w.frame();
        const Played* voice = nullptr;
        for (const Played& p : played)
            if (p.owner == a->number && w.soundIsVoice(p.alias)) voice = &p;
        CHECK(voice != nullptr);
        if (voice) std::cout << "mptalk quick message: " << voice->alias << "\n";
        CHECK(w.mpTalkWeight(*a, t + 700) == 1);
        CHECK(w.mpTalkWeight(*a, t + 1700) == 0);
        CHECK(w.mpTalkWeight(*b, t + 700) == 0);
    }

    // The server names the speaker: the script sound of a client's entity is recorded with that client (the network server sends
    // it in the event, tests/test_mpbotchatter_net.cpp), a bot's chatter line too.
    {
        (void)w.mpTakeEntitySounds();
        w.vm().start("maps/mp/gametypes/_quickmessages.gsc", "quickcommands", {Value(std::string("2"))}, Value(b->obj));
        w.frame();
        const auto ev = w.mpTakeEntitySounds();
        CHECK(ev.size() == 1);
        if (ev.size() == 1) CHECK(ev[0].speaker >= 0 && w.mpClientEntity(ev[0].speaker) == b);
        for (int i = 0; i < 400; ++i) w.frame(); // past the bots' own limits on a second line
        (void)w.mpTakeEntitySounds();
        w.mpBotSay(ca, game::BotLine::EnemyDown);
        w.frame();
        const auto ev2 = w.mpTakeEntitySounds();
        CHECK(ev2.size() == 1);
        if (ev2.size() == 1) CHECK(ev2[0].speaker == ca);
    }

    // A network client (World::mpRemoteEntitySound, the script sound event of docs/spec/net.md "Script sound events").
    {
        World rw(vfs, "mp_toujane", true);
        rw.mpStartRemote();
        rw.playSound = w.playSound;
        rw.stopSound = w.stopSound;
        rw.soundIsVoice = w.soundIsVoice;
        seconds = 2.0f;
        World::RemotePlayer self, mate, far;
        self.client = 0;
        self.name = "Local";
        self.team = "axis";
        mate.client = 1;
        mate.name = "Mate";
        mate.team = "axis";
        far.client = 2;
        far.name = "Other";
        far.team = "allies";
        far.origin = {900, 100, 0};
        rw.mpSetRemotePlayers({self, mate, far});
        rw.frame();
        CHECK(rw.player() != nullptr);
        if (!rw.player()) return 1;
        // The mate stands 10 units from the local player.
        const script::Vec3 me = rw.player()->obj->get("origin").asVector();
        mate.origin = {me[0] + 10, me[1], me[2]};
        rw.mpSetRemotePlayers({self, mate, far});
        rw.frame();
        Entity* local = rw.player();
        Entity* near = rw.mpClientEntity(1);
        Entity* other = rw.mpClientEntity(2);
        CHECK(near && other);
        if (!near || !other) return 1;
        const std::string line = played[0].alias;
        const script::Vec3 atMe{std::trunc(me[0]), std::trunc(me[1]), std::trunc(me[2])};
        const script::Vec3 atMate{std::trunc(me[0]) + 10, std::trunc(me[1]), std::trunc(me[2])};
        int stamp = 1000;
        auto rest = [&] { for (int i = 0; i < 60; ++i) rw.frame(); }; // 3 s: every line is over
        auto talkers = [&](int64_t at) { // who is drawn talking, who holds a line
            std::string s;
            for (Entity* e : {local, near, other})
                s += std::string(rw.debugMpTalking(e->number, at) ? "L" : "-") + (rw.mpTalkWeight(*e, at) > 0 ? "W" : "-") + " ";
            return s;
        };
        // 1. The local player's own line (the server names him), a mate 10 units away: the line is the local player's, who is not
        //    drawn; the mate's mouth does not move. At the local player's place and at the mate's place alike.
        for (const script::Vec3& at : {atMe, atMate}) {
            const int64_t t = rw.timeMs();
            rw.mpRemoteEntitySound(line, at, ++stamp, local->number);
            CHECK(talkers(t + 1000) == "L- -- -- ");
            rest();
        }
        // 2. The mate's line: his mouth moves, whatever the place of the event (here the local player's own place).
        {
            const int64_t t = rw.timeMs();
            rw.mpRemoteEntitySound(line, atMe, ++stamp, near->number);
            CHECK(talkers(t + 1000) == "-- LW -- ");
            CHECK(rw.mpTalkWeight(*near, t + 2100) == 0);
            // A puppet that the snapshots show dead does not talk.
            mate.dead = true;
            rw.mpSetRemotePlayers({self, mate, far});
            CHECK(rw.mpTalkWeight(*near, t + 1000) == 0);
            mate.dead = false;
            rw.mpSetRemotePlayers({self, mate, far});
            CHECK(rw.mpTalkWeight(*near, t + 1000) == 1);
            rest();
        }
        // 3. The speaker is a client without an entity in this view: nobody, although two players stand at the place.
        {
            const int64_t t = rw.timeMs();
            rw.mpRemoteEntitySound(line, atMate, ++stamp, World::kSpeakerAbsent);
            CHECK(talkers(t + 1000) == "-- -- -- ");
            rest();
        }
        // 4. An event that names nobody (a 1.3 server): the player nearest to its place within 48 units, the local player
        //    included. At the local player's place it is his own line and moves no face.
        {
            int64_t t = rw.timeMs();
            rw.mpRemoteEntitySound(line, atMe, ++stamp);
            CHECK(talkers(t + 1000) == "L- -- -- ");
            rest();
            t = rw.timeMs();
            rw.mpRemoteEntitySound(line, {std::trunc(me[0]) + 9, std::trunc(me[1]), std::trunc(me[2])}, ++stamp);
            CHECK(talkers(t + 1000) == "-- LW -- ");
            rest();
            t = rw.timeMs();
            rw.mpRemoteEntitySound(line, {890, 110, 0}, ++stamp);
            CHECK(talkers(t + 1000) == "-- -- LW ");
            rest();
            t = rw.timeMs();
            rw.mpRemoteEntitySound(line, {700, 100, 0}, ++stamp); // nobody within 48 units
            CHECK(talkers(t + 1000) == "-- -- -- ");
            rest();
        }
        // 5. OpenIW2 choice (docs/spec/sound.md "A death cuts the speaker's voice"): the obituary of the speaking mate stops his
        //    line and closes his mouth; the other player's line plays on.
        {
            const int64_t t = rw.timeMs();
            stopped.clear();
            rw.mpRemoteEntitySound(line, atMate, ++stamp, near->number);
            const int mateLine = handles.back();
            rw.mpRemoteEntitySound(line, {900, 100, 0}, ++stamp, other->number);
            const int otherLine = handles.back();
            CHECK(talkers(t + 1000) == "-- LW LW ");
            game::MpObituary ob;
            ob.victim = 1;
            ob.attacker = 2;
            rw.mpPushRemoteObituary(ob);
            CHECK(stopped == std::vector<int>{mateLine});
            CHECK(std::count(stopped.begin(), stopped.end(), otherLine) == 0);
            CHECK(talkers(t + 1000) == "-- -- LW ");
            CHECK(rw.debugSpeakerVoices(near->number) == 0 && rw.debugSpeakerVoices(other->number) == 1);
            rest();
        }
    }

    // OpenIW2 choice (docs/spec/sound.md "A death cuts the speaker's voice"), the game's own world: a quick message of the allied bot
    // and one of the axis bot; the allied bot dies (suicide, the death path 0x810175a): his line stops and his mouth closes at once,
    // the axis bot's line plays on. Before the change the line played to its end.
    {
        for (int i = 0; i < 100; ++i) w.frame(); // past the quick message spam delay
        played.clear();
        handles.clear();
        stopped.clear();
        seconds = 3.0f;
        w.vm().start("maps/mp/gametypes/_quickmessages.gsc", "quickcommands", {Value(std::string("1"))}, Value(a->obj));
        w.vm().start("maps/mp/gametypes/_quickmessages.gsc", "quickcommands", {Value(std::string("2"))}, Value(b->obj));
        w.frame();
        int lineA = 0, lineB = 0;
        for (size_t i = 0; i < played.size(); ++i)
            if (w.soundIsVoice(played[i].alias)) (played[i].owner == a->number ? lineA : lineB) = handles[i];
        CHECK(lineA > 0 && lineB > 0);
        const int64_t t = w.timeMs();
        CHECK(w.debugMpTalking(a->number, t + 500) && w.debugMpTalking(b->number, t + 500));
        CHECK(w.debugSpeakerVoices(a->number) == 1 && w.debugSpeakerVoices(b->number) == 1);
        script::Thread th;
        std::vector<Value> none;
        script::CallContext cc{w.vm(), th, Value(a->obj), std::span<Value>(none)};
        (void)w.vm().builtin("suicide")(cc);
        CHECK(a->obj->get("health").asInt() <= 0);
        CHECK(std::count(stopped.begin(), stopped.end(), lineA) == 1);
        CHECK(std::count(stopped.begin(), stopped.end(), lineB) == 0);
        CHECK(!w.debugMpTalking(a->number, t + 500) && w.debugMpTalking(b->number, t + 500));
        CHECK(w.debugSpeakerVoices(a->number) == 0 && w.debugSpeakerVoices(b->number) == 1);
        for (int i = 0; i < 100; ++i) w.frame(); // the dead bot respawns: his old line does not come back on his face
        CHECK(w.mpTalkWeight(*a, w.timeMs()) == 0);
    }

    // SP worlds never talk this way.
    {
        World sp(vfs, "toujane");
        sp.soundIsVoice = [](const std::string&) { return true; };
        sp.start();
        for (int i = 0; i < 5; ++i) sp.frame();
        if (Entity* p = sp.player()) {
            sp.mpTalkSound("x", nullptr, p->number, 2.0f);
            CHECK(sp.mpTalkWeight(*p, sp.timeMs() + 500) == 0);
        }
    }
    std::cout << (failures ? "mptalk: FAILED\n" : "mptalk: ok\n");
    return failures ? 1 : 0;
}
