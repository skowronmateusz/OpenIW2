// Tests for the camera impulses: landing dip and damage kick (CG_OffsetFirstPersonView 0x4ae290).

#include "game/viewweapon.h"

#include <cmath>
#include <iostream>
#include <string>
#include <vector>

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)
using namespace iw2::game;
bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }
} // namespace

int main() {
    // The intermission view (pm_type 5) gets no kick, bob or shake; every other type keeps the offsets.
    CHECK(!viewOffsetsApply(5));
    for (int t : {0, 1, 2, 3, 4, 6, 7}) CHECK(viewOffsetsApply(t));
    CHECK(ViewImpulses::landDip(12.0f) == 0 && ViewImpulses::landDip(5) == 0);
    CHECK(ViewImpulses::landDip(38.0f) == 8);   // ((26/26) + 1) * 4
    CHECK(ViewImpulses::landDip(500.0f) == 24); // capped
    CHECK(ViewImpulses::dipFromDamage(100) == 24 && ViewImpulses::dipFromDamage(1) == 24);

    ViewImpulses v;
    v.reset();
    CHECK(v.landOffset(1000) == 0); // no landing
    v.land(38.0f, 0, 1000);
    CHECK(near(v.landOffset(1000), 0.0f));
    CHECK(near(v.landOffset(1075), -4.0f));   // half way in
    CHECK(near(v.landOffset(1150), -8.0f));   // deepest
    CHECK(near(v.landOffset(1300), -4.0f));   // half way out
    CHECK(near(v.landOffset(1450), 0.0f) && v.landOffset(2000) == 0);

    // World damage: pitch back by max(count * 0.6, 5).
    ViewImpulses d;
    const V3 f{1, 0, 0}, l{0, 1, 0};
    CHECK(d.damageKick(100, 0, false)[0] == 0);
    d.damage(255, 255, 50, f, l, 100);
    CHECK(near(d.damageKick(200, 0, false)[0], -30.0f) && near(d.damageKick(200, 0, false)[1], 0.0f)); // 100 ms: full
    CHECK(near(d.damageKick(100, 0, false)[0], 0.0f));
    CHECK(near(d.damageKick(400, 0, false)[0], -7.5f)); // 1 - x(2 - x), x = (300 - 100) / 400
    CHECK(d.damageKick(700, 0, false)[0] == 0);
    CHECK(near(d.damageKick(200, 1.0f, false)[0], -15.0f)); // aiming halves it
    { // The same damage on the gun (0x4b64dc): at aim 0 scale 0.5, rise 50 ms, fall 200 ms.
        CHECK(near(d.gunDamageKick(150, 0, false)[0], -30.0f * 0.5f * 0.5f));
        CHECK(near(d.gunDamageKick(100, 0, false)[0], 0.0f));
        CHECK(near(d.gunDamageKick(250, 0, false)[0], -30.0f * 0.5f * 0.5f * (1.0f - 0.5f * 1.5f))); // x = 0.5
        CHECK(d.gunDamageKick(350, 0, false)[0] == 0);
        CHECK(near(d.gunDamageKick(200, 1.0f, false)[0], -15.0f));         // aim 1: scale 1, rise 100 ms, full kick
        CHECK(near(d.gunDamageKick(200, 1.0f, true)[0], -15.0f * 0.25f));  // with an overlay reticle: amplitude * 0.25
        ViewImpulses none;
        CHECK(none.gunDamageKick(500, 0, false)[0] == 0);
        ViewImpulses roll;
        roll.damage(64, 0, 10, f, l, 1); // a shot along +y: the kick direction is the view's left
        const V3 k = roll.gunDamageKick(101, 1.0f, false);
        CHECK(k[2] == 0 ? false : near(k[1], -2.0f * k[2]));
    }
    // A hit from the front-left of a view looking along +x: byte yaw 0 = the shot travels along +x, so the kick direction
    // v = -(1, 0, 0) is behind the view: pitch kick = -(f . v) * kick = +kick.
    ViewImpulses e;
    e.damage(0, 0, 10, f, l, 0 + 1);
    CHECK(near(e.damageKick(101, 0, false)[0], 6.0f));
    { // The red flash (0x4bdbe0, docs/spec/ui.md "Damage feedback"): 500 ms, |remaining * pitch kick * 0.002| capped at 5, times 0.14.
        ViewImpulses fl;
        CHECK(fl.damageFlashAlpha(0) == 0 && fl.damageFlashAlpha(1000) == 0); // no damage yet
        // A light fall in multiplayer: count 20 * 0.2 = 4, raised to the minimum kick 5. Alpha 0.7 at once, linear to 0.
        fl.damage(255, 255, 20, f, l, 1000, ViewImpulses::kMpKickScale);
        CHECK(near(fl.damageKick(1100, 0, false)[0], -5.0f));
        CHECK(near(fl.damageFlashAlpha(1000), 0.7f));
        CHECK(near(fl.damageFlashAlpha(1250), 0.35f));
        CHECK(near(fl.damageFlashAlpha(1400), 0.14f));
        CHECK(fl.damageFlashAlpha(1500) == 0 && fl.damageFlashAlpha(3000) == 0);
        // A heavy hit: count 100 * 0.2 = 20. The cap holds 0.7 until remaining * 20 / 500 < 5 (the last 125 ms).
        fl.damage(255, 255, 100, f, l, 2000, ViewImpulses::kMpKickScale);
        CHECK(near(fl.damageKick(2100, 0, false)[0], -20.0f));
        CHECK(near(fl.damageFlashAlpha(2000), 0.7f) && near(fl.damageFlashAlpha(2375), 0.7f));
        CHECK(near(fl.damageFlashAlpha(2450), 0.7f * 0.4f));
        // The same count in single player kicks three times as far (cg_viewKickScale 0.6).
        ViewImpulses sp;
        sp.damage(255, 255, 100, f, l, 2000);
        CHECK(near(sp.damageKick(2100, 0, false)[0], -60.0f));
        // Only the pitch kick counts: a shot from the side (roll kick only) gives no flash, one from the front the full one.
        ViewImpulses side;
        side.damage(64, 0, 50, f, l, 1000, ViewImpulses::kMpKickScale); // the shot travels along +y, the view looks along +x
        CHECK(std::fabs(side.damageKick(1100, 0, false)[1]) > 9.0f);
        CHECK(side.damageFlashAlpha(1000) < 0.01f);
        ViewImpulses front;
        front.damage(128, 0, 50, f, l, 1000, ViewImpulses::kMpKickScale); // travels along -x: from the front
        CHECK(near(front.damageFlashAlpha(1000), 0.7f));
        // The multiplayer respawn reset: kicks cleared, so the running flash and kick end.
        front.clearDamage();
        CHECK(front.damageFlashAlpha(1000) == 0 && front.damageKick(1100, 0, false)[0] == 0);
    }
    { // The landing dip on the gun (0x4b6397): a quarter of the eye's.
        ViewImpulses g;
        g.land(100.0f, 0, 1000);
        CHECK(near(g.gunLandOffset(1075), g.landOffset(1075) * 0.25f));
        CHECK(g.gunLandOffset(1075) < 0);
    }
    // Shell-shock envelope of the gun sway (0x4b4e01).
    CHECK(shellShockRatio(0, 1000) == 0 && shellShockRatio(-5, 1000) == 0);
    CHECK(shellShockRatio(2000, 1000) == 1.0f && near(shellShockRatio(500, 1000), 0.5f));
    CHECK(near(shellShockRatio(250, 1000), 0.15625f)); // r*r*(3 - 2r) at r = .25
    // Aim layers cross-fade linearly over 0.5 s (0x4b25e0 / 0x478f10).
    AimBlend ab;
    for (int i = 0; i < 40; ++i) ab.update(false, 0.0125f);
    CHECK(near(ab.down(), 1.0f) && ab.up() == 0);
    for (int i = 0; i < 20; ++i) ab.update(true, 0.0125f); // 0.25 s
    CHECK(std::fabs(ab.up() - 0.5f) < 0.02f && std::fabs(ab.down() - 0.5f) < 0.02f);
    for (int i = 0; i < 20; ++i) ab.update(true, 0.0125f);
    CHECK(near(ab.up(), 1.0f) && ab.down() == 0);
    {
        // Step event 0x8f (0x4bac84 / 0x4addb0): +8 unit step, the offset decays over 100 ms; a second step carries 90% of the rest.
        ViewImpulses st;
        st.step(0x80 + 8, 1000);
        CHECK(near(st.stepOffset(1000), 8.0f * 100 * 0.01f));
        CHECK(near(st.stepOffset(1050), 8.0f * 50 * 0.01f));
        CHECK(st.stepOffset(1100) == 0);
        st.step(0x80 + 30, 2000);
        CHECK(near(st.stepOffset(2000), 24.0f)); // clamped to 24
        st.step(0x80 - 40, 3000);
        CHECK(near(st.stepOffset(3000), -16.0f)); // clamped to -16
    }
    {
        // Hold-breath sounds (0x4b6840): breathin starts the hold, the heartbeat follows once the timer passes the breathin
        // length, release before the hold time gives breathout (once per snd delay), after it the gasp.
        std::vector<std::string> played;
        auto play = [&](const char* a) { played.push_back(a); return 300; };
        BreathSoundParams p;
        BreathSounds b;
        CHECK(!b.update(true, 100, p, play));
        CHECK(played.size() == 1 && played[0] == "weap_sniper_breathin");
        CHECK(near(b.volumeBlend(), 0.2f)); // DiffTrack(1, 0, 2, 0.1)
        b.update(true, 100, p, play);       // timer 100
        b.update(true, 100, p, play);       // timer 200
        b.update(true, 100, p, play);       // timer 300 (not > 300)
        CHECK(played.size() == 1);
        CHECK(b.update(true, 100, p, play)); // timer 400 > 300: heartbeat
        CHECK(played.back() == "weap_sniper_heartbeat");
        played.clear();
        CHECK(!b.update(false, 100, p, play)); // released at 500 ms, delay 1000 - 500 > 0: no breathout
        CHECK(played.empty() && b.volumeBlend() == 0);
        BreathSounds g;
        g.update(true, 16, p, play);
        for (int i = 0; i < 300; ++i) g.update(true, 16, p, play);
        played.clear();
        g.update(false, 16, p, play); // over 4500 ms: gasp
        CHECK(played.size() == 1 && played[0] == "weap_sniper_breathgasp");
        BreathSounds o;
        o.update(true, 16, p, play);
        for (int i = 0; i < 100; ++i) o.update(true, 16, p, play); // 1.6 s: the delay ran out
        played.clear();
        o.update(false, 16, p, play);
        CHECK(played.size() == 1 && played[0] == "weap_sniper_breathout");
        // 0x4ae210: scoped weapons move the bob to the view by adsFrac.
        const V3 v = scopedViewBob({1, 2, -3}, 0.5f, true);
        CHECK(near(v[0], 0.5f) && near(v[1], 1.0f) && near(v[2], -1.5f));
        CHECK(scopedViewBob({1, 2, 3}, 1.0f, false)[0] == 0);
    }
    {
        // The dip, step and kick read the client time 0xf708dc (0x4babdb, 0x4ae62f, 0x4baca5, 0x4addb1, 0x4ba2a7, 0x4ae3ce),
        // which advances every drawn frame: evaluated at clientRenderTimeMs, the dip changes between two 20 Hz server steps.
        ViewImpulses r;
        r.reset();
        r.land(38.0f, 0, clientRenderTimeMs(1000, 0.0f)); // dip 8 at render time 950
        const float a = r.landOffset(clientRenderTimeMs(1050, 0.2f)), b = r.landOffset(clientRenderTimeMs(1050, 0.6f));
        CHECK(near(a, -8.0f * 60.0f / 150.0f) && near(b, -8.0f * 80.0f / 150.0f) && a != b);
        CHECK(r.landOffset(clientRenderTimeMs(1050, 0.6f)) < 0); // a render time after the stamp keeps the dip
    }
    if (failures == 0) std::cout << "viewimpulses tests passed\n";
    return failures ? 1 : 0;
}
