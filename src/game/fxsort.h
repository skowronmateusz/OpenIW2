// Draw order of the effect sprites (FxSprite): back to front along the view direction.
// The renderer draws sprites in the order the cgame submitted them (docs/spec/effects.md "Draw order of effect sprites"); the
// submission order of the effect elements is not decoded. TODO(spec): until it is, iw2view orders by view depth, so a sprite behind
// a smoke particle is drawn first and the smoke covers it whatever the blend mode (additive explosions, blood) of either.
#pragma once
#include "game/fx.h"

#include <algorithm>
#include <vector>

namespace iw2::game {

// View depth of a sprite: forward . (p - eye) of its centre (the middle of the two ends for beams, tails and cylinders).
inline float fxSpriteDepth(const FxSprite& s, const float eye[3], const float fwd[3]) {
    float p[3] = {s.position[0], s.position[1], s.position[2]};
    if (s.beam || s.cylinder)
        for (int k = 0; k < 3; ++k) p[k] = 0.5f * (s.beamA[k] + s.beamB[k]);
    return fwd[0] * (p[0] - eye[0]) + fwd[1] * (p[1] - eye[1]) + fwd[2] * (p[2] - eye[2]);
}

// The view weapon's own effects (flash, brass, 0x4b6660) are world-space sprites near the eye; the renderer draws that group in the
// depth range of the weapon, over everything. TODO(spec): [effect group flag not traced] sprites closer than this along the view
// direction are drawn after all others (the weapon tags lie within it), still back to front among themselves.
constexpr float kFxViewWeaponDepth = 64.0f;

// Stable: sprites of equal depth keep the order the effect system produced them in.
inline void sortFxSpritesBackToFront(std::vector<FxSprite>& sprites, const float eye[3], const float fwd[3]) {
    std::vector<std::pair<float, size_t>> order;
    order.reserve(sprites.size());
    for (size_t i = 0; i < sprites.size(); ++i) order.push_back({fxSpriteDepth(sprites[i], eye, fwd), i});
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
        const bool na = a.first < kFxViewWeaponDepth, nb = b.first < kFxViewWeaponDepth;
        return na != nb ? nb : a.first > b.first;
    });
    std::vector<FxSprite> sorted;
    sorted.reserve(sprites.size());
    for (const auto& o : order) sorted.push_back(std::move(sprites[o.second]));
    sprites = std::move(sorted);
}

// For vectors with x, y, z members (the view's position and forward).
template <class V>
void sortFxSpritesBackToFront(std::vector<FxSprite>& sprites, const V& eye, const V& fwd) {
    const float e[3] = {eye.x, eye.y, eye.z}, f[3] = {fwd.x, fwd.y, fwd.z};
    sortFxSpritesBackToFront(sprites, e, f);
}

} // namespace iw2::game
