// The MP prone body (docs/spec/mp-pmove.md "Prone body") on an open, flat spot of a stock MP map with added clip pillars: the
// knee-to-foot traces of partly blocked legs, the view turn when the body yaw no longer fits and the 0.98 push back.
// A box entity clip is traced as a vertical capsule (docs/spec/collision.md), so every added solid is a tall, thin box:
// a cylinder of radius = its half width, spanning exactly its z range.
#include "assets/d3dbsp.h"
#include "fs/vfs.h"
#include "game/collision.h"
#include "game/pmove.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

using namespace iw2;
using game::Vec;

static const assets::D3dBsp* gBsp = nullptr;
static Vec gO{}; // the spot: on flat ground, nothing within 80 units at waist height

// A pillar of radius r around (x, y) relative to the spot, from z0 to z1 above the ground.
static game::EntityClip pillar(int id, float x, float y, float r, float z0, float z1) {
    game::EntityClip c;
    c.id = id;
    c.origin = {gO[0] + x, gO[1] + y, gO[2]};
    c.mins = {-r, -r, z0};
    c.maxs = {r, r, z1};
    c.contents = 1;
    return c;
}

static game::CollisionWorld world(std::vector<game::EntityClip> clips) {
    game::CollisionWorld w(*gBsp);
    w.setEntityClips(std::move(clips));
    return w;
}

static bool fits(const game::CollisionWorld& w, float yaw, float length = 66.0f, bool strict = true) {
    return game::proneBodyFits(w, gO, yaw, true, strict, nullptr, length, -1, 15.0f);
}

static std::optional<Vec> findSpot(const game::CollisionWorld& cw) {
    for (const auto& ent : gBsp->entities()) {
        const std::string* cls = ent.get("classname");
        const std::string* org = ent.get("origin");
        if (!cls || !org || cls->rfind("mp_", 0) != 0 || cls->find("spawn") == std::string::npos) continue;
        Vec o{};
        if (std::sscanf(org->c_str(), "%f %f %f", &o[0], &o[1], &o[2]) != 3) continue;
        const game::TraceResult down = cw.trace(o, {o[0], o[1], o[2] - 200}, {-15, -15, 0}, {15, 15, 30}, 0x810011);
        if (down.startSolid || down.fraction == 1.0f || down.normal[2] < 0.99f) continue;
        o = down.endPos;
        bool open = true;
        for (int k = 0; k < 36 && open; ++k) {
            const float r = float(k * 10) * float(M_PI) / 180.0f;
            const Vec dir{std::cos(r), std::sin(r), 0};
            for (float z : {12.0f, 40.0f}) {
                const Vec s{o[0], o[1], o[2] + z};
                if (cw.trace(s, {s[0] + dir[0] * 80, s[1] + dir[1] * 80, s[2]}, {-6, -6, -6}, {6, 6, 6}, 0x810011).fraction < 1.0f)
                    open = false;
            }
            for (float x = 0; x <= 76 && open; x += 8) {
                const Vec p{o[0] + dir[0] * x, o[1] + dir[1] * x, o[2] + 20};
                const game::TraceResult g = cw.trace(p, {p[0], p[1], p[2] - 40}, {0, 0, 0}, {0, 0, 0}, 0x810011);
                open = g.fraction < 1.0f && std::fabs(g.endPos[2] - o[2]) < 1.0f;
            }
        }
        if (open) return o;
    }
    return std::nullopt;
}

static game::PlayerState proneAt(float bodyYaw, float lastView) {
    game::PlayerState ps;
    ps.origin = gO;
    ps.stance = game::Stance::Prone;
    ps.viewHeightTarget = 11;
    ps.viewHeight = 11;
    ps.onGround = true;
    ps.proneYaw = bodyYaw;
    ps.lastViewYaw = lastView;
    return ps;
}

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    std::unique_ptr<assets::D3dBsp> bsp;
    std::optional<std::vector<std::uint8_t>> bspBytes;  // D3dBsp keeps views into these bytes: they must outlive it
    for (const char* map : {"mp_toujane", "mp_carentan", "mp_burgundy", "mp_dawnville", "mp_brecourt", "mp_farmhouse",
                            "mp_leningrad", "mp_railyard", "mp_trainstation", "mp_decoy", "mp_downtown", "mp_matmata",
                            "mp_breakout", "mp_harbor", "mp_rhine"}) {
        bsp.reset();
        bspBytes = vfs.read(std::string("maps/mp/") + map + ".d3dbsp");
        if (!bspBytes) continue;
        bsp = std::make_unique<assets::D3dBsp>(*bspBytes);
        gBsp = bsp.get();
        const game::CollisionWorld cw(*bsp);
        if (const auto spot = findSpot(cw)) {
            gO = *spot;
            std::cout << "spot on " << map << ": " << gO[0] << " " << gO[1] << " " << gO[2] << "\n";
            break;
        }
        bsp.reset();
    }
    CHECK(bsp != nullptr);
    if (!bsp) return 1;
    CHECK(fits(world({}), 0.0f));
    // Knee-to-foot traces (0x514c64..0x514e15). Yaw 0: the legs point to -x. A pillar of radius 10 at x -75.5 stops the
    // ±6 leg box at x -59.5: a reach of 65.5, enough without the raised retry (need 24·0.7 + 48 = 64.8), so the legs count
    // as partly blocked. The extra box from the knee start (x -48, z 24) climbs toward x -57, z 34.4. A thin pillar hanging
    // from z 36 at x -56 stops it, and the retry 18 higher starts inside it: refused.
    {
        const game::EntityClip wall = pillar(1, -75.5f, 0, 10, 0, 100);
        const game::EntityClip overhang = pillar(2, -56, 0, 4, 36, 200);
        CHECK(fits(world({wall}), 0.0f));     // partly blocked legs, the extra trace is clear
        CHECK(!fits(world({wall, overhang}), 0.0f));
        CHECK(fits(world({overhang}), 0.0f)); // clear legs: no extra trace; the leg box passes below the overhang
        CHECK(!fits(world({wall}), 0.0f, 66.0f, false)); // lenient: blocked legs refuse at once
    }
    // The view turn when the body no longer fits (0x5198fb..0x519a8b) and the push back (0x519b26..0x519be3). A pillar right
    // behind the body (yaw 0) leaves no room at the body yaw; the view is 30 degrees to the left. The view turns 1 degree toward
    // the body, the tried body yaw moves on by the remaining 29 degrees to 331, which fits (and so does the turn check, whose
    // body lies at 15): the body takes it. The turn was blocked, so the view goes 0.98 of the way back to the last step's view
    // when that was within a degree and the command lies on the same side.
    {
        const game::CollisionWorld w = world({pillar(1, -45, 0, 4, 0, 100)});
        CHECK(!fits(w, 0.0f, 45.0f));
        CHECK(fits(w, 331.0f, 45.0f));
        auto run = [&](float lastView) {
            game::PlayerState ps = proneAt(0.0f, lastView);
            game::PlayerInput in;
            in.yaw = 30.0f;
            game::playerMove(w, ps, in, 0.001f, game::multiplayerMoveParams());
            std::cout << "prone view turn: last view " << lastView << " -> body " << ps.proneYaw << ", view correction "
                      << ps.viewYawCorrection << ", blocked " << ps.proneBlocked << "\n";
            CHECK(std::fabs(ps.proneYaw - 331.0f) < 0.01f);
            CHECK(ps.proneBlocked);
            CHECK(std::fabs(std::remainder(ps.lastViewYaw - (30.0f + ps.viewYawCorrection), 360.0f)) < 0.01f);
            return ps.viewYawCorrection;
        };
        CHECK(std::fabs(run(10.0f) + 1.0f) < 0.01f);  // last view 19 degrees away: no push back, the view turned by 1
        CHECK(std::fabs(run(30.0f) + 0.02f) < 0.01f); // last view 1 degree away, the command on the same side: 0.98 back
        CHECK(std::fabs(run(28.0f) + 1.0f) < 0.01f);  // within a degree but the command on the other side: no push back
        // Room at the body yaw: nothing turns, nothing is blocked.
        game::PlayerState ps = proneAt(0.0f, 30.0f);
        game::PlayerInput in;
        in.yaw = 30.0f;
        game::playerMove(world({}), ps, in, 0.001f, game::multiplayerMoveParams());
        CHECK(ps.proneYaw == 0.0f && ps.viewYawCorrection == 0.0f && !ps.proneBlocked);
    }
    // Without the body check (single player) the body yaw is never refused and the view is only held within the cap.
    {
        game::PlayerState ps = proneAt(0.0f, 30.0f);
        game::PlayerInput in;
        in.yaw = 30.0f;
        game::playerMove(world({pillar(1, -45, 0, 4, 0, 100)}), ps, in, 0.001f);
        CHECK(ps.proneYaw == 0.0f && ps.viewYawCorrection == 0.0f && !ps.proneBlocked);
    }
    if (failures) return 1;
    std::cout << "pmoveprone: ok\n";
    return 0;
}
