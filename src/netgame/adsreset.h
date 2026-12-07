// The toggled aim of a network client across a life (docs/spec/controls.md "Aim latch across a life").
#pragma once

namespace iw2::netgame {

// The client's toggleads flag outlives the player state: a player who dies while scoped (or is in the intermission with
// the aim latched) would spawn into the next round already aiming, with no key pressed. The flag is dropped when the
// player state goes from any non-playing move type (dead 6/7, spectator 4, intermission 5, nothing received yet) to the
// playing one (0). A held +speed key is not a latch and stays held. TODO(spec): the original clears the flag only at map
// load (controls.md); where, if anywhere, it drops it across a death or a round restart was not confirmed.
class AdsSpawnReset {
public:
    // The move type of the newest player state; true when the toggled aim must be cleared now.
    bool update(int pmType) {
        const bool spawn = pmType == 0 && prev_ != 0;
        prev_ = pmType;
        return spawn;
    }
    void reset() { prev_ = -1; } // a new connection or gamestate: the next playing state is a fresh spawn

private:
    int prev_ = -1;
};

} // namespace iw2::netgame
