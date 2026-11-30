// The invalid-command hint state machine (docs/spec/controls.md "Blocked stance changes"): which player events start it, how long it
// shows and how it blinks.

#include "game/invalidcmdhint.h"

#include <cmath>
#include <iostream>
#include <string>

namespace {

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

using iw2::game::InvalidCmdHint;

} // namespace

int main() {
    // Events 0x8d / 0x8e start the stand / crouch blocked hint with parm 1 / 2; parm 0 only gives the request back.
    CHECK(InvalidCmdHint::stateForStanceEvent(0x8d, 1) == InvalidCmdHint::StandBlocked);
    CHECK(InvalidCmdHint::stateForStanceEvent(0x8e, 1) == InvalidCmdHint::StandBlocked);
    CHECK(InvalidCmdHint::stateForStanceEvent(0x8e, 2) == InvalidCmdHint::CrouchBlocked);
    CHECK(InvalidCmdHint::stateForStanceEvent(0x8d, 2) == InvalidCmdHint::CrouchBlocked);
    CHECK(InvalidCmdHint::stateForStanceEvent(0x8c, 1) == InvalidCmdHint::None);
    CHECK(InvalidCmdHint::stateForStanceEvent(0x8d, 0) == InvalidCmdHint::None);
    CHECK(InvalidCmdHint::stateForStanceEvent(0x8e, 3) == InvalidCmdHint::None);
    CHECK(InvalidCmdHint::stateForStanceEvent(0x92, 1) == InvalidCmdHint::None);

    CHECK(std::string(InvalidCmdHint::key(InvalidCmdHint::NoAmmo)) == "WEAPON_NO_AMMO");
    CHECK(std::string(InvalidCmdHint::key(InvalidCmdHint::StandBlocked)) == "GAME_STAND_BLOCKED");
    CHECK(std::string(InvalidCmdHint::key(InvalidCmdHint::CrouchBlocked)) == "GAME_CROUCH_BLOCKED");

    // The same state again keeps the start time; another state restarts it.
    InvalidCmdHint h;
    h.set(InvalidCmdHint::NoAmmo, 1000);
    h.set(InvalidCmdHint::NoAmmo, 1500);
    CHECK(h.startMs == 1000);
    h.set(InvalidCmdHint::StandBlocked, 1700);
    CHECK(h.startMs == 1700 && h.state == InvalidCmdHint::StandBlocked);

    // 1800 ms, then the state is reset (the test is "after", so the last millisecond still shows).
    CHECK(h.update(1700 + 1800));
    CHECK(!h.update(1700 + 1801) && h.state == InvalidCmdHint::None);

    // A sawtooth over the blink interval.
    h.set(InvalidCmdHint::NoAmmo, 100);
    CHECK(std::fabs(h.alpha(100)) < 1e-6f);
    CHECK(std::fabs(h.alpha(400) - 0.5f) < 1e-6f);
    CHECK(h.alpha(699) > 0.99f);
    CHECK(std::fabs(h.alpha(700)) < 1e-6f);
    CHECK(h.alpha(300, 0) == 0.0f); // an interval below 1 counts as 1

    return failures ? 1 : 0;
}
