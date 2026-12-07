// A network client that dies scoped (toggleads) must not spawn into the next round aiming (docs/spec/controls.md).
// Covers the sniper scope and binoculars: the toggled aim is dropped on the dead/intermission -> playing change; the
// binoculars button and a held +speed key are no latch.
#include "game/clientinput.h"
#include "netgame/adsreset.h"

#include <iostream>

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

using namespace iw2;
namespace Button = game::Button;

// One frame as the client's loop does it: the newest snapshot's move type, then the command's buttons.
uint32_t frame(game::ClientInput& in, netgame::AdsSpawnReset& r, int pmType) {
    if (r.update(pmType)) in.clearAds();
    return in.buttons(false, false);
}

const char* kCfg = "unbindall\nbind MOUSE2 \"toggleads\"\nbind SHIFT \"+speed\"\nbind b \"+binoculars\"\nbind MOUSE1 \"+attack\"\n";
} // namespace

int main() {
    // Sniper: toggled aim, kill, round end (intermission 5), new round spawn (0).
    {
        game::ClientInput in;
        in.loadConfig(kCfg);
        netgame::AdsSpawnReset r;
        CHECK(!(frame(in, r, 0) & Button::Ads));
        in.key("MOUSE2", true); in.key("MOUSE2", false);
        CHECK(frame(in, r, 0) & Button::Ads);           // playing: aim latched
        in.key("MOUSE1", true); in.key("MOUSE1", false); // the kill
        CHECK(frame(in, r, 0) & Button::Ads);
        CHECK(frame(in, r, 5) & Button::Ads);           // intermission: the flag is untouched, the server ignores the command
        CHECK(!(frame(in, r, 0) & Button::Ads));        // the new round's spawn: out of the aim
        CHECK(!(frame(in, r, 0) & Button::Ads));
        in.key("MOUSE2", true); in.key("MOUSE2", false);
        CHECK(frame(in, r, 0) & Button::Ads);           // a new toggle still works
    }
    // The reported case: scoped at the round end, then a different weapon (a rifle's iron sights) in the new round. The latch is the
    // client's, not the weapon's: the new life starts without it whatever is selected, and the first toggle of the rifle works.
    {
        game::ClientInput in;
        in.loadConfig(kCfg);
        netgame::AdsSpawnReset r;
        frame(in, r, 0);
        in.key("MOUSE2", true); in.key("MOUSE2", false); // scope aim
        CHECK(frame(in, r, 0) & Button::Ads);
        CHECK(frame(in, r, 5) & Button::Ads);            // round end
        CHECK(!(frame(in, r, 0) & Button::Ads));         // spawn; the rifle is picked next, still no aim
        CHECK(!(frame(in, r, 0) & Button::Ads));
        in.key("MOUSE2", true); in.key("MOUSE2", false);
        CHECK(frame(in, r, 0) & Button::Ads);
    }
    // Death in the round (6), then respawn.
    {
        game::ClientInput in;
        in.loadConfig(kCfg);
        netgame::AdsSpawnReset r;
        frame(in, r, 0);
        in.key("MOUSE2", true); in.key("MOUSE2", false);
        CHECK(frame(in, r, 0) & Button::Ads);
        CHECK(frame(in, r, 6) & Button::Ads);
        CHECK(!(frame(in, r, 0) & Button::Ads));
    }
    // A key actually held across the spawn stays aiming; toggling is not mixed in.
    {
        game::ClientInput in;
        in.loadConfig(kCfg);
        netgame::AdsSpawnReset r;
        frame(in, r, 5);
        in.key("SHIFT", true);
        CHECK(frame(in, r, 5) & Button::Ads);
        CHECK(frame(in, r, 0) & Button::Ads);
        in.key("SHIFT", false);
        CHECK(!(frame(in, r, 0) & Button::Ads));
    }
    // Binoculars: the button is held, not latched; it is gone after the round change without a key.
    {
        game::ClientInput in;
        in.loadConfig(kCfg);
        netgame::AdsSpawnReset r;
        frame(in, r, 0);
        in.key("b", true);
        CHECK(frame(in, r, 0) & Button::Binoculars);
        CHECK(frame(in, r, 5) & Button::Binoculars);
        in.key("b", false);
        frame(in, r, 5);
        const uint32_t b = frame(in, r, 0);
        CHECK(!(b & Button::Binoculars));
        CHECK(!(b & Button::Ads));
    }
    // A new gamestate: the first playing state is a spawn.
    {
        game::ClientInput in;
        in.loadConfig(kCfg);
        netgame::AdsSpawnReset r;
        frame(in, r, 0);
        in.key("MOUSE2", true); in.key("MOUSE2", false);
        CHECK(frame(in, r, 0) & Button::Ads);
        r.reset();
        CHECK(!(frame(in, r, 0) & Button::Ads));
    }
    if (failures) { std::cerr << failures << " failures\n"; return 1; }
    std::cout << "adsreset ok\n";
}
