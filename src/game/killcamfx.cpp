// The effects of the killcam (docs/spec/mp-hud.md "Effects in the killcam"), implemented from the spec: when the local client
// enters or leaves the killcam the effects on screen are replaced by those of the archive as they stood then.
#include "game/mpkillcam.h"
#include "game/world.h"

namespace iw2::game {

// An explosion of the past: its effects (not its sounds) began `ageMs` ago, without marks (the marks stay in the world).
void World::mpPastExplosion(bool rocket, const std::string& weapon, const Vec3& at, const Vec3& dir, int surface, int ageMs) {
    const size_t first = fxEvents_.size();
    const bool replaying = killcamReplay_;
    killcamReplay_ = fxQuiet_ = true;
    if (rocket) missileExplosionEvent(weapon, at, dir, surface);
    else grenadeExplosionEffects(weapon, at, dir, surface);
    killcamReplay_ = replaying;
    fxQuiet_ = false;
    for (size_t i = first; i < fxEvents_.size(); ++i) {
        fxEvents_[i].ageMs = ageMs;
        fxEvents_[i].noMarks = true;
    }
}

// The killcam starts (lastFrame: the frame before the first shown one, refTimeMs its next frame's time) or ends (the newest
// archived frame, now): the effects running are dropped and the archive's explosions and script effects of the frames up to
// `lastFrame` begin again at their age. The front end plays them at its drawn time minus the age.
void World::mpKillcamFxResync(int64_t lastFrame, int64_t refTimeMs) {
    fxEvents_.clear();
    fxReset_ = true;
    if (mp_)
        for (const PastEffect& p : killcamPastEffects(mp_->archive, lastFrame, refTimeMs)) {
            if (p.event->kind == ArchivedEvent::Explosion) {
                mpPastExplosion(p.event->rocket, p.event->name, p.event->a, p.event->b, p.event->surface, std::max(1, p.ageMs));
            } else {
                fxEvents_.push_back({p.event->name, p.event->a, p.event->b});
                fxEvents_.back().ageMs = std::max(1, p.ageMs);
                fxEvents_.back().noMarks = true;
            }
        }
    for (auto& l : loopedFx_) l.nextMs = timeMs_; // the map's looped effects start again with the next frame
}

} // namespace iw2::game
