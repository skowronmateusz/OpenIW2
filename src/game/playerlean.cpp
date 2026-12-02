#include "game/playerlean.h"

#include <cctype>
#include <cmath>
#include <string>
#include <vector>

namespace iw2::game {

PlayerLeanControls playerLeanControls(float lean, LeanStance stance) {
    PlayerLeanControls c;
    // g = (2 - |lean|) * lean (the view's lean factor, 0x440380), and the controls' angle in degrees 46.25 g (0x4fa9d7).
    const float g = (2.0f - std::fabs(lean)) * lean;
    if (g == 0.0f) return c;
    float angle = g * 46.25f;
    const bool prone = stance == LeanStance::Prone, crouch = stance == LeanStance::Crouch;
    // The root's lateral shift: g times 2.5 leaning right, 5 leaning left, 12.5 leaning left crouched (0x4faa0d..0x4faa45).
    const float k = g > 0 ? 2.5f : crouch ? 12.5f : 5.0f;
    c.rootShift = {0.0f, -g * k, 0.0f};
    if (prone) {
        // Lying, the upper body swings about the vertical axis (0x4faa84..0x4fabeb).
        c.backLow = {0.0f, -1.2f * angle, 0.3f * angle};
        c.backMid = {0.0f, -0.2f * angle, 0.2f * angle};
        c.backUp = {0.0f, angle, -0.2f * angle};
        c.head = {0.0f, 0.0f, -0.3f * (angle * 0.5f)};
        return c;
    }
    // Upright: the body rolls about the forward axis 3.75 g at the root, the spine bends (a quarter more standing, or leaning left
    // crouched, 0x4fabfb..0x4fac29) and the upper back and head straighten.
    c.rootAngles = {0.0f, 0.0f, 3.75f * g};
    if (!crouch || g <= 0) angle *= 1.25f;
    c.backLow = {0.0f, 0.0f, 0.5f * angle};
    c.backMid = {0.0f, 0.0f, 0.5f * angle};
    c.backUp = {0.0f, 0.0f, -0.6f * angle};
    c.head = {0.0f, 0.0f, -0.3f * angle};
    return c;
}

assets::XPose applyPlayerLean(const assets::XModelParts& parts, const assets::XPose& pose, float lean, LeanStance stance) {
    if (lean == 0.0f || pose.rotation.size() != parts.bones.size()) return pose;
    const PlayerLeanControls pc = playerLeanControls(lean, stance);
    struct Item {
        const char* tag;
        const std::array<float, 3>* angles;
        const std::array<float, 3>* shift;
    };
    const std::array<float, 3> none{};
    const Item items[] = {{"tag_origin", &pc.rootAngles, &pc.rootShift}, {"back_low", &pc.backLow, &none}, {"back_mid", &pc.backMid, &none},
                          {"back_up", &pc.backUp, &none},                {"head", &pc.head, &none}};
    std::vector<assets::BoneControl> ctl;
    for (const Item& it : items)
        for (size_t i = 0; i < parts.bones.size(); ++i) {
            std::string n = parts.bones[i].name;
            for (char& ch : n) ch = char(std::tolower(static_cast<unsigned char>(ch)));
            if (n != it.tag) continue;
            ctl.push_back({int(i), assets::anglesQuat((*it.angles)[0], (*it.angles)[1], (*it.angles)[2]), *it.shift});
            break;
        }
    return ctl.empty() ? pose : assets::applyModelControls(parts, pose, ctl);
}

} // namespace iw2::game
