// The shot of a network client's weapon, shared by the server and by that client's prediction of its own shots
// (docs/spec/net.md section 13 "Shot direction and spread"): one direction rule and one spread point on both sides, so
// the bullet the client draws ends where the server's does. Also the view kick in the command angles (section 10
// "View angles") and the test for the server's hit events of the client's own shots (section 13 "Bullet hit events").
#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "game/pmove.h"
#include "netgame/netmove.h"

namespace iw2::game {
class World;
struct Entity;
}

namespace iw2::netgame {

// The view angles a command carries: the camera's plus the recoil's view kick (pitch, yaw), the pitch within 89 degrees.
std::array<float, 2> kickedView(float pitch, float yaw, const std::array<float, 3>& viewKick);

// The seed of a shot's spread sequence: the command's time as the client sent it and the shot's number within the
// command, mixed so that neighbouring times give unrelated points. Never negative.
int64_t shotSpreadSeed(int commandTime, int shot);

// The spread a shot was fired with: the seed of its point and the spread angle in degrees (the server's spread check
// reads them, netgame::SpreadCheck).
struct ShotSpread {
    int64_t seed = -1;
    float degrees = 0;
};

// Fires shot number `shot` of the command with that time: from the eye of `ps` (the state after the command's move)
// along `aim`, with the spread angle of `weapon` and the spread point of shotSpreadSeed. `predicted` marks a client's
// own prediction (World::firePredicted). Returns the push on the shooter (World::clientFire); `spread`, when given,
// gets the shot's spread.
std::array<float, 3> fireShot(game::World& w, game::Entity& shooter, const std::string& weapon, const game::PlayerState& ps,
                              const ShotAim& aim, int commandTime, int shot, bool lastShot, float adsFrac, bool predicted,
                              ShotSpread* spread = nullptr);

// A bullet hit event that the server made for a hit on a client (events 0xb6 / 0xb7 with the flesh surface and the same
// direction byte as normal and as reflection, 0x80fb533..0x80fb5cb): the one event of its own shots a client plays.
bool ownClientHit(int event, int surface, int normalByte, int reflectByte);

} // namespace iw2::netgame
