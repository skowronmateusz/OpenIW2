// The lean of a multiplayer player's body (docs/spec/mp-players.md "Lean and torso controls"): the controls the original puts on
// the body's tags from the entity state's lean fraction, shared by the server's pose (hit boxes, the bots' sight) and the drawing.
#pragma once

#include "assets/xmodel.h"

#include <array>

namespace iw2::game {

enum class LeanStance { Stand = 0, Crouch = 1, Prone = 2 };

// The control angles (degrees: about the lateral axis, the vertical axis, the forward axis) of the four spine and head tags and
// of the root, and the root's shift in model axes.
struct PlayerLeanControls {
    std::array<float, 3> backLow{}, backMid{}, backUp{}, head{};
    std::array<float, 3> rootAngles{}, rootShift{};
};

// The controls of the lean fraction `lean` (the entity state's leanf, -0.5..0.5, negative left) in a stance. Everything the
// original also feeds into these tags (torso and waist pitch, the leg and torso yaws, the torso height) is zero here.
PlayerLeanControls playerLeanControls(float lean, LeanStance stance);

// The pose with the lean's controls on it (the pose itself when lean is 0 or the model lacks the tags).
assets::XPose applyPlayerLean(const assets::XModelParts& parts, const assets::XPose& pose, float lean, LeanStance stance);

} // namespace iw2::game
