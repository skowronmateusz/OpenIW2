// The invalid-command hint of the HUD (docs/spec/controls.md "Blocked stance changes", ownerdraw CG_INVALID_CMD_HINT): a state set by
// player events, shown for cg_invalidCmdHintDuration and blinking with cg_invalidCmdHintBlinkInterval.
#pragma once

#include <cstdint>

namespace iw2::game {

struct InvalidCmdHint {
    // The states (client 0xf79694 in the SP executable): the text key of each is below.
    enum State { None = 0, NoAmmo = 1, NoFragGrenade = 2, NoSmokeGrenade = 3, StandBlocked = 4, CrouchBlocked = 5 };
    static constexpr int64_t kDurationMs = 1800; // cg_invalidCmdHintDuration default
    static constexpr int64_t kBlinkMs = 600;     // cg_invalidCmdHintBlinkInterval default

    int state = None;
    int64_t startMs = 0;

    // Setting the state it already has keeps the start time (0x4ba860).
    void set(int s, int64_t nowMs) {
        if (state != s) state = s, startMs = nowMs;
    }
    // The state a player event starts (0x4ba880): the stance events 0x8d / 0x8e carry 1 (stand blocked) or 2 (crouch blocked) as their
    // parameter; with parameter 0 they only give a stance request back and start nothing. Other events start nothing.
    static int stateForStanceEvent(int event, int parm) {
        if (event != 0x8d && event != 0x8e) return None;
        return parm == 1 ? StandBlocked : parm == 2 ? CrouchBlocked : None;
    }
    // True while the hint is drawn; the state is reset once the duration has passed.
    bool update(int64_t nowMs) {
        if (state != None && nowMs > startMs + kDurationMs) state = None;
        return state != None;
    }
    // The alpha written into the item colour: a sawtooth of the time since the start.
    float alpha(int64_t nowMs, int64_t blinkMs = kBlinkMs) const {
        const int64_t b = blinkMs < 1 ? 1 : blinkMs;
        return float((nowMs - startMs) % b) / float(b);
    }
    static const char* key(int s) {
        static const char* const keys[] = {"", "WEAPON_NO_AMMO", "WEAPON_NO_FRAG_GRENADE", "WEAPON_NO_SMOKE_GRENADE", "GAME_STAND_BLOCKED", "GAME_CROUCH_BLOCKED"};
        return s >= 0 && s <= 5 ? keys[s] : "";
    }
};

} // namespace iw2::game
