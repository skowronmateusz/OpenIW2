// Tests for player movement (docs/spec/pmove.md). With IW2_MAIN set to the game's main directory the player also
// walks on toujane and is put slightly into the ground.

#include "assets/d3dbsp.h"
#include "fs/vfs.h"
#include "game/pmove.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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

bool near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

} // namespace

int main() {
    using namespace iw2::game;
    {
        // fireSpreadDegrees (0x531c40): hip scales between range min and max, fully aimed between adsSpread and max.
        HipSpread h;
        h.standMin = 2; h.max = 8; h.duckedMin = 1; h.duckedMax = 4; h.proneMin = 0.5f; h.proneMax = 2;
        CHECK(near(fireSpreadDegrees(h, 60, 0, 0, 0.3f), 2.0f, 1e-4f));
        CHECK(near(fireSpreadDegrees(h, 60, 255, 0, 0.3f), 8.0f, 1e-4f));
        CHECK(near(fireSpreadDegrees(h, 40, 255, 0.5f, 0.3f), 4.0f, 1e-4f));
        CHECK(near(fireSpreadDegrees(h, 60, 0, 1.0f, 0.3f), 0.3f, 1e-4f));
        CHECK(near(fireSpreadDegrees(h, 60, 255, 1.0f, 0.3f), 8.0f, 1e-4f));
        { // The shot's own increment leaves the value from before the command untouched: a steady first hip shot uses the minimum.
            PlayerState shotPs;
            shotPs.aimSpread = 0;
            const float beforeCmd = shotPs.aimSpread;
            HipSpread add = h;
            add.fireAdd = 1;
            addFireSpread(shotPs, add, 0);
            CHECK(near(shotPs.aimSpread, 255, 1e-3f));
            CHECK(near(fireSpreadDegrees(h, 60, beforeCmd, 0, 0.3f), 2.0f, 1e-4f));
        }
    }
    {
        // Free fall without a map: the slide move uses the average of the start and end vertical speed (0x54eac0),
        // so the fall distance is exactly g·t²/2.
        CollisionWorld empty;
        PlayerState ps;
        for (int i = 0; i < 20; ++i) playerMove(empty, ps, {}, 0.05f);
        CHECK(near(ps.velocity[2], -800.0f, 0.01f));
        CHECK(near(ps.origin[2], -400.0f, 0.05f));
        CHECK(!ps.onGround);
    }

    {
        // A script-linked player (pm_type 1, PmoveSingle branch 0x50c881) does not move or fall but still runs the aim command
        // (0x4dd020), so aiming down the sights works on a ride (decoytown: playerlinktodelta on the carrier); a held crouch
        // lowers the view height target (0x509d10); the lean is allowed without ground for pm_type 1 (0x50ae01).
        CollisionWorld empty;
        PlayerState ps;
        ps.origin = {100, 200, 300};
        ps.velocity = {50, 0, -400};
        ps.pmType = 1;
        PlayerInput in;
        in.forward = 1.0f;
        in.adsHeld = true;
        in.adsAllowed = true;
        in.leanRight = true;
        for (int i = 0; i < 10; ++i) playerMove(empty, ps, in, 0.05f);
        CHECK(ps.ads);
        CHECK(ps.origin[0] == 100 && ps.origin[1] == 200 && ps.origin[2] == 300);
        CHECK(ps.velocity[0] == 0 && ps.velocity[1] == 0 && ps.velocity[2] == 0);
        CHECK(!ps.onGround);
        CHECK(ps.lean > 0.3f);
        in.adsHeld = false;
        in.leanRight = false;
        playerMove(empty, ps, in, 0.05f);
        CHECK(!ps.ads);
        // not linked: the same input falls
        PlayerState free;
        free.origin = {100, 200, 300};
        for (int i = 0; i < 4; ++i) playerMove(empty, free, in, 0.05f);
        CHECK(free.origin[2] < 300.0f);
    }
    {
        // PM_AddEvent (0x507ba0): event 0 is ignored, the ring keeps the newest 4.
        PlayerState ps;
        addPmEvent(ps, 0);
        CHECK(ps.eventSeq == 0);
        for (int e = 1; e <= 6; ++e) addPmEvent(ps, e);
        CHECK(ps.eventSeq == 6 && ps.events[(6 - 1) & 3] == 6 && ps.events[(6 - 4) & 3] == 3);
    }

    if (const char* main = std::getenv("IW2_MAIN")) {
        iw2::fs::Vfs vfs;
        vfs.mountDirectory(main);
        const auto bytes = vfs.read("maps/toujane.d3dbsp");
        CHECK(bytes.has_value());
        if (!bytes) return 1;
        const iw2::assets::D3dBsp bsp(*bytes);
        const CollisionWorld cw(bsp);
        Vec start{};
        for (const auto& e : bsp.entities())
            if (const std::string* c = e.get("classname"); c && *c == "info_player_start")
                if (const std::string* o = e.get("origin")) std::sscanf(o->c_str(), "%f %f %f", &start[0], &start[1], &start[2]);

        PlayerState ps;
        ps.origin = {start[0], start[1], start[2] + 8};
        for (int i = 0; i < 40; ++i) playerMove(cw, ps, {}, 0.05f);
        CHECK(ps.onGround);
        const Vec floor = ps.origin;

        // Dead ground move (0x508a10): the speed drops by a fixed 20 per PmoveSingle step whatever the step length, so a 1 ms
        // step (slow motion, minimum frame) takes as much as a 50 ms one; a sub-step without deadSpeedStep takes none.
        // The drop is taken before PM_CheckLadderMove (0x50ca83), which leaves a dead player in the air move, so no ground friction
        // follows and only the 20 shows in the speed.
        {
            PlayerInput dead;
            dead.dead = true;
            PlayerState d1 = ps, d2 = ps, d3 = ps;
            d1.velocity = d2.velocity = d3.velocity = {300, 0, 0};
            MoveParams dmp;
            playerMove(cw, d1, dead, 0.001f, dmp);
            playerMove(cw, d2, dead, 0.05f, dmp);
            dmp.deadSpeedStep = false;
            playerMove(cw, d3, dead, 0.001f, dmp);
            const float drop1 = 300.0f - d1.velocity[0], drop2 = 300.0f - d2.velocity[0], drop3 = 300.0f - d3.velocity[0];
            std::cout << "dead drops: 1 ms " << drop1 << ", 50 ms " << drop2 << ", no step " << drop3 << "\n";
            CHECK(drop1 >= 20.0f && drop1 < 20.5f);
            CHECK(drop2 >= 20.0f && drop2 < 20.5f);
            CHECK(drop3 < 2.0f);
        }

        // pm_flags 0x8000 (freezecontrols): PmoveSingle zeroes the velocity first and the command's moves, and the stance logic is skipped
        // (0x509e59), so a crouched player stays crouched with no stance key and a pushed player does not slide.
        {
            PlayerInput fz;
            fz.controlsFrozen = true;
            fz.forward = 1;
            PlayerState f1 = ps;
            f1.velocity = {300, 0, 0};
            playerMove(cw, f1, fz, 0.05f);
            CHECK(std::hypot(f1.origin[0] - ps.origin[0], f1.origin[1] - ps.origin[1]) < 0.5f);
            CHECK(std::fabs(f1.velocity[0]) < 1.0f && std::fabs(f1.velocity[1]) < 1.0f);
            PlayerState f2 = ps;
            PlayerInput crouch;
            crouch.stance = iw2::game::Stance::Crouch;
            for (int i = 0; i < 20; ++i) playerMove(cw, f2, crouch, 0.05f);
            CHECK(f2.stance == iw2::game::Stance::Crouch);
            for (int i = 0; i < 20; ++i) playerMove(cw, f2, fz, 0.05f); // no stance key: a free player would stand up
            CHECK(f2.stance == iw2::game::Stance::Crouch);
            fz.controlsFrozen = false;
            for (int i = 0; i < 20; ++i) playerMove(cw, f2, fz, 0.05f);
            CHECK(f2.stance == iw2::game::Stance::Stand);
        }

        // Two seconds forward at g_speed 190 (friction and acceleration settle within the first frames).
        PlayerInput in;
        in.forward = 1;
        for (int i = 0; i < 120; ++i) playerMove(cw, ps, in, 1.0f / 60.0f);
        const float moved = std::hypot(ps.origin[0] - floor[0], ps.origin[1] - floor[1]);
        std::cout << "walked " << moved << " units in 2 s, " << ps.eventSeq << " footstep events (last " << ps.events[(ps.eventSeq - 1) & 3] << ")\n";
        // Walking on a typed surface adds a run step event 1 + type (2..0x17) at each half bob cycle; the spawn floor of
        // toujane has a surface type.
        CHECK(ps.eventSeq == 0 || (ps.events[(ps.eventSeq - 1) & 3] >= 2 && ps.events[(ps.eventSeq - 1) & 3] <= 0x17));
        CHECK(moved > 330.0f && moved < 380.0f);
        CHECK(ps.onGround);

        // Usercmd bit 0x800 (shell shock, 0x508379): the walk command scale × 0.4.
        {
            PlayerState sh;
            sh.origin = floor;
            for (int i = 0; i < 10; ++i) playerMove(cw, sh, {}, 0.05f);
            const Vec s0 = sh.origin;
            MoveParams slow;
            slow.shellShockSlow = true;
            for (int i = 0; i < 120; ++i) playerMove(cw, sh, in, 1.0f / 60.0f, slow);
            const float m = std::hypot(sh.origin[0] - s0[0], sh.origin[1] - s0[1]);
            std::cout << "shell-shocked walk " << m << " units in 2 s\n";
            CHECK(m > 0.3f * moved && m < 0.45f * moved);
        }
        // One jump gives exactly one landing event (0x5d..0x8a), none while standing afterwards.
        {
            PlayerState jp;
            jp.origin = floor;
            for (int i = 0; i < 30; ++i) playerMove(cw, jp, {}, 1.0f / 60.0f);
            PlayerInput ji;
            ji.jump = true;
            int lands = 0, seq = jp.eventSeq;
            for (int i = 0; i < 240; ++i) {
                playerMove(cw, jp, i < 150 ? ji : PlayerInput{}, 1.0f / 60.0f);
                for (; seq < jp.eventSeq; ++seq) {
                    const int ev = jp.events[seq & 3] & 0xff;
                    if (ev >= 0x5d && ev < 0x8b) ++lands;
                    if (ev) std::cout << "jump test event " << std::hex << ev << std::dec << " at frame " << i << "\n";
                }
            }
            std::cout << "jump: " << lands << " landing events\n";
            CHECK(lands <= 1);
        }
        // Half a unit into the ground: the player must not sink or fall through.
        PlayerState in0;
        in0.origin = {floor[0], floor[1], floor[2] - 0.5f};
        for (int i = 0; i < 60; ++i) playerMove(cw, in0, {}, 1.0f / 60.0f);
        std::cout << "from 0.5 below the floor: z " << in0.origin[2] - floor[2] << " relative to the floor\n";
        CHECK(in0.origin[2] > floor[2] - 1.0f);

        // PM_FoliageSounds (0x50ac30): standing still, the last foliage time is cleared after the reset interval.
        {
            PlayerState fs;
            fs.origin = floor;
            fs.lastFoliageMs = 5;
            for (int i = 0; i < 20; ++i) playerMove(cw, fs, {}, 1.0f / 60.0f); // ~330 ms: still within 500 ms
            CHECK(fs.lastFoliageMs == 5);
            for (int i = 0; i < 20; ++i) playerMove(cw, fs, {}, 1.0f / 60.0f); // ~660 ms
            CHECK(fs.lastFoliageMs == 0);
        }
        // ClientSpawn flag 0x400 lasts pm_time 100 ms.
        {
            PlayerState sp;
            sp.origin = floor;
            markSpawned(sp);
            CHECK(sp.spawnSlide && sp.pmTimeMs == 100); // the single-player spawn only; an MP spawn sets neither (mpbotspawnstate)
            playerMove(cw, sp, {}, 1.0f / 60.0f);
            CHECK(sp.spawnSlide);
            for (int i = 0; i < 8; ++i) playerMove(cw, sp, {}, 1.0f / 60.0f);
            CHECK(!sp.spawnSlide && sp.pmTimeMs == 0);
        }
        // Ladder climb (PM_CheckLadderMove 0x50bd90 + 0x50c070): a sweep of horizontal traces finds a ladder surface (flag 0x8).
        {
            float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
            for (const auto& e : bsp.entities())
                if (const std::string* o = e.get("origin")) {
                    float x = 0, y = 0, z = 0;
                    if (std::sscanf(o->c_str(), "%f %f %f", &x, &y, &z) == 3) lo[0] = std::min(lo[0], x), lo[1] = std::min(lo[1], y), hi[0] = std::max(hi[0], x), hi[1] = std::max(hi[1], y);
                }
            bool found = false;
            for (float x = lo[0]; x < hi[0] && !found; x += 24)
                for (float y = lo[1]; y < hi[1] && !found; y += 24)
                    for (float z = -400; z < 600 && !found; z += 48)
                        for (int d = 0; d < 4 && !found; ++d) {
                            const Vec dir{d == 0 ? 1.f : d == 1 ? -1.f : 0.f, d == 2 ? 1.f : d == 3 ? -1.f : 0.f, 0};
                            const TraceResult t = cw.trace({x, y, z}, {x + dir[0] * 40, y + dir[1] * 40, z}, {0, 0, 0}, {0, 0, 0}, 0xffffffffu, -1);
                            if (t.fraction < 1 && (t.surfaceFlags & 8) && !t.startSolid) {
                                found = true;
                                PlayerState cl;
                                cl.origin = {t.endPos[0] + t.normal[0] * 20, t.endPos[1] + t.normal[1] * 20, t.endPos[2]};
                                PlayerInput ci;
                                ci.forward = 1;
                                ci.yaw = std::atan2(-t.normal[1], -t.normal[0]) * 180.0f / float(M_PI);
                                ci.pitch = -45.0f; // looking up
                                const float z0 = cl.origin[2];
                                for (int i = 0; i < 20; ++i) playerMove(cw, cl, ci, 1.0f / 60.0f);
                                CHECK(cl.onLadder);
                                CHECK(cl.origin[2] > z0 + 20.0f);
                                CHECK(cl.eventSeq > 0); // ladder footsteps (PM_Footsteps ladder branch 0x50a8c5)
                                // Jumping off the ladder gives the ladder jump event 0x5b (checkJump).
                                cl.lastJumpMs = -100000;
                                PlayerInput ji = ci;
                                ji.jump = true;
                                const int seq0 = cl.eventSeq;
                                playerMove(cw, cl, ji, 1.0f / 60.0f);
                                bool ev = false;
                                for (int k = seq0; k < cl.eventSeq; ++k) ev |= (cl.events[k & 3] & 0xff) == 0x5b;
                                CHECK(ev);
                                // The ladder jump (0x541560) pushes the player away from the ladder at jump_ladderPushVel (128),
                                // keeps 0.75 of the jump speed and leaves the ladder without the "just left" flag 0x40000.
                                const Vec n = cl.vLadder;
                                const float hs = std::sqrt(cl.velocity[0] * cl.velocity[0] + cl.velocity[1] * cl.velocity[1]);
                                const float vz0 = 0.75f * std::sqrt(2.0f * 39.0f * 800.0f);
                                std::cout << "ladder jump: v " << cl.velocity[0] << " " << cl.velocity[1] << " " << cl.velocity[2] << "\n";
                                CHECK(!cl.onLadder && !cl.ladderLeft);
                                CHECK(cl.velocity[0] * n[0] + cl.velocity[1] * n[1] > 100.0f); // away from the ladder
                                CHECK(hs > 115.0f && hs < 140.0f);
                                CHECK(cl.velocity[2] > vz0 - 20.0f && cl.velocity[2] < vz0 + 1.0f);
                            }
                        }
            CHECK(found);
        }
    }

    // moscow's basement ladder (script_brushmodel regroup_ladder, submodel *59, contents 0x8010000, ladder surface flag 8): standing on
    // the floor in front of it, forward while looking up must climb. On a ladder the step slide move ignores the ground plane
    // (0x54f2f8), otherwise the stick-to-ground pulled the player back every frame (bug: "cannot climb the ladder").
    if (const char* main = std::getenv("IW2_MAIN")) {
        iw2::fs::Vfs vfs;
        vfs.mountDirectory(main);
        if (const auto bytes = vfs.read("maps/moscow.d3dbsp")) {
            const iw2::assets::D3dBsp bsp(*bytes);
            CollisionWorld cw(bsp);
            EntityClip ladder;
            ladder.id = 1;
            ladder.model = 59;
            ladder.contents = 0x8010000;
            cw.setEntityClips({ladder});
            PlayerState lp;
            lp.origin = {642.0f, 785.0f, -258.0f};
            for (int i = 0; i < 30; ++i) playerMove(cw, lp, {}, 1.0f / 60.0f);
            const float z0 = lp.origin[2];
            PlayerInput li;
            li.forward = 1;
            li.yaw = 270.0f;
            li.pitch = -60.0f;
            for (int i = 0; i < 60; ++i) playerMove(cw, lp, li, 1.0f / 60.0f);
            std::cout << "moscow ladder: rose " << lp.origin[2] - z0 << " (on ladder " << lp.onLadder << ")\n";
            CHECK(lp.onLadder && lp.origin[2] - z0 > 40.0f);
            // Getting off at the top (0x54f409): while climbing upwards the step slide move still steps up, so the push into the
            // ladder carries the player over its top edge onto the floor above (z -115, south of the ladder).
            for (int i = 0; i < 240 && !(lp.onGround && lp.origin[2] > -116.0f); ++i) playerMove(cw, lp, li, 1.0f / 60.0f);
            for (int i = 0; i < 30; ++i) playerMove(cw, lp, li, 1.0f / 60.0f);
            std::cout << "moscow ladder top: " << lp.origin[0] << " " << lp.origin[1] << " " << lp.origin[2] << " ground " << lp.onGround
                      << " ladder " << lp.onLadder << "\n";
            CHECK(lp.onGround && !lp.onLadder && lp.origin[2] > -116.0f && lp.origin[1] < 766.0f);
        }
    }
    {
        // Weapon input: none while dead, spectating (4), in the intermission (5) or following (killcam).
        CHECK(!weaponInputBlocked(false, 0, false));
        CHECK(weaponInputBlocked(true, 0, false));
        CHECK(weaponInputBlocked(false, 4, false));
        CHECK(weaponInputBlocked(false, 5, false));
        CHECK(weaponInputBlocked(false, 0, true));
        // Player-state event handling after a new predicted state (resyncEventSeq).
        CHECK(resyncEventSeq(10, 10) == 10);
        CHECK(resyncEventSeq(20, 10) == 16);  // only the last 4 are in the ring
        CHECK(resyncEventSeq(8, 10) == 10);   // a corrected prediction: nothing is played twice
        CHECK(resyncEventSeq(0, 500) == 0);   // a spawn's fresh state: the next footstep (seq 1) plays at once
        int handled = resyncEventSeq(0, 500);
        CHECK(resyncEventSeq(1, handled) == 0 && 1 > handled);
    }
    {
        // The weapon is put away while mantling, on a ladder (pm_flags 0x20, 0x4de91b) or in a vehicle (0x4de880).
        PlayerState w;
        CHECK(!moveLowersWeapon(w, false));
        CHECK(moveLowersWeapon(w, true));
        w.onLadder = true;
        CHECK(moveLowersWeapon(w, false));
    }
    {
        // Stance speed blend (0x509760 / 0x50aaaf): flat factors, the crouch -> prone lerp (400 ms), the prone -> crouch lerp (400 ms).
        using iw2::game::stanceSpeedFactor;
        CHECK(near(stanceSpeedFactor(60, 1000, -1, false), 1.0f, 1e-6f));
        CHECK(near(stanceSpeedFactor(40, 1000, -1, false), 0.65f, 1e-6f));
        CHECK(near(stanceSpeedFactor(11, 1000, -1, false), 0.15f, 1e-6f));
        CHECK(near(stanceSpeedFactor(11, 1000, 1000, true), 0.15f, 1e-6f));            // f = 0 exactly: the flat prone factor
        CHECK(near(stanceSpeedFactor(11, 1200, 1000, true), 0.40f, 1e-5f));            // f = 0.5
        CHECK(near(stanceSpeedFactor(11, 1500, 1000, true), 0.15f, 1e-6f));            // f clamped to 1
        CHECK(near(stanceSpeedFactor(40, 1000, 1000, false), 0.65f, 1e-6f));           // t = 0: the flat crouch factor
        CHECK(near(stanceSpeedFactor(40, 1200, 1000, false), 0.40f, 1e-5f));           // t = 0.5
        CHECK(near(stanceSpeedFactor(40, 1900, 1000, false), 0.65f, 1e-6f));
        CHECK(near(stanceSpeedFactor(40, 1200, 1000, true), 0.65f, 1e-6f));            // a downward lerp (from standing) does not blend
    }
    {
        // Command-scale factor of pm_type 2 / 3 (0x5080a0 / 0x508140: 0x591f8c = 3, 0x56fcc8 = 6) and the lean gates (0x50adf1..0x50ae37).
        using iw2::game::leanInputAllowed;
        using iw2::game::pmTypeSpeedFactor;
        CHECK(pmTypeSpeedFactor(0) == 1.0f && pmTypeSpeedFactor(1) == 1.0f && pmTypeSpeedFactor(4) == 1.0f);
        CHECK(pmTypeSpeedFactor(2) == 3.0f && pmTypeSpeedFactor(3) == 6.0f);
        // ClientThink's pm_type (0x4e7c05..0x4e7c5a): noclip 2, ufo 3, health > 0 linked 1 / 0, else 4 + linked.
        using iw2::game::pmClientType;
        CHECK(pmClientType(true, true, 100, true) == 2 && pmClientType(false, true, 0, false) == 3);
        CHECK(pmClientType(false, false, 100, false) == 0 && pmClientType(false, false, 100, true) == 1);
        CHECK(pmClientType(false, false, 0, false) == 4 && pmClientType(false, false, -5, true) == 5);
        CHECK(leanInputAllowed(0, false, true, false));
        CHECK(!leanInputAllowed(0, true, true, false));   // pm_flags 0x8000 (freezecontrols / absolute playerlinkto)
        CHECK(!leanInputAllowed(0, false, false, false)); // airborne
        CHECK(leanInputAllowed(1, false, false, false));  // linked: airborne is fine
        CHECK(!leanInputAllowed(4, false, true, false));  // pm_type >= 4
        CHECK(!leanInputAllowed(0, false, true, true));   // eFlags & 0x20300
    }
    {
        // noclip (pm_type 2, 0x508a90) and ufo (3, 0x508c50) on an empty world: the first step from rest accelerates with accel 9 towards
        // g_speed x 3 / x 6 (accelspeed = max(wishspeed, stopspeed) * 0.05 * 9, capped at the missing speed) and moves the origin by
        // velocity * frametime; no gravity, no ground.
        CollisionWorld empty;
        MoveParams mp;
        PlayerInput in;
        in.forward = 1.0f;
        PlayerState a;
        a.pmType = 2;
        playerMove(empty, a, in, 0.05f, mp);
        CHECK(near(a.velocity[0], 570.0f * 0.05f * 9.0f, 1e-2f) && near(a.velocity[1], 0.0f, 1e-3f) && near(a.velocity[2], 0.0f, 1e-3f));
        CHECK(near(a.origin[0], a.velocity[0] * 0.05f, 1e-3f));
        CHECK(a.viewHeightTarget == 60);
        PlayerState b;
        b.pmType = 3;
        playerMove(empty, b, in, 0.05f, mp);
        CHECK(near(b.velocity[0], 1140.0f * 0.05f * 9.0f, 1e-2f));
        // Looking straight down: noclip follows the view (z falls), ufo moves along the flat forward (no vertical speed).
        PlayerInput down = in;
        down.pitch = 90.0f;
        PlayerState c, d;
        c.pmType = 2;
        d.pmType = 3;
        playerMove(empty, c, down, 0.05f, mp);
        playerMove(empty, d, down, 0.05f, mp);
        CHECK(c.velocity[2] < -200.0f && near(c.velocity[0], 0.0f, 1e-2f));
        CHECK(near(d.velocity[2], 0.0f, 1e-3f) && d.velocity[0] > 400.0f);
        // Release the controls: ufo stops dead, noclip only rubs (friction 5.5 x 1.5, control = max(speed, stopspeed)).
        PlayerInput none;
        const float v0 = a.velocity[0];
        PlayerState a2 = a;
        playerMove(empty, a, none, 0.05f, mp);
        playerMove(empty, b, none, 0.05f, mp);
        CHECK(near(b.velocity[0], 0.0f, 1e-6f));
        CHECK(near(a.velocity[0], v0 - std::max(v0, 100.0f) * 5.5f * 1.5f * 0.05f, 1e-2f));
        // A slow drift (< 1 unit/s) stops.
        a2.velocity = {0.5f, 0, 0};
        playerMove(empty, a2, none, 0.05f, mp);
        CHECK(a2.velocity[0] == 0.0f);
        // Up / down are the lean buttons 0x80 / 0x40 (+127 / -127): ufo rises with the right lean and falls with the left one; a
        // gravity-free vertical command is scaled to g_speed x 6 as well.
        PlayerInput upIn;
        upIn.leanRight = true;
        PlayerState e;
        e.pmType = 3;
        playerMove(empty, e, upIn, 0.05f, mp);
        CHECK(near(e.velocity[2], 1140.0f * 0.05f * 9.0f, 1e-2f) && near(e.velocity[0], 0.0f, 1e-3f));
        PlayerInput dnIn;
        dnIn.leanLeft = true;
        PlayerState g;
        g.pmType = 3;
        playerMove(empty, g, dnIn, 0.05f, mp);
        CHECK(near(g.velocity[2], -1140.0f * 0.05f * 9.0f, 1e-2f));
        // Sideways: the right vector at yaw 0 is -y.
        PlayerInput side;
        side.right = 1.0f;
        PlayerState h;
        h.pmType = 2;
        playerMove(empty, h, side, 0.05f, mp);
        CHECK(h.velocity[1] < -200.0f && near(h.velocity[0], 0.0f, 1e-2f));
        // pm_time runs down and clears the landing flags as on the walking path.
        PlayerState k;
        k.pmType = 2;
        k.pmTimeMs = 40;
        k.landTimer = true;
        playerMove(empty, k, none, 0.05f, mp);
        CHECK(k.pmTimeMs == 0 && !k.landTimer);
    }
    {
        // The death slow motion shortens every command's time (Com_Frame msec x scale, 0x42eb70; usercmd time -> Pmove 0x50cc10), and
        // the noclip move (0x508a90) runs per command in that time: the same simulated time as many short steps or a few long ones
        // gives about the same distance, so a frame scale of 0.1 slows noclip by exactly that factor (no separate real-time path).
        CollisionWorld empty;
        MoveParams mp;
        PlayerInput fwd;
        fwd.forward = 1.0f;
        PlayerState slow, normal;
        slow.pmType = normal.pmType = 2;
        for (int i = 0; i < 120; ++i) playerMove(empty, slow, fwd, 0.002f, mp);   // 0.24 s of simulated time in 2 ms commands
        for (int i = 0; i < 12; ++i) playerMove(empty, normal, fwd, 0.02f, mp);   // the same time in 20 ms commands
        const float dSlow = slow.origin[0], dNormal = normal.origin[0];
        std::cout << "noclip 0.24 s: 2 ms steps " << dSlow << ", 20 ms steps " << dNormal << "\n";
        CHECK(dNormal > 10.0f && std::fabs(dSlow - dNormal) < 0.15f * dNormal);
        PlayerState tenth;
        tenth.pmType = 2;
        for (int i = 0; i < 12; ++i) playerMove(empty, tenth, fwd, 0.002f, mp);   // a tenth of the time (frame scale 0.1)
        CHECK(tenth.origin[0] < 0.2f * dNormal);
    }
    {
        // Aim spread (0x4de540): airborne means no ground entity and pm_type != 1, at both the decay and the increase.
        CollisionWorld empty;
        MoveParams mp;
        mp.hipSpread.decayRate = 5;
        PlayerState linked;
        linked.pmType = 1;
        linked.onGround = false;
        linked.aimSpread = 200;
        playerMove(empty, linked, {}, 0.02f, mp);
        CHECK(near(linked.aimSpread, 200 - 5 * 0.02f * 255, 1e-2f)); // the full decay, no airborne increase
        PlayerState air;
        air.onGround = false;
        air.aimSpread = 200;
        playerMove(empty, air, {}, 0.02f, mp);
        CHECK(near(air.aimSpread, 200 + (2.56f - 2.5f) * 0.02f * 255, 1e-2f)); // halved decay, 2 * 1.28 increase
    }
    if (failures) std::cerr << failures << " failures\n";
    return failures ? 1 : 0;
}
