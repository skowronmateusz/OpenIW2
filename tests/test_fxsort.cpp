// Effect sprite draw order: back to front by view depth, so effects behind a smoke particle draw under it.
#include "game/fxsort.h"

#include <iostream>

int main() {
    using namespace iw2::game;
    int failures = 0;
    auto check = [&](bool c, int line) {
        if (!c) {
            std::cerr << "line " << line << " failed\n";
            ++failures;
        }
    };
#define CHECK(c) check((c), __LINE__)
    const float eye[3] = {10, 0, 0}, fwd[3] = {1, 0, 0};
    auto sp = [](const char* shader, float x) {
        FxSprite s;
        s.shader = shader;
        s.position = {x, 0, 0};
        return s;
    };
    // The smoke (blend) is nearer than the explosion (additive) and the blood behind it; the view weapon's flash is nearest.
    std::vector<FxSprite> v = {sp("smoke", 200), sp("explosion", 400), sp("flash", 12), sp("blood", 300), sp("smoke", 150)};
    sortFxSpritesBackToFront(v, eye, fwd);
    CHECK(v.size() == 5);
    CHECK(v[0].shader == "explosion" && v[1].shader == "blood" && v[2].shader == "smoke" && v[3].shader == "smoke" && v[4].shader == "flash");
    CHECK(v[2].position[0] == 200 && v[3].position[0] == 150);
    // Another player's rifle flash (a bolted sprite far away) sorts by depth like any sprite: behind smoke it draws under it.
    std::vector<FxSprite> m = {sp("flash_other", 500), sp("smoke", 300)};
    sortFxSpritesBackToFront(m, eye, fwd);
    CHECK(m[0].shader == "flash_other" && m[1].shader == "smoke");
    // The view weapon's flash (within kFxViewWeaponDepth of the eye) stays on top of the smoke beyond it, whatever the listing order.
    std::vector<FxSprite> vw = {sp("viewflash", 10 + 30), sp("smoke", 10 + 70), sp("smoke", 10 + 200)};
    sortFxSpritesBackToFront(vw, eye, fwd);
    CHECK(vw[0].position[0] == 210 && vw[1].position[0] == 80 && vw[2].shader == "viewflash");
    // Equal depth keeps the producing order.
    std::vector<FxSprite> t = {sp("a", 50), sp("b", 50), sp("c", 50)};
    sortFxSpritesBackToFront(t, eye, fwd);
    CHECK(t[0].shader == "a" && t[1].shader == "b" && t[2].shader == "c");
    // Depth is along the view direction, not the distance: a sprite far to the side is not behind one straight ahead.
    FxSprite side = sp("side", 100);
    side.position[1] = 5000;
    std::vector<FxSprite> w = {side, sp("ahead", 300)};
    sortFxSpritesBackToFront(w, eye, fwd);
    CHECK(w[0].shader == "ahead" && w[1].shader == "side");
    // A beam sorts by the middle of its ends.
    FxSprite beam = sp("tracer", 0);
    beam.beam = true;
    beam.beamA = {100, 0, 0};
    beam.beamB = {500, 0, 0};
    CHECK(fxSpriteDepth(beam, eye, fwd) == 290);
    // Behind the eye is negative depth and draws last.
    std::vector<FxSprite> x = {sp("behind", -100), sp("front", 100)};
    sortFxSpritesBackToFront(x, eye, fwd);
    CHECK(x[0].shader == "front" && x[1].shader == "behind");
    return failures ? 1 : 0;
}
