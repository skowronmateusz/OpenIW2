// Tests for the effect text parser and the sight blockers of the effect runtime.

#include "assets/efx.h"
#include "game/fx.h"

#include <cmath>
#include <iostream>
#include <memory>

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)
} // namespace

int main() {
    const char* text =
        "Particle\r\n{\r\n\tname\t\tglow\r\n\tflags\tuseAlpha relative\r\n\tlife 100 200\r\n"
        "\trgb\r\n\t{\r\n\t\tcurve\r\n\t\t[\r\n\t\t\t0 1 0.5 0.25\r\n\t\t\t1 0 0 0\r\n\t\t]\r\n\t}\r\n"
        "\tsize\r\n\t{\r\n\t\tcurve\r\n\t\t[\r\n\t\t\t0.5 2 9 9\r\n\t\t]\r\n\t\tscale 10 20\r\n\t}\r\n"
        "\tshaders\r\n\t[\r\n\t\tgfx_a\r\n\t\tgfx_b\r\n\t]\r\n}\r\n";
    const auto fx = iw2::assets::parseEfx(text);
    CHECK(fx.elements.size() == 1);
    const auto& e = fx.elements[0];
    CHECK(e.type == "Particle" && e.name == "glow");
    CHECK(e.flags().size() == 2 && e.flags()[1] == "relative");
    CHECK(e.numbers("life").size() == 2 && e.numbers("life")[1] == 200);
    CHECK(e.list("shaders").size() == 2 && e.list("shaders")[1] == "gfx_b");
    const auto& rgb = e.graphs.at("rgb");
    CHECK(rgb.dims == 3 && std::fabs(rgb.sample(0.5f, 1) - 0.25f) < 1e-5f);
    const auto& size = e.graphs.at("size");
    CHECK(size.points.size() == 3);                  // 0 and 1 added around the single row at 0.5
    CHECK(size.points[0][1] == 2 && size.points[2][1] == 2);
    CHECK(size.scaleMin == 10 && size.scaleMax == 20);

    // Legacy channel syntax (0x487910 -> 0x47eb10): minefield.efx style `start` / `end` / `flags linear`.
    {
        const char* leg =
            "Line\n{\n\tlife 1422\n"
            "\talpha\n\t{\n\t\tend\t0\n\t\tflags\tlinear\n\t}\n"
            "\tsize\n\t{\n\t\tstart\t32 74\n\t\tend\t442 342\n\t\tflags\tlinear\n\t}\n"
            "\tlength\n\t{\n\t\tstart\t2\n\t\tend\t3\n\t}\n}\n";
        const auto lfx = iw2::assets::parseEfx(leg);
        const auto& le = lfx.elements.at(0);
        const auto& a = le.graphs.at("alpha"); // alpha: M = 1, start defaults to 1 -> rows {0, 1}, {1, 0}
        CHECK(a.points.size() == 2 && a.points[0][1] == 1.0f && a.points[1][1] == 0.0f);
        CHECK(a.scaleMin == 1.0f && a.scaleMax == 1.0f);
        const auto& sz = le.graphs.at("size"); // M = 392 * 4/3, scale M -/+ 21, values mid / M
        const float M = 392.0f * 1.3333334f;
        CHECK(sz.points.size() == 2);
        CHECK(std::fabs(sz.points[0][1] - 53.0f / M) < 1e-5f && std::fabs(sz.points[1][1] - 392.0f / M) < 1e-5f);
        CHECK(std::fabs(sz.scaleMin - (M - 21.0f)) < 1e-3f && std::fabs(sz.scaleMax - (M + 21.0f)) < 1e-3f);
        const auto& ln = le.graphs.at("length"); // no flags: 16 rows of the constant start value (f = 1)
        CHECK(ln.points.size() == 16 && std::fabs(ln.points[15][0] - 1.0f) < 1e-6f);
        CHECK(std::fabs(ln.points[7][1] * 4.0f - 2.0f) < 1e-5f); // M = max(1, 3 * 4/3) = 4
    }

    // Line with org2fromTrace (0x48c850): B = A + (A + row0 * 16384 - A) * fraction.
    {
        auto lineFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            "Line\n{\n\tspawnFlags org2fromTrace\n\tlife 1000\n\tshaders\n\t[\n\t\tgfx_x\n\t]\n}\n"));
        iw2::game::FxSystem ls;
        ls.trace = [](const iw2::game::FVec&, const iw2::game::FVec&, const iw2::game::FVec&, const iw2::game::FVec&, float& frac, iw2::game::FVec& n) { frac = 0.25f; n = {0, 0, 1}; return true; };
        ls.viewValid = true;
        ls.viewOrigin = {0, 500, 0};
        ls.play(lineFx, {10, 0, 0}, {1, 0, 0}, 0);
        const auto sp = ls.sprites(100);
        CHECK(sp.size() == 1);
        if (sp.size() == 1) CHECK(sp[0].beamTail && std::fabs(sp[0].beamB[0] - (10.0f + 4096.0f)) < 1e-2f && sp[0].beamA[0] == 10.0f);
    }

    // 0xf79778 around a play: an undelayed Decal draws nothing, a delayed one spawns after the flag and still does.
    {
        const char* shaders = "\tshaders\n\t[\n\t\tgfx_x\n\t]\n}\n";
        auto now = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(std::string("Decal\n{\n") + shaders));
        auto later = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(std::string("Decal\n{\n\tdelay 50\n") + shaders));
        iw2::game::FxSystem ds;
        ds.noImmediateMarks = true;
        ds.play(now, {0, 0, 0}, {1, 0, 0}, 1000);
        ds.play(later, {0, 0, 0}, {1, 0, 0}, 1000);
        ds.noImmediateMarks = false;
        CHECK(ds.takeDecals(2000).size() == 1);
        ds.play(now, {0, 0, 0}, {1, 0, 0}, 3000);
        CHECK(ds.takeDecals(4000).size() == 1);
    }

    // Colour bytes (0x4819b0 / 0x481a40): without useAlpha rgb is scaled by alpha and alpha is 255; with it alpha is kept.
    {
        const char* body = "\tlife 1000\n\trgb\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1 0.5 1\n\t\t]\n\t}\n"
                           "\talpha\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 0.5\n\t\t]\n\t}\n\tshaders\n\t[\n\t\tgfx_x\n\t]\n}\n";
        for (const bool useAlpha : {false, true}) {
            auto fxDef = std::make_shared<iw2::assets::EfxEffect>(
                iw2::assets::parseEfx(std::string("Particle\n{\n") + (useAlpha ? "\tflags useAlpha\n" : "") + body));
            iw2::game::FxSystem s;
            s.viewValid = true;
            s.viewOrigin = {0, 500, 0};
            s.play(fxDef, {10, 0, 0}, {1, 0, 0}, 0);
            const auto sp = s.sprites(100);
            CHECK(sp.size() == 1);
            if (sp.size() != 1) continue;
            if (useAlpha) CHECK(sp[0].rgba[0] == 1.0f && std::fabs(sp[0].rgba[3] - 0.5f) < 1e-6f);
            else CHECK(sp[0].rgba[0] == 127.0f / 255.0f && sp[0].rgba[1] == 63.0f / 255.0f && sp[0].rgba[3] == 1.0f);
        }
        float c[4] = {1.0f, 0.2f, -1.0f, 2.0f}; // channels are clamped first: alpha 1 keeps the truncated bytes
        iw2::game::fxPremultiplyAlpha(c);
        CHECK(c[0] == 1.0f && c[1] == 51.0f / 255.0f && c[2] == 0.0f && c[3] == 1.0f);
    }

    // Cylinder (0x483450 / DLL 0x100401f0): B = A + length * row0, radii size2 (A) / size (B), segments from the distance.
    {
        auto cylFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            "Cylinder\n{\n\tlife 1000\n\tsize\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1\n\t\t]\n\t\tscale 5\n\t}\n"
            "\tlength\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1\n\t\t]\n\t\tscale 100\n\t}\n\tshaders\n\t[\n\t\tgfx_x\n\t]\n}\n"));
        iw2::game::FxSystem cs;
        cs.viewValid = true;
        cs.viewOrigin = {0, 0, 0};
        cs.play(cylFx, {0, 0, 0}, {0, 0, 1}, 0);
        const auto sp = cs.sprites(100);
        CHECK(sp.size() == 1);
        if (sp.size() == 1) {
            CHECK(sp[0].cylinder && sp[0].widthA == 5.0f && sp[0].widthB == 5.0f);
            CHECK(std::fabs(sp[0].beamB[2] - 100.0f) < 1e-4f);
            CHECK(sp[0].segments == 30); // round((1 - 50 / 1024) * 32) = round(30.44)
        }
        // A wider view scales the distance up (lodScale = tan(fovX / 2) / tan(40 deg), docs/spec/render-hints.md "Model LOD"):
        // viewScale 10 turns the 50 units into 500, round((1 - 500 / 1024) * 32) = round(16.375) = 16.
        iw2::game::FxSystem wide;
        wide.viewValid = true;
        wide.viewOrigin = {0, 0, 0};
        wide.viewLodScale = 10.0f;
        wide.play(cylFx, {0, 0, 0}, {0, 0, 1}, 0);
        const auto ws = wide.sprites(100);
        CHECK(ws.size() == 1 && ws[0].segments == 16);
    }

    // Particle angle (0x48ce70 start from `rotation`, 0x481b90 += frame ms * rotationDelta * 0.01) and half height = size2.
    {
        auto rotFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            "Particle\n{\n\tlife 1000\n\trotation 30\n\tnonUniformScale 1\n"
            "\trotationDelta\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1\n\t\t]\n\t\tscale 10\n\t}\n"
            "\tsize2\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 3\n\t\t]\n\t}\n}\n"));
        iw2::game::FxSystem rs;
        rs.play(rotFx, {0, 0, 0}, {1, 0, 0}, 0);
        const auto sp = rs.sprites(500);
        CHECK(sp.size() == 1);
        if (sp.size() == 1) CHECK(std::fabs(sp[0].rotation - 80.0f) < 1e-3f && sp[0].size2 == 3.0f);
    }

    // Flag tables (0x56d528): spawnFlags rows 24..36 also set element bits; a name outside the key's rows fails the effect.
    {
        const auto ff = iw2::assets::parseEfx("Particle\n{\n\tspawnFlags absoluteAccel evenDistribution\n}\n");
        CHECK(ff.elements.at(0).flagBits() == 0x400000u && ff.elements.at(0).spawnFlagBits() == 0x200u);
        bool threw = false;
        try { iw2::assets::parseEfx("Particle\n{\n\tspawnFlags rgbComponentInterpolation\n}\n"); } catch (const std::exception&) { threw = true; }
        CHECK(threw);
        threw = false;
        try { iw2::assets::parseEfx("Particle\n{\n\tflags absoluteAccel\n}\n"); } catch (const std::exception&) { threw = true; }
        CHECK(threw);
    }

    // blocksSight particles become sight blockers: radius² from the size, visibility 1 − alpha byte / 255 with
    // useAlpha (alpha · 255 truncated) and 0 without it (0x481a40, 0x480970).
    const char* smoke =
        "Particle\n{\n\tname a\n\tflags blocksSight useAlpha\n\tlife 1000\n"
        "\talpha\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 0.5\n\t\t]\n\t}\n"
        "\tsize\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 3\n\t\t]\n\t}\n}\n"
        "Particle\n{\n\tname b\n\tflags blocksSight\n\tlife 1000\n}\n"
        "Particle\n{\n\tname c\n\tlife 1000\n}\n";
    auto smokeFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(smoke));
    iw2::game::FxSystem sys;
    sys.play(smokeFx, {10, 20, 30}, {1, 0, 0}, 0);
    sys.sprites(500);
    const auto& blockers = sys.sightBlockers();
    CHECK(blockers.size() == 2);
    if (blockers.size() == 2) {
        CHECK(blockers[0].origin[0] == 10 && blockers[0].origin[2] == 30);
        CHECK(blockers[0].radiusSq == 9);
        CHECK(std::fabs(blockers[0].visibility - (1.0f - 127.0f / 255.0f)) < 1e-6f);
        CHECK(std::fabs(blockers[1].visibility) < 1e-6f);
    }
    sys.sprites(2000);
    CHECK(sys.sightBlockers().empty());
    // Bolted effect (0x4853f0 attachment, 0x485bf0): a relative element follows the tag, a non-relative one stays; an
    // invalid attachment plays nothing.
    const char* bolted =
        "Particle\n{\n\tname rel\n\tflags relative blocksSight\n\tlife 1000\n\tsize\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 3\n\t\t]\n\t}\n}\n"
        "Particle\n{\n\tname abs\n\tflags blocksSight\n\tlife 1000\n\tsize\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 3\n\t\t]\n\t}\n}\n";
    auto boltedFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(bolted));
    iw2::game::FxSystem sys2;
    float tagX = 100;
    bool valid = true;
    auto bolt = std::make_shared<iw2::game::FxBolt>([&](iw2::game::FxTag& o) {
        o.origin = {tagX, 0, 0};
        return valid;
    });
    sys2.playBolted(boltedFx, bolt, iw2::game::FxAxes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}, 0);
    tagX = 150;
    sys2.sprites(100);
    const auto& b2 = sys2.sightBlockers();
    CHECK(b2.size() == 2);
    if (b2.size() == 2) {
        CHECK(std::fabs(b2[0].origin[0] - 150) < 1e-3f); // relative: moved with the tag
        CHECK(std::fabs(b2[1].origin[0] - 100) < 1e-3f); // not relative: stays
    }
    valid = false;
    iw2::game::FxSystem sys3;
    sys3.playBolted(boltedFx, bolt, iw2::game::FxAxes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}, 0);
    sys3.sprites(100);
    CHECK(sys3.count() == 0);
    // Tag rotation (0x48c290 end -> tag space, 0x47fcd0 / 0x4404f0 back through the current tag): a relative particle spawned
    // 10 units along the tag's forward follows the tag when it turns 90 degrees about z.
    {
        const char* relOff = "Particle\n{\n\tflags relative blocksSight\n\tlife 1000\n\torigin 10 0 0 10 0 0\n}\n";
        auto relFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(relOff));
        iw2::game::FxTag tag;
        tag.origin = {0, 0, 0};
        tag.hasAxes = true;
        auto rb = std::make_shared<iw2::game::FxBolt>([&](iw2::game::FxTag& o) { o = tag; return true; });
        iw2::game::FxSystem sr;
        sr.playBolted(relFx, rb, iw2::game::FxAxes{{{0, 0, 1}, {1, 0, 0}, {0, 1, 0}}}, 0);
        tag.axes = {iw2::game::FVec{0, 1, 0}, iw2::game::FVec{-1, 0, 0}, iw2::game::FVec{0, 0, 1}};
        sr.sprites(100);
        const auto& bl = sr.sightBlockers();
        CHECK(bl.size() == 1);
        if (bl.size() == 1) CHECK(std::fabs(bl[0].origin[0]) < 1e-4f && std::fabs(bl[0].origin[1] - 10.0f) < 1e-4f);
    }

    // Emitter physics step 0x480bd0 / 0x480a70: impactFx plays at the hit point, impactKills ends the element; a slow hit on an
    // upward normal comes to rest at the hit point; emitFx 0x483810 emits every `density` units along the ballistic path.
    {
        const char* vel = "\tvelocityX\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1\n\t\t\t1 1\n\t\t]\n\t\tscale 100\n\t}\n";
        auto killFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            std::string("Emitter\n{\n\tflags usePhysics impactKills impactFx\n\tlife 1000\n\timpactfx\n\t[\n\t\t/fx/hit\n\t]\n") + vel + "}\n"));
        std::vector<std::string> loads;
        iw2::game::FxSystem ks;
        ks.loader = [&](const std::string& n) { loads.push_back(n); return std::shared_ptr<const iw2::assets::EfxEffect>(); };
        ks.trace = [](const iw2::game::FVec&, const iw2::game::FVec&, const iw2::game::FVec&, const iw2::game::FVec&, float& frac,
                      iw2::game::FVec& n) { frac = 0.5f; n = {-1, 0, 0}; return true; };
        ks.play(killFx, {0, 0, 0}, {1, 0, 0}, 0);
        ks.sprites(0);
        ks.sprites(100);
        CHECK(loads.size() == 1 && loads[0] == "fx/hit.efx");
        ks.sprites(150);
        CHECK(ks.count() == 0);

        auto restFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            "Emitter\n{\n\tflags usePhysics\n\tlife 1000\n\tvelocityX\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1\n\t\t\t1 1\n\t\t]\n\t\tscale 3\n\t}\n}\n"));
        iw2::game::FxSystem rs;
        rs.trace = [](const iw2::game::FVec& a, const iw2::game::FVec&, const iw2::game::FVec&, const iw2::game::FVec&, float& frac,
                      iw2::game::FVec& n) { if (a[0] > 0.1f) return false; frac = 0.5f; n = {0, 0, 1}; return true; };
        rs.play(restFx, {0, 0, 0}, {1, 0, 0}, 0);
        rs.sprites(0);
        rs.sprites(100); // 3 · 0.1 = 0.3 units, hit at half: rest at 0.15 (speed² 9 < 16)
        rs.sprites(300);
        CHECK(rs.count() == 1);

        auto emitFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            std::string("Emitter\n{\n\tflags emitFx\n\tlife 1000\n\tdensity 10\n\temitfx\n\t[\n\t\tfx/trail\n\t]\n") + vel + "}\n"));
        std::vector<std::string> emits;
        iw2::game::FxSystem es;
        es.loader = [&](const std::string& n) { emits.push_back(n); return std::shared_ptr<const iw2::assets::EfxEffect>(); };
        es.play(emitFx, {0, 0, 0}, {1, 0, 0}, 0);
        es.sprites(0);
        es.sprites(100); // 12 ms steps: |V · ka| = 100 · 0.108 >= 10 at k = 108, backed off to k = 100
        CHECK(emits.size() == 1);
        es.sprites(200);
        CHECK(emits.size() == 2 && emits[1] == "fx/trail.efx");
        // `variance`: the next distance is (2 · rand() / 32768 − 1) · variance + density with the CRT rand() range 0..32767
        // (0x553d5d), so with density 10, variance 5 every gap is 5..15 units: 100 units of travel give 6..20 emissions.
        auto varFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            std::string("Emitter\n{\n\tflags emitFx\n\tlife 1000\n\tdensity 10\n\tvariance 5\n\temitfx\n\t[\n\t\tfx/trail\n\t]\n") + vel + "}\n"));
        emits.clear();
        iw2::game::FxSystem vs;
        vs.loader = es.loader;
        vs.play(varFx, {0, 0, 0}, {1, 0, 0}, 0);
        for (int t = 0; t <= 1000; t += 50) vs.sprites(t);
        CHECK(emits.size() >= 6 && emits.size() <= 20);
    }
    // Bug 12: a relative Tail (view muzzle flash) whose tag turns keeps pointing along the tag (both ends through the bolt).
    {
        const char* tailTxt = "Tail\n{\n\tflags relative\n\tlife 1000\n\torigin 29 0 0\n"
                              "\tvelocityX\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1\n\t\t]\n\t\tscale 100\n\t}\n"
                              "\tlength\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1\n\t\t]\n\t\tscale 20\n\t}\n\tshaders\n\t[\n\t\tgfx_x\n\t]\n}\n";
        auto tailFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(tailTxt));
        iw2::game::FxTag tag;
        tag.hasAxes = true;
        auto tb = std::make_shared<iw2::game::FxBolt>([&](iw2::game::FxTag& o) { o = tag; return true; });
        iw2::game::FxSystem st;
        st.viewValid = true;
        st.viewOrigin = {0, 0, 50};
        st.playBolted(tailFx, tb, iw2::game::FxAxes{}, 0);
        st.sprites(50);
        tag.axes = {iw2::game::FVec{0, 1, 0}, iw2::game::FVec{-1, 0, 0}, iw2::game::FVec{0, 0, 1}}; // turned 90 degrees
        const auto sp = st.sprites(100);
        CHECK(sp.size() == 1);
        if (sp.size() == 1) {
            const float dx = sp[0].beamB[0] - sp[0].beamA[0], dy = sp[0].beamB[1] - sp[0].beamA[1];
            CHECK(std::fabs(dx) < 1e-3f && dy < -19.0f); // B behind A along the turned forward (+y)
            CHECK(std::fabs(sp[0].beamA[0]) < 1e-3f && sp[0].beamA[1] > 29.0f);
        }
    }
    // Per-component velocity scales (0x4804c0 records +0x1c4 / +0x1d0, read by 0x480e80): each component uses its own scale,
    // drawn per instance from its `scale` range.
    {
        auto velFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            "Particle\n{\n\tlife 1000\n"
            "\tvelocityX\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1\n\t\t\t1 1\n\t\t]\n\t\tscale 50 150\n\t}\n"
            "\tvelocityY\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1\n\t\t\t1 1\n\t\t]\n\t\tscale 20\n\t}\n"
            "\tshaders\n\t[\n\t\tgfx_x\n\t]\n}\n"));
        iw2::game::FxSystem vs2;
        vs2.play(velFx, {0, 0, 0}, {1, 0, 0}, 0);
        vs2.sprites(0);
        const auto sp = vs2.sprites(100);
        CHECK(sp.size() == 1);
        if (sp.size() == 1) {
            // the effect axes from forward (1, 0, 0): x along row 0, y along row 1
            const float along = sp[0].position[0], side = std::sqrt(sp[0].position[1] * sp[0].position[1] + sp[0].position[2] * sp[0].position[2]);
            CHECK(along > 5.0f && along < 15.0f);
            CHECK(std::fabs(side - 2.0f) < 1e-3f);
        }
    }
    // deathFx 0x200 (death slot 0x4801d0): played when the element's life ends (impactKills 0x400 cleared first) or its update
    // fails, but not after an impactKills hit.
    {
        std::vector<std::string> loads;
        auto child = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx("Particle\n{\n\tlife 1000\n}\n"));
        auto loader = [&](const std::string& n) { loads.push_back(n); return std::shared_ptr<const iw2::assets::EfxEffect>(child); };
        auto deathFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            "Emitter\n{\n\tflags deathFx impactKills\n\tlife 100\n\tdeathfx\n\t[\n\t\tfx/misc/flare\n\t]\n}\n"));
        iw2::game::FxSystem ds;
        ds.loader = loader;
        ds.play(deathFx, {5, 6, 7}, {1, 0, 0}, 0);
        ds.sprites(50);
        CHECK(loads.empty());
        ds.sprites(100); // expired: impactKills is cleared, the death effect plays at the element position
        CHECK(loads.size() == 1 && loads[0] == "fx/misc/flare.efx");
        CHECK(ds.count() == 1); // the child particle

        auto killFx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            "Emitter\n{\n\tflags deathFx usePhysics impactKills\n\tlife 1000\n\tdeathfx\n\t[\n\t\tfx/misc/flare\n\t]\n"
            "\tvelocityX\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 1\n\t\t\t1 1\n\t\t]\n\t\tscale 3\n\t}\n}\n"));
        loads.clear();
        iw2::game::FxSystem ks2;
        ks2.loader = loader;
        ks2.trace = [](const iw2::game::FVec&, const iw2::game::FVec&, const iw2::game::FVec&, const iw2::game::FVec&, float& frac,
                       iw2::game::FVec& n) { frac = 0.5f; n = {0, 0, 1}; return true; };
        ks2.play(killFx, {0, 0, 0}, {1, 0, 0}, 0);
        ks2.sprites(0);
        ks2.sprites(100); // the impactKills hit ends the element: no death effect
        ks2.sprites(200);
        CHECK(loads.empty() && ks2.count() == 0);
    }
    // A level change drops the effects bolted to the old world: clear() empties every particle and queue, and the bolt
    // (which points into the old world) is never called again.
    {
        iw2::game::FxSystem sc;
        bool worldAlive = true;
        int calls = 0;
        auto cb = std::make_shared<iw2::game::FxBolt>([&](iw2::game::FxTag& o) {
            ++calls;
            if (!worldAlive) { std::cerr << "bolt called after the world was freed\n"; ++failures; return false; }
            o.origin = {1, 2, 3};
            return true;
        });
        sc.playBolted(boltedFx, cb, iw2::game::FxAxes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}, 0);
        sc.sprites(50);
        CHECK(sc.count() == 2 && calls > 0);
        sc.clear();
        worldAlive = false; // the old world is gone
        CHECK(sc.count() == 0);
        sc.sprites(100);
        sc.sprites(200);
        CHECK(sc.count() == 0 && sc.sightBlockers().empty());
        valid = true;
        worldAlive = true; // the cleared system works again with a bolt of the new world
        sc.playBolted(boltedFx, cb, iw2::game::FxAxes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}, 300);
        CHECK(sc.count() == 2);
    }
    // Emitter spawn angles (0x421b30): the roll output of the axes conversion is always 0, so the model roll is only the
    // z draw of `angle`, even when the effect axes are rolled (a bolted play with a 45°-turned tag basis).
    {
        auto efx = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            "Emitter\n{\n\tflags useModel\n\tlife 1000\n\tangle 10 20 30 10 20 30\n\tmodels\n\t[\n\t\tdebris\n\t]\n}\n"));
        iw2::game::FxSystem es;
        const float s = std::sqrt(0.5f);
        iw2::game::FxAxes ax{{{1, 0, 0}, {0, -s, s}, {0, -s, -s}}}; // row1 / row2 turned 45° about row0
        iw2::game::FxBolt bolt = [ax](iw2::game::FxTag& t) { t.origin = {0, 0, 0}; t.axes = ax; t.hasAxes = true; return true; };
        es.playBolted(efx, std::make_shared<iw2::game::FxBolt>(bolt), ax, 0);
        es.sprites(500);
        const auto& ms = es.models();
        CHECK(ms.size() == 1);
        if (ms.size() == 1) {
            CHECK(std::fabs(ms[0].angles[0] - 10.0f) < 1e-3f);  // pitch 0 (forward = x) + the x draw
            CHECK(std::fabs(ms[0].angles[1] - 20.0f) < 1e-3f);  // yaw 0 + the y draw
            CHECK(std::fabs(ms[0].angles[2] - 30.0f) < 1e-3f);  // 30 from `angle` alone: no roll from the rolled basis
        }
    }

    // The spawnRange / cullrange gate scales its ranges by tan(40°) / tan(fovX / 2) (0x486dd0 +0xf4, used by 0x485300): a zoomed
    // view (a sniper scope) lengthens them, so an explosion far away is still spawned; a wider view shortens them. The
    // renderer-LOD factor is the opposite ratio.
    {
        auto gated = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(
            "Particle\n{\n\tlife 1000\n\tspawnRange 0 1000\n\tshaders\n\t[\n\t\tgfx_a\n\t]\n}\n"));
        auto spawnedAt = [&](float fovX, float dist) {
            iw2::game::FxSystem g;
            g.viewValid = true;
            g.viewOrigin = {0, 0, 0};
            g.setViewFov(fovX);
            g.play(gated, {dist, 0, 0}, {0, 0, 1}, 0);
            return g.count() == 1;
        };
        iw2::game::FxSystem f;
        f.setViewFov(80.0f);
        CHECK(f.viewScale == 1.0f && f.viewLodScale == 1.0f);
        f.setViewFov(20.0f);
        CHECK(std::fabs(f.viewScale - std::tan(0.6981317f) / std::tan(0.17453293f)) < 1e-4f);
        CHECK(std::fabs(f.viewLodScale * f.viewScale - 1.0f) < 1e-4f);
        CHECK(spawnedAt(80.0f, 900.0f) && !spawnedAt(80.0f, 1100.0f));
        CHECK(spawnedAt(20.0f, 3000.0f) && !spawnedAt(20.0f, 5000.0f)); // scoped: range 1000 -> about 4760
        CHECK(!spawnedAt(120.0f, 600.0f) && spawnedAt(120.0f, 400.0f)); // wide: range about 484
    }

    if (failures) return 1;
    std::cout << "efx tests passed\n";
    return 0;
}
