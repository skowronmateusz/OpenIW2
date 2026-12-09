// The skeleton of an entity that is made of several models (docs/spec/xmodel.md "Attached models"): the body and the models
// attached to it share one list of bones. Implemented from the spec.
#pragma once

#include "assets/xmodel.h"

#include <array>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace iw2::game {

// Bone transforms in entity space by lower-case bone name, filled model by model in the order body, first attachment, second
// attachment and so on. A name keeps the bone of the first model that has it (0x4725f0).
using DObjBoneMap = std::unordered_map<std::string, std::pair<std::array<float, 3>, assets::Quat>>;

// The lower-case bone names of a skeleton (the keys of DObjBoneMap), in bone order.
std::vector<std::string> dobjBoneKeys(const assets::XModelParts& parts);

// Adds a posed model's bones to the map.
void dobjAddBones(DObjBoneMap& map, const std::vector<std::string>& keys, const assets::XPose& pose);

// The pose of an attached model in entity space. `bones` holds the models before it, `keys` are dobjBoneKeys(parts), `tag` is the
// attach tag ("" for none). `animated` is the pose of the entity's animation tree for this model alone (AnimState::pose(parts)),
// or nullptr for an entity without animation.
//   - A model attached without a tag, or to a tag that no earlier model has, is melded (0x472660): each of its bones whose name an
//     earlier model has takes that bone's transform.
//   - The root bones of a model attached to a tag hang on the tag bone (0x473390, 0x472d9e).
//   - Every other bone is composed with its parent from its local transform: the animated one, or the model's base one when
//     there is no animation or (0x475320: an animation moves only the first bone of a name) an earlier model has the name.
assets::XPose dobjAttachedPose(const DObjBoneMap& bones, const assets::XModelParts& parts, const std::vector<std::string>& keys,
                               const std::string& tag, const assets::XPose* animated);

} // namespace iw2::game
