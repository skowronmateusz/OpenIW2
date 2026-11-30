// The view turn of a player link, shown between server frames (docs/spec/pmove.md "Linked player").
//
// A script link (playerlinktodelta / playerlinktoabsolute) changes the view angles once per 20 Hz server frame (ClientEndFrame 0x4e7f90 ->
// 0x4d6ec0). The client interpolates the player state between the last two snapshots by the frame fraction (0x4ab740 sets it, CG_InterpolatePlayerState
// 0x4b9940 applies it to origin and view angles), so the turn of a vehicle shows as a smooth rotation, not as 20 Hz steps. This holds the part of
// the turn that is still to be shown and releases it as the fraction advances. The mouse look is included: the original interpolates the
// whole view angle between the two snapshots (the angle lerp at 0x4b9ac7..0x4b9adb), and the look reaches the player state only through the
// command angles at a server frame, so while linked it is shown one server frame late and spread over the next interval like the turn. The
// look is held back (hold) and joins the owed turn when a server frame has run (releaseHeld / dropHeld). TODO(spec): [stays] which of the three
// calls of 0x4b9940 (0x4b9d7f, 0x4b9e0b, 0x4b9eed; the first argument 1 skips the angle lerp) a scripted ride takes was not traced.
#pragma once

#include <algorithm>
#include <cmath>

namespace iw2::game {

struct LinkViewSmoother {
    float pend[3] = {0, 0, 0}; // pitch, yaw, roll still owed
    float done = 1.0f;         // the part of the current server interval already shown
    float held[2] = {0, 0};    // pitch, yaw of the look made since the last server frame, not shown yet (the command carries it)
    // The view roll shown. An absolute link's view angles are the tag's whole frame, roll included: with pm_flags 0x10000000 the client copies
    // all three link angles (ps +0x56c) into the view angles (0x4af097..0x4af0b2) and the refdef angles take the roll (0x4af55e -> AnglesToAxis
    // 0x4af621). A delta link and no link show no roll here. TODO(spec): [stays: the roll a delta link's turn (0x423680) may give was not read].
    float roll = 0.0f;

    // A server frame produced `target` (pitch, yaw, roll) while the view shown was (pitch, yaw, roll). A delta link owes the turn on top of what
    // was not shown yet; an absolute link owes the way to the tag's angles.
    void push(float targetPitch, float targetYaw, float pitch, float yaw, bool absolute, float targetRoll = 0.0f) {
        const float dp = std::remainder(targetPitch - pitch, 360.0f), dy = std::remainder(targetYaw - yaw, 360.0f);
        const float dr = std::remainder((absolute ? targetRoll : 0.0f) - roll, 360.0f);
        if (absolute) {
            pend[0] = dp, pend[1] = dy;
        } else {
            pend[0] += dp, pend[1] += dy;
        }
        pend[2] = dr;
        done = 0.0f;
    }

    // Mouse or key look while linked: kept back until the next server frame.
    void hold(float dPitch, float dYaw) {
        held[0] += dPitch;
        held[1] += dYaw;
    }
    // A server frame ran that gave no link turn: the held look becomes owed and is shown over the next interval.
    void releaseHeld() {
        if (held[0] == 0.0f && held[1] == 0.0f) return;
        pend[0] += held[0];
        pend[1] += held[1];
        held[0] = held[1] = 0.0f;
        done = 0.0f;
    }
    // A link turn was pushed: its target was built on the command angles, which already carry the held look.
    void dropHeld() { held[0] = held[1] = 0.0f; }
    // The held look is applied at once (the link ended, or no interpolation).
    void flushHeld(float& pitch, float& yaw) {
        pitch = std::clamp(pitch + held[0], -89.0f, 89.0f);
        yaw += held[1];
        dropHeld();
    }
    // The angles the command carries: what is shown plus the held look.
    float cmdPitch(float pitch) const { return std::clamp(pitch + held[0], -89.0f, 89.0f); }
    float cmdYaw(float yaw) const { return yaw + held[1]; }

    // Drops what is still owed; the shown roll stays (dontinterpolate during a link).
    void clear() { pend[0] = pend[1] = pend[2] = 0.0f; }
    // No link any more: nothing owed and no link roll (the held look is flushed by the caller).
    void reset() {
        clear();
        roll = 0.0f;
    }

    // The frame fraction is now `frac` (0..1 inside the server interval): shows the share of the owed turn that this advance releases.
    void step(float frac, float& pitch, float& yaw) {
        if (pend[0] == 0.0f && pend[1] == 0.0f && pend[2] == 0.0f) return;
        const float s = done < 1.0f ? std::clamp((frac - done) / (1.0f - done), 0.0f, 1.0f) : 1.0f;
        pitch = std::clamp(pitch + pend[0] * s, -89.0f, 89.0f);
        yaw += pend[1] * s;
        roll += pend[2] * s;
        pend[0] -= pend[0] * s;
        pend[1] -= pend[1] * s;
        pend[2] -= pend[2] * s;
        done = std::max(done, frac);
    }
};

} // namespace iw2::game
