// The cursor hint's hold and fade (cgame cursor-hint draw, VA 0x4a9b50 in the patch 1.3 SP executable, which calls the colour fade
// 0x4b0900 with cg_hintFadeTime): while a hint is set its start time is the current frame time; once it is gone the last hint stays for
// the fade time with an alpha that falls over the last `span` milliseconds, then it is dropped. The icon and the text are drawn from the
// same held hint, so they come and go together.
//
// The times are the client's frame clock (clienttime.h), which restarts with every level: a held hint belongs to the level that set it
// and must be forgotten with it (reset), or its start time from the old clock keeps it drawn until the new clock catches up.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>

#include "game/hudfade.h"

namespace iw2::game {

class CursorHintFade {
public:
    struct Hint {
        int hint = 0;        // HINT_* class (2 usable, 3 health, 4 friendly), 0 none
        std::string weapon;  // a weapon hint: the weapon whose icon is drawn
        std::string text;    // the hint string (localization key, may be empty)
        bool active() const { return hint != 0 || !weapon.empty(); }
    };

    // cg_hintFadeTime (default 100 ms) and the 0x4b0900 span argument (100).
    static constexpr int64_t kFadeTimeMs = 100, kFadeSpanMs = 100;

    // One drawn frame at `nowMs`: the current hint (empty when none). Returns the alpha to draw the held hint with (0..1), or a
    // negative value when nothing is drawn.
    float update(const Hint& current, int64_t nowMs, int64_t fadeTimeMs = kFadeTimeMs, int64_t spanMs = kFadeSpanMs) {
        if (current.active()) {
            start_ = nowMs;
            held_ = current;
            valid_ = true;
            return 1.0f;
        }
        if (!valid_) return -1.0f;
        // A clock that restarted under a held hint (nowMs before its start) cannot be the same level's: drop it.
        const float a = nowMs < start_ ? -1.0f : hudFadeAlpha(start_, nowMs, fadeTimeMs, spanMs);
        if (a < 0.0f) {
            valid_ = false;
            return -1.0f;
        }
        return a;
    }

    const Hint& held() const { return held_; }
    bool valid() const { return valid_; }
    void reset() { *this = CursorHintFade{}; }

private:
    Hint held_;
    int64_t start_ = 0;
    bool valid_ = false;
};

// The icon of a held hint (0x4a9b50; icons registered at 0x4a2ca6...): hint 2 gfx/icons/hint_usable, 3 hint_health, 4
// hint_friendly; a weapon hint the weapon's hudIcon (hint_usable without one, 0x4b3cb7), twice as wide with wideListIcon.
// `weaponDef`: the hint weapon's fields by lower-case key (null when unknown). An empty material draws nothing.
// The draw has no test of the turret bits of eFlags (0x4a9960..0x4a9f20 never read 0xf70964; the patch 1.3 MP executable's
// 0x4c5a30..0x4c5f10 never read its copy 0x1513ce4): the drop hint the server sets for a client on a turret (the turret
// weapon, with its dropHintString) is drawn like any other weapon hint, with the gun's icon.
struct CursorHintIcon {
    std::string material;
    bool wide = false;
};
inline CursorHintIcon cursorHintIcon(const CursorHintFade::Hint& h, const std::map<std::string, std::string>* weaponDef) {
    CursorHintIcon out;
    if (!h.weapon.empty()) {
        const auto icon = weaponDef ? weaponDef->find("hudicon") : std::map<std::string, std::string>::const_iterator{};
        out.material = weaponDef && icon != weaponDef->end() && !icon->second.empty() ? icon->second : "gfx/icons/hint_usable";
        const auto wide = weaponDef ? weaponDef->find("widelisticon") : std::map<std::string, std::string>::const_iterator{};
        out.wide = weaponDef && wide != weaponDef->end() && wide->second != "0";
    } else if (h.hint == 2) out.material = "gfx/icons/hint_usable";
    else if (h.hint == 3) out.material = "hint_health";
    else if (h.hint == 4) out.material = "hint_friendly";
    return out;
}

// The crosshair colour (0x4bce70): pm_flags 0x100000 (a friendly under the crosshair) gives (0.25, 1, 0.25), 0x200000 (an
// enemy, with cg_crosshairEnemyColor, default 1) (1, 0.25, 0.25), else white. The hand weapon's crosshair, the turret
// reticle (0x4bcef0, at 0x4bcf7c) and the vehicle weapon's reticle (0x4bd000, at 0x4bd07f) all take it. The patch 1.3 MP
// executable's turret reticle 0x4c8da0 calls its copy 0x4c8d50 at 0x4c8e1e, which has the friendly case only:
// `enemyColor` false.
inline std::array<float, 3> crosshairRgb(uint32_t pmFlags, bool enemyColor = true) {
    if (pmFlags & 0x100000u) return {0.25f, 1.0f, 0.25f};
    if (enemyColor && (pmFlags & 0x200000u)) return {1.0f, 0.25f, 0.25f};
    return {1.0f, 1.0f, 1.0f};
}

} // namespace iw2::game
