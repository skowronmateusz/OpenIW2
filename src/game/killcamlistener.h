// Where the sound listener is during a killcam (docs/spec/sound.md "Listener"): the client hands the drawn view's origin and
// axis to the sound system every frame (MP 0x4d005b..0x4d0072 -> 0x44c6a0), and a killcam's view is the followed client's
// eye, so the killcam is heard from there. The front end sets the live listener early in its frame and the killcam camera
// only later; this keeps the two apart.
#pragma once

namespace iw2::game {

class KillcamListener {
public:
    // The early, live listener update of a frame: skipped while the killcam camera holds the listener.
    bool liveUpdate() const { return !killcam_; }
    // After the frame's camera is known: true when the listener is to be set from that camera (a killcam frame, or the first
    // live frame after one, which brings it back to the live view at once).
    bool cameraUpdate(bool killcamShown) {
        const bool set = killcamShown || killcam_;
        killcam_ = killcamShown;
        return set;
    }
    bool atKillcam() const { return killcam_; }

private:
    bool killcam_ = false;
};

} // namespace iw2::game
