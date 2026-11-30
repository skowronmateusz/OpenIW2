// Screen placement of the 2D drawing (docs/spec/screen-placement.md): the 640x480 virtual screen mapped onto the window by the
// horizontal and vertical placement codes, and the text height rule of the HUD text calls. Header only; every number is
// derived from the spec, the tests (tests/test_scrplace.cpp) hold the behaviours.
#pragma once

#include <algorithm>
#include <cmath>
#include <string_view>

namespace iw2::ui {

// The placement codes of a hudelem's horzalign / vertalign, a menu's HORIZONTAL_ALIGN_* / VERTICAL_ALIGN_* and the codes the
// cgame passes to its text and window draws: the same numbers everywhere.
enum PlaceH { kHSubLeft = 0, kHLeft = 1, kHCenter = 2, kHRight = 3, kHFullscreen = 4, kHNoScale = 5, kHTo640 = 6, kHCenterSafe = 7 };
enum PlaceV { kVSubTop = 0, kVTop = 1, kVMiddle = 2, kVBottom = 3, kVFullscreen = 4, kVNoScale = 5, kVTo480 = 6, kVCenterSafe = 7 };

// The names a script gives a HUD element (the original's name tables 0x5dcac4.. in this order; an unknown name acts as 0). "subright" is no name
// of the original; the port's earlier scripts' reading of it (the window edge) is kept as RIGHT.
inline int horzAlignCode(std::string_view n) {
    static constexpr std::string_view names[] = {"subleft", "left", "center", "right", "fullscreen", "noscale", "alignto640", "center_safearea"};
    for (int i = 0; i < 8; ++i)
        if (n == names[i]) return i;
    return n == "subright" ? kHRight : kHSubLeft;
}
inline int vertAlignCode(std::string_view n) {
    static constexpr std::string_view names[] = {"subtop", "top", "middle", "bottom", "fullscreen", "noscale", "alignto480", "center_safearea"};
    for (int i = 0; i < 8; ++i)
        if (n == names[i]) return i;
    return kVSubTop;
}

struct Placed {
    float x = 0, y = 0, w = 0, h = 0;
};

// The mapping the renderer's window registers (VAs in the patch 1.3 MP executable 0x44bb70, applied by 0x44be80; the SP
// executable has the same pair at 0x440e60). `pixelAspect` is the renderer's scene pixel aspect (1 for square pixels).
struct ScrPlace {
    float sx = 1, sy = 1;         // 640x480 virtual units to window pixels, the 4:3 scale
    float fsx = 1, fsy = 1;       // the fullscreen scale (window width / 640, window height / 480)
    float left43 = 0;             // window x of the left edge of the 4:3 box
    float winW = 640, winH = 480; // the window size in pixels (the centre codes use half of it)
    float minX = 0, minY = 0;     // the viewable rectangle (the whole window: no safe area inset)
    float maxX = 640, maxY = 480;

    static ScrPlace forWindow(float windowW, float windowH, float pixelAspect = 1.0f) {
        ScrPlace p;
        const float v43 = windowH / pixelAspect * (4.0f / 3.0f); // the width of the 4:3 box in pixels
        p.sx = v43 / 640.0f;
        p.sy = windowH / 480.0f;
        p.fsx = windowW / 640.0f;
        p.fsy = windowH / 480.0f;
        p.left43 = (windowW - v43) * 0.5f;
        p.winW = p.maxX = windowW;
        p.winH = windowH;
        p.maxY = windowH;
        return p;
    }

    // 0x44be80: the rectangle (x, y, w, h) in virtual units to window pixels. An unknown code acts as SUBLEFT / SUBTOP.
    Placed place(int hCode, int vCode, float x, float y, float w, float h) const {
        Placed r;
        switch (hCode) {
        case kHLeft: r.x = sx * x + minX, r.w = w * sx; break;
        case kHCenter: r.x = sx * x + winW * 0.5f, r.w = w * sx; break;
        case kHRight: r.x = sx * x + maxX, r.w = w * sx; break;
        case kHFullscreen: r.x = x * fsx, r.w = w * fsx; break;
        case kHNoScale: r.x = x, r.w = w; break;
        case kHTo640: r.x = x / sx, r.w = w / sx; break;
        case kHCenterSafe: r.x = sx * x + (maxX + minX) * 0.5f, r.w = w * sx; break;
        default: r.x = sx * x + left43, r.w = w * sx; break;
        }
        switch (vCode) {
        case kVTop: r.y = sy * y + minY, r.h = h * sy; break;
        case kVMiddle: r.y = sy * y + winH * 0.5f, r.h = h * sy; break;
        case kVBottom: r.y = sy * y + maxY, r.h = h * sy; break;
        case kVFullscreen: r.y = y * fsy, r.h = h * fsy; break;
        case kVNoScale: r.y = y, r.h = h; break;
        case kVTo480: r.y = y / sy, r.h = h / sy; break;
        case kVCenterSafe: r.y = sy * y + (maxY + minY) * 0.5f, r.h = h * sy; break;
        default: r.y = sy * y, r.h = h * sy; break;
        }
        return r;
    }
    float placeX(int hCode, float x) const { return place(hCode, kVSubTop, x, 0, 0, 0).x; }
    float placeY(int vCode, float y) const { return place(kHSubLeft, vCode, 0, y, 0, 0).y; }
};

// The text calls of the cgame (0x5322c0) put the drawn origin on whole pixels: the placed value plus 2^-30, rounded to nearest
// (a tie goes up). The text scale they pass on to the renderer is the placed scale (scale times the 4:3 scale).
inline float roundTextOrigin(float v) { return float(std::nearbyint(double(v) + 9.313225746154785e-10)); }

// The renderer's normalised text scale (0x68a310): scale * 48 / font pixel height.
inline float normalizedTextScale(float scale, int fontPixelHeight) { return float(double(scale) * 48.0 / double(fontPixelHeight)); }

// The text height the HUD code works with: the font's pixel height (0x68a318) times the normalised scale, truncated to a whole
// number (the C float to int conversion, 0x57f114).
inline int textHeightPx(int fontPixelHeight, float scale) {
    return int(double(fontPixelHeight) * double(normalizedTextScale(scale, fontPixelHeight)));
}

} // namespace iw2::ui
