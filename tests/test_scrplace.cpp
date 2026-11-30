// Screen placement codes of the 2D drawing (docs/spec/screen-placement.md).

#include "ui/scrplace.h"

#include <cmath>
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

bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

using namespace iw2::ui;

} // namespace

int main() {
    // The registered window: the 4:3 scale follows the height, the fullscreen scale the width (values of the original's setup).
    {
        const ScrPlace p = ScrPlace::forWindow(1920, 1080);
        CHECK(near(p.sx, 2.25f) && near(p.sy, 2.25f) && near(p.fsx, 3.0f) && near(p.fsy, 2.25f));
        CHECK(near(p.left43, 240.0f));
        CHECK(near(ScrPlace::forWindow(2560, 1080).left43, 560.0f));
        CHECK(near(ScrPlace::forWindow(800, 600).sx, 1.25f) && near(ScrPlace::forWindow(800, 600).left43, 0.0f));
        // A 5:4 window: the 4:3 box is wider than the window, its left edge is outside.
        CHECK(near(ScrPlace::forWindow(1280, 1024).left43, -42.6667f));
        // A scene pixel aspect of 1.5 narrows the 4:3 box.
        const ScrPlace q = ScrPlace::forWindow(1920, 1080, 1.5f);
        CHECK(near(q.sx, 1.5f) && near(q.sy, 2.25f) && near(q.left43, 480.0f));
    }
    // The horizontal codes on 1920 x 1080 for a rectangle at x 10, width 20.
    {
        const ScrPlace p = ScrPlace::forWindow(1920, 1080);
        auto at = [&](int code) { return p.place(code, kVSubTop, 10, 0, 20, 0); };
        CHECK(near(at(kHSubLeft).x, 240.0f + 22.5f) && near(at(kHSubLeft).w, 45.0f)); // the 4:3 box
        CHECK(near(at(kHLeft).x, 22.5f));                                             // the window edge, not the box
        CHECK(near(at(kHCenter).x, 960.0f + 22.5f));
        CHECK(near(at(kHRight).x, 1920.0f + 22.5f));
        CHECK(near(at(kHFullscreen).x, 30.0f) && near(at(kHFullscreen).w, 60.0f));
        CHECK(near(at(kHNoScale).x, 10.0f) && near(at(kHNoScale).w, 20.0f));
        CHECK(near(at(kHTo640).x, 10.0f / 2.25f));
        CHECK(near(at(kHCenterSafe).x, 960.0f + 22.5f));
        CHECK(near(at(9).x, at(kHSubLeft).x)); // an unknown code acts as SUBLEFT
    }
    // The vertical codes: subtop and top agree without a safe area; bottom and middle follow the window height.
    {
        const ScrPlace p = ScrPlace::forWindow(1920, 1080);
        auto at = [&](int code) { return p.place(kHSubLeft, code, 0, -60, 0, 12); };
        CHECK(near(at(kVSubTop).y, -135.0f) && near(at(kVSubTop).h, 27.0f));
        CHECK(near(at(kVTop).y, -135.0f));
        CHECK(near(at(kVMiddle).y, 540.0f - 135.0f));
        CHECK(near(at(kVBottom).y, 1080.0f - 135.0f));
        CHECK(near(at(kVFullscreen).y, -135.0f));
        CHECK(near(at(kVNoScale).y, -60.0f));
        CHECK(near(at(kVCenterSafe).y, 540.0f - 135.0f));
    }
    // The game-message window of the MP client (LEFT / BOTTOM, x 6, y -128): the window's left edge, 128 units above the bottom.
    {
        const ScrPlace p = ScrPlace::forWindow(1920, 1080);
        const Placed r = p.place(kHLeft, kVBottom, 6, -128, 1, 1);
        CHECK(near(r.x, 13.5f) && near(r.y, 1080.0f - 288.0f));
    }
    // The element names and their codes; an unknown name acts as subleft / subtop.
    CHECK(horzAlignCode("subleft") == 0 && horzAlignCode("left") == 1 && horzAlignCode("center") == 2 && horzAlignCode("right") == 3);
    CHECK(horzAlignCode("fullscreen") == 4 && horzAlignCode("noscale") == 5 && horzAlignCode("alignto640") == 6 && horzAlignCode("center_safearea") == 7);
    CHECK(horzAlignCode("nonsense") == 0 && horzAlignCode("") == 0);
    CHECK(vertAlignCode("subtop") == 0 && vertAlignCode("top") == 1 && vertAlignCode("middle") == 2 && vertAlignCode("bottom") == 3);
    CHECK(vertAlignCode("fullscreen") == 4 && vertAlignCode("alignto480") == 6 && vertAlignCode("center_safearea") == 7);
    // An element at x 10 with "left" sits at the window edge on a wide window, with "subleft" in the 4:3 box.
    {
        const ScrPlace p = ScrPlace::forWindow(1920, 1080);
        CHECK(near(p.placeX(horzAlignCode("left"), 10), 22.5f));
        CHECK(near(p.placeX(horzAlignCode("subleft"), 10), 262.5f));
        CHECK(near(p.placeX(horzAlignCode("right"), -10), 1920.0f - 22.5f));
    }
    // Text origin rounding: to nearest, a tie goes up.
    CHECK(roundTextOrigin(10.4f) == 10.0f && roundTextOrigin(10.6f) == 11.0f);
    CHECK(roundTextOrigin(10.5f) == 11.0f && roundTextOrigin(11.5f) == 12.0f && roundTextOrigin(-0.5f) == 0.0f);
    // The text height: the pixel height times the normalised scale, truncated.
    CHECK(textHeightPx(48, 0.5f) == 24);
    CHECK(textHeightPx(48, 0.41f) == 19); // 19.68
    CHECK(textHeightPx(32, 0.2083333f) == 9);
    CHECK(textHeightPx(48, 1.0f / 3.0f) == 16);
    CHECK(near(normalizedTextScale(0.5f, 24), 1.0f));
    return failures ? 1 : 0;
}
