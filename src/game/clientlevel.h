// The client's caches that hold a level's animation data or are keyed by its entity numbers, and their one reset. A level ends or
// restarts in place (the host's fast restart rebuilds the World in the same object, a network client is told by the server command
// B / n, docs/spec/mp.md "Fast restart"): whatever is kept here was built from the old level's animation library and entities, so the
// reset drops all of it at once. The frame loop's reset of the rest of the level-bound client state (effects, the view weapon, the
// killcam) runs this one too; the caches here never outlive the level instance they were filled for.
#pragma once

#include "game/animtree.h"
#include "game/playershadowbody.h"
#include "game/world.h"
#include "script/value.h"

#include <map>
#include <utility>

namespace iw2::game {

struct ClientLevelCaches {
    // Entity origin and angles before the latest server frame (the drawn pose is interpolated from it).
    std::map<int, std::pair<script::Vec3, script::Vec3>> lerpPrev;
    // The animation state before the last server frame; it points into the old level's trees and xanims.
    std::map<int, AnimState> prevAnim;
    std::map<int, std::pair<float, float>> prevTurret; // turret pitch / yaw before the last server frame
    std::map<int, int> prevTexScroll;                  // vehicle tread accumulator before the last server frame
    PlayerShadowBodyOwner shadowBody;                  // the player's shadow-only body: its pose state points into the level's trees

    // Ties the caches to the level instance in `world`: when it is not the one they were filled for (the level was rebuilt, also in the
    // same object), everything is dropped first. Called before the caches are written and before they are read, so no entry of an
    // old level is ever read, whatever the order of the restart's detection and the frame's work.
    void bind(const World& world) {
        if (instance_ == world.instanceId()) return;
        reset();
        instance_ = world.instanceId();
    }

    // The interpolation caches and the shadow body of the level that ended; the next frame starts them afresh.
    void reset() {
        lerpPrev.clear();
        prevAnim.clear();
        prevTurret.clear();
        prevTexScroll.clear();
        shadowBody.drop();
    }

private:
    uint64_t instance_ = 0; // the level instance the caches were filled for (World::instanceId())
};

} // namespace iw2::game
