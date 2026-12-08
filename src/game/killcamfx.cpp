// The effects of the killcam (docs/spec/mp-hud.md "Effects in the killcam"), implemented from the spec: when the local client
// enters or leaves the killcam the effects on screen are replaced by those of the archive as they stood then.
#include "game/mpkillcam.h"
#include "game/world.h"

namespace iw2::game {

// An explosion of the past: its effects (not its sounds) began `ageMs` ago; marks only when they were never made live.
void World::mpPastExplosion(bool rocket, const std::string& weapon, const Vec3& at, const Vec3& dir, int surface, int ageMs, bool marks) {
    const size_t first = fxEvents_.size();
    const bool replaying = killcamReplay_;
    killcamReplay_ = fxQuiet_ = true;
    if (rocket) missileExplosionEvent(weapon, at, dir, surface);
    else grenadeExplosionEffects(weapon, at, dir, surface);
    killcamReplay_ = replaying;
    fxQuiet_ = false;
    for (size_t i = first; i < fxEvents_.size(); ++i) {
        fxEvents_[i].ageMs = ageMs;
        fxEvents_[i].noMarks = !marks;
    }
}

// The killcam starts (entering; beforeMs: the shown frame's time, the effects of earlier frames are seeded) or ends (the effects of
// all frames are seeded, at their age now): the effects running are dropped and the effect log's explosions and script effects begin
// again at their age. The front end plays them at its drawn time minus the age. Marks (decals) are made only for what the world
// never played live: at the end, the explosions, script effects and bullet impacts of the frames after the killcam was entered.
void World::mpKillcamFxResync(bool entering, int64_t beforeMs, int64_t refTimeMs) {
    fxEvents_.clear();
    fxReset_ = true;
    if (entering) fxEntryLiveMs_ = timeMs_;
    if (!mp_) return;
    for (const PastEffect& p : killcamPastEffects(mp_->archive, beforeMs, refTimeMs)) {
        const bool marks = !entering && p.frameMs >= fxEntryLiveMs_;
        const int age = std::max(1, p.ageMs);
        if (p.event->kind == ArchivedEvent::Explosion) {
            mpPastExplosion(p.event->rocket, p.event->name, p.event->a, p.event->b, p.event->surface, age, marks);
        } else {
            fxEvents_.push_back({p.event->name, p.event->a, p.event->b, p.event->owner, p.event->viewName});
            fxEvents_.back().ageMs = age;
            fxEvents_.back().noMarks = !marks;
        }
    }
    if (!entering) // the impact marks of the shots made while the killcam ran
        for (const ArchivedFrame& f : mp_->archive.frames)
            if (f.timeMs >= fxEntryLiveMs_)
                for (const ArchivedEvent& ev : f.events)
                    if (ev.kind == ArchivedEvent::Fx && !ev.bounce) {
                        fxEvents_.push_back({ev.name, ev.a, ev.b});
                        fxEvents_.back().marksOnly = true;
                    }
    for (auto& l : loopedFx_) l.nextMs = timeMs_; // the map's looped effects start again with the next frame
}

int64_t World::mpKillcamShownMs(int64_t nowMs) const {
    if (mpRemote_) return fxRemoteDelayMs_ >= 0 ? nowMs - fxRemoteDelayMs_ : -1;
    const int64_t n = mpKillcamFrame();
    const ArchivedFrame* f = n >= 0 && mp_ ? mp_->archive.frame(n) : nullptr;
    return f ? f->timeMs : -1;
}

} // namespace iw2::game
