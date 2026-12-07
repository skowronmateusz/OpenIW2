// Implemented from the spec (docs/spec/net.md section 10 "View angles" and section 13 "Shot direction and spread",
// "Bullet hit events").
#include "netgame/netshot.h"

#include <algorithm>
#include <cmath>

#include "game/world.h"

namespace iw2::netgame {

std::array<float, 2> kickedView(float pitch, float yaw, const std::array<float, 3>& viewKick) {
    return {std::clamp(pitch + viewKick[0], -89.0f, 89.0f), yaw + viewKick[1]};
}

int64_t shotSpreadSeed(int commandTime, int shot) {
    // openiw2's own rule (the 1.3 server draws the spread from the C runtime's rand(), which no client can follow): an
    // avalanche mix of the two numbers, since the spread sequence's first values of neighbouring seeds lie close together.
    uint32_t h = uint32_t(commandTime) * 0x9e3779b1u + uint32_t(shot) * 0x85ebca6bu + 0x165667b1u;
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    return int64_t(h);
}

std::array<float, 3> fireShot(game::World& w, game::Entity& shooter, const std::string& weapon, const game::PlayerState& ps,
                              const ShotAim& aim, int commandTime, int shot, bool lastShot, float adsFrac, bool predicted,
                              ShotSpread* note) {
    // The muzzle is the eye (0x81207ec -> 0x80f8916): the origin raised by the view height, plus the lean offset.
    const auto lean = game::leanOffset(aim.eyeYaw, ps.lean);
    const game::Vec3 eye{ps.origin[0] + lean[0], ps.origin[1] + lean[1], ps.origin[2] + ps.viewHeight + lean[2]};
    const float pr = aim.pitch * float(M_PI) / 180.0f, yr = aim.yaw * float(M_PI) / 180.0f;
    const game::Vec3 forward{std::cos(pr) * std::cos(yr), std::cos(pr) * std::sin(yr), -std::sin(pr)};
    const float spread = w.weaponFireSpread(weapon, ps.viewHeight, aim.aimSpread, adsFrac);
    struct Scope { // the shot's settings end with it, also when a script of the damage throws
        game::World& w;
        ~Scope() {
            w.fireSpreadSeed = -1;
            w.firePredicted = false;
        }
    } scope{w};
    w.fireSpreadSeed = shotSpreadSeed(commandTime, shot);
    if (note) *note = {w.fireSpreadSeed, spread};
    w.firePredicted = predicted;
    return w.clientFire(shooter, eye, forward, lastShot, spread);
}

bool ownClientHit(int event, int surface, int normalByte, int reflectByte) {
    return (event == 0xb6 || event == 0xb7) && surface == 7 && normalByte == reflectByte;
}

} // namespace iw2::netgame
