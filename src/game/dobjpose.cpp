// docs/spec/xmodel.md "Attached models". Implemented from the spec.
#include "game/dobjpose.h"

#include <cctype>

namespace iw2::game {

namespace {

std::string lowerKey(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

std::vector<std::string> dobjBoneKeys(const assets::XModelParts& parts) {
    std::vector<std::string> keys;
    keys.reserve(parts.bones.size());
    for (const auto& b : parts.bones) keys.push_back(lowerKey(b.name));
    return keys;
}

void dobjAddBones(DObjBoneMap& map, const std::vector<std::string>& keys, const assets::XPose& pose) {
    if (map.empty()) map.reserve(256);
    for (size_t i = 0; i < keys.size() && i < pose.position.size(); ++i) map.emplace(keys[i], std::make_pair(pose.position[i], pose.rotation[i]));
}

assets::XPose dobjAttachedPose(const DObjBoneMap& bones, const assets::XModelParts& parts, const std::vector<std::string>& keys,
                               const std::string& tag, const assets::XPose* animated) {
    const size_t n = parts.bones.size();
    assets::XPose pose;
    pose.position.assign(n, {0, 0, 0});
    pose.rotation.assign(n, assets::Quat{});
    const auto tagIt = tag.empty() ? bones.end() : bones.find(lowerKey(tag));
    const bool meld = tagIt == bones.end(); // no tag, or the tag was not found (0x4734d1: the model keeps "no attach bone")
    for (size_t i = 0; i < n; ++i) {
        const assets::XBone& b = parts.bones[i];
        const auto earlier = i < keys.size() ? bones.find(keys[i]) : bones.end();
        const bool named = earlier != bones.end(); // an earlier model has a bone of this name
        if (meld && named) {
            pose.position[i] = earlier->second.first;
            pose.rotation[i] = earlier->second.second;
            continue;
        }
        const bool anim = animated && !named;
        if (b.parent < 0) {
            // A root bone that no animation moves is the identity at the model's origin.
            const assets::Quat lr = anim ? animated->rotation[i] : assets::Quat{};
            const std::array<float, 3> lo = anim ? animated->position[i] : std::array<float, 3>{0, 0, 0};
            if (meld) {
                pose.rotation[i] = lr;
                pose.position[i] = lo;
            } else {
                const auto& [tp, tr] = tagIt->second;
                pose.rotation[i] = assets::multiply(tr, lr);
                const auto o = assets::rotate(tr, lo);
                pose.position[i] = {tp[0] + o[0], tp[1] + o[1], tp[2] + o[2]};
            }
            continue;
        }
        const size_t p = size_t(b.parent);
        assets::Quat lr = b.localRotation;
        std::array<float, 3> lo = b.localOffset;
        if (anim) { // the local transform of the animated pose against its parent
            const assets::Quat& pr = animated->rotation[p];
            const assets::Quat inv{-pr.x, -pr.y, -pr.z, pr.w};
            lr = assets::multiply(inv, animated->rotation[i]);
            lo = assets::rotate(inv, {animated->position[i][0] - animated->position[p][0], animated->position[i][1] - animated->position[p][1],
                                      animated->position[i][2] - animated->position[p][2]});
        }
        pose.rotation[i] = assets::multiply(pose.rotation[p], lr);
        const auto o = assets::rotate(pose.rotation[p], lo);
        pose.position[i] = {pose.position[p][0] + o[0], pose.position[p][1] + o[1], pose.position[p][2] + o[2]};
    }
    return pose;
}

} // namespace iw2::game
