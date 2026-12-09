// OpenIW2 extra, not in the original: in multiplayer a player's mouth moves while one of his voice lines plays
// (docs/spec/facial.md "OpenIW2 extra: MP talking faces"). Drawing only: no tree node, network field or saved state.
#include <algorithm>
#include <cmath>

#include "game/world.h"

namespace iw2::game {

namespace {
constexpr int kTalkBlendMs = 100;       // the SP filler's blend time (maps/_anim.gsc:1348-1400)
constexpr float kTalkWeight = 5.0f;     // and its weight against the body's 1
constexpr float kTalkSpeakerRange = 48; // an event that names no speaker belongs to the nearest player this close
} // namespace

// Who speaks (docs/spec/facial.md "Speaker"): the entity the sound was started on, or the one the server's event names. Only an
// event that names nobody (a 1.3 server) is given to the player nearest to its place, the local player included: a line at the
// local player's own place is his, and he is not drawn, so it moves no face.
void World::mpTalkSound(const std::string& alias, const Vec3* origin, int speaker, float seconds) {
    if (!mp_ || seconds <= 0 || !soundIsVoice || !soundIsVoice(alias.substr(0, alias.find('#')))) return;
    const Entity* who = nullptr;
    if (speaker >= 0) {
        for (const auto& e : entities_)
            if (e->number == speaker && e->isPlayer && !e->obj->removed) who = e.get();
    } else if (speaker == kSpeakerUnknown && origin && mpRemote_) {
        float best = kTalkSpeakerRange * kTalkSpeakerRange;
        for (const auto& e : entities_) {
            if (!e->isPlayer || e->obj->removed || (e.get() != player_ && !mpPlayerDrawn(*e))) continue;
            const Value o = e->obj->get("origin");
            if (!o.isVector()) continue;
            const Vec3 p = o.asVector();
            const float d2 = (p[0] - (*origin)[0]) * (p[0] - (*origin)[0]) + (p[1] - (*origin)[1]) * (p[1] - (*origin)[1]) +
                             (p[2] - (*origin)[2]) * (p[2] - (*origin)[2]);
            if (d2 <= best) best = d2, who = e.get();
        }
    }
    if (!who) return;
    mpTalk_[who->number] = {timeMs_, timeMs_ + int64_t(seconds * 1000.0f)};
}

float World::mpTalkWeight(const Entity& e, int64_t renderMs) const {
    const auto it = mpTalk_.find(e.number);
    if (it == mpTalk_.end() || !mpPlayerDrawn(e)) return 0;
    const MpTalk& t = it->second;
    if (renderMs <= t.startMs || renderMs >= t.endMs + kTalkBlendMs) return 0;
    const float in = float(renderMs - t.startMs) / float(kTalkBlendMs);
    const float out = float(t.endMs + kTalkBlendMs - renderMs) / float(kTalkBlendMs);
    return std::clamp(std::min(in, out), 0.0f, 1.0f);
}

bool World::mpTalkOverlay(const Entity& e, int64_t renderMs, const assets::XAnim*& anim, float& frame, float& weight) {
    const float w = mpTalkWeight(e, renderMs);
    if (w <= 0) return false;
    anim = animLib_.anim(e.obj->get("sessionteam").toString() == "axis" ? "generic_talker_axis" : "generic_talker_allies");
    if (!anim || anim->keyCount() < 2 || anim->frameRate <= 0) return false;
    // The talker loops from the line's start.
    const float frames = float(anim->keyCount() - 1);
    frame = std::fmod(float(renderMs - mpTalk_.at(e.number).startMs) * 0.001f * float(anim->frameRate), frames);
    weight = kTalkWeight * w;
    return true;
}

} // namespace iw2::game
