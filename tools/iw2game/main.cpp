#include "fs/gamedir.h"
#include <cctype>
#include <array>
// iw2game: run a level headless (scripts, entities, no rendering).
//
//   iw2game <main-dir> <map> [seconds] [--cvar name=value ...] [--spawn-all] [--move-stats] …
//   iw2game <main-dir> <map> --walk-test     drop the player at the spawn point and walk forward
//   iw2game <main-dir> <map> --fall-test [walks] [seconds]   random player walks (tunnels, falls, solid)
//   iw2game <main-dir> <map> --replay file      re-run moves recorded by iw2view (pmove_replay.bin)
//   iw2game <main-dir> <map> --mantle-test [runs]   mantle from every path node in 16 directions
//   iw2game <main-dir> <map> --spot x,y,z yaw   replay an iw2view `P` view position: walk from it in 72 directions
//   iw2game <main-dir> mp/<map> <gametype> [seconds] [--mp-…]   offline multiplayer (tools/iw2game/mp.cpp)

#include "assets/xanim.h"
#include "audio/sound.h"
#include "game/pmove.h"
#include "game/pmoverecord.h"
#include "game/clientinput.h"
#include "game/playerweapon.h"
#include "game/savestate.h"
#include "game/softlock.h"
#include "game/inventorydiff.h"
#include "game/world.h"
#include "deathseen.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <queue>
#include <limits>
#include <sstream>
#include <cstring>
#include <string>
#include <vector>

int runMultiplayer(int argc, char** argv); // tools/iw2game/mp.cpp

int main(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[2]).rfind("mp/", 0) == 0) {
        try {
            return runMultiplayer(argc, argv);
        } catch (const std::exception& e) {
            std::cerr << "error: " << e.what() << "\n";
            return 1;
        }
    }
    if (argc < 3) {
        std::cerr << "usage: iw2game <main-dir> <map> [seconds] [--cvar name=value ...]\n";
        return 2;
    }
    try {
        iw2::fs::Vfs vfs;
        if (const std::string e = iw2::fs::mainDirError(argv[1]); !e.empty()) {
            std::fprintf(stderr, "iw2game: error: %s\n", e.c_str());
            return 1;
        }
        vfs.mountDirectory(argv[1]);
        if (const char* overlay = std::getenv("IW2_OVERLAY")) vfs.mountDirectory(overlay); // debug: loose test scripts override the game files
        iw2::game::World world(vfs, argv[2]);
        if (argc > 3 && std::string(argv[3]) == "--stubs") { // built-ins called by shipped scripts with no implementation
            for (const auto& n : world.stubbedBuiltins()) std::printf("%s\n", n.c_str());
            return 0;
        }
        if (argc > 3 && std::string(argv[3]) == "--item-test") {
            // Touch pickup of weapon items: items are spawned at the player's origin one after another.
            world.start();
            for (int i = 4; i < argc; ++i) {
                std::string w = argv[i];
                if (const size_t eq = w.find('='); eq != std::string::npos) { // name=N: set the clip first
                    world.debugSetClip(w.substr(0, eq), std::stoi(w.substr(eq + 1)));
                    w.resize(eq);
                    std::cout << w << " clip set to " << world.debugAmmo(w).second << "\n";
                    continue;
                }
                world.debugSpawnItem(w);
                world.frame();
                int left = 0;
                for (const auto& e : world.entities())
                    if (!e->obj->removed && e->classname == "weapon_" + w) ++left;
                const auto a = world.debugAmmo(w);
                std::cout << w << ": stock " << a.first << " clip " << a.second << ", items left " << left << "\n";
            }
            return 0;
        }
        if (argc > 3 && std::string(argv[3]) == "--walk-test") {
            const auto t0 = std::chrono::steady_clock::now();
            iw2::game::CollisionWorld cw(world.bsp());
            std::cout << "collision: " << cw.brushCount() << " brushes (" << cw.triangleCount() << " from triangles), built in "
                      << std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() << " s\n";
            world.start();
            iw2::game::PlayerState ps;
            const auto o = world.player()->obj->get("origin").asVector();
            const auto a = world.player()->obj->get("angles").asVector();
            ps.origin = {o[0], o[1], o[2] + 32};
            iw2::game::PlayerInput in;
            in.yaw = a[1];
            {
                const iw2::game::MoveParams mp;
                auto tr = cw.trace(ps.origin, ps.origin, mp.mins, mp.maxs, iw2::game::Contents::PlayerSolid);
                std::cout << "spawn check: startSolid " << tr.startSolid << " contents 0x" << std::hex << tr.contents << std::dec << "\n";
                auto tr2 = cw.trace(ps.origin, {ps.origin[0], ps.origin[1], ps.origin[2] - 200}, {0,0,0}, {0,0,0}, iw2::game::Contents::PlayerSolid);
                std::cout << "ray down: fraction " << tr2.fraction << " end z " << tr2.endPos[2] << " normal z " << tr2.normal[2] << " startSolid " << tr2.startSolid << "\n";
            }
            for (int f = 0; f < 40; ++f) iw2::game::playerMove(cw, ps, in, 0.05f);
            std::cout << "after drop: z=" << ps.origin[2] << " (spawn z " << o[2] << "), on ground " << ps.onGround << "\n";
            in.forward = 1;
            for (int s = 1; s <= 6; ++s) {
                for (int f = 0; f < 20; ++f) iw2::game::playerMove(cw, ps, in, 0.05f);
                std::cout << "t=" << s << "s pos (" << ps.origin[0] << ", " << ps.origin[1] << ", " << ps.origin[2] << ") on ground " << ps.onGround << "\n";
            }
            return 0;
        }
        if (argc > 4 && std::string(argv[3]) == "--replay") {
            // Each recorded move again from its recorded state with its entity clips: reports moves whose result
            // differs from the recording and the first move after which nothing is under the player.
            const auto moves = iw2::game::MoveRecorder::read(argv[4]);
            iw2::game::CollisionWorld cw(world.bsp());
            std::printf("%zu moves\n", moves.size());
            int diffs = 0;
            bool fell = false;
            for (size_t i = 0; i < moves.size(); ++i) {
                const auto& m = moves[i];
                cw.setEntityClips(m.clips);
                iw2::game::PlayerState ps = m.before;
                iw2::game::playerMove(cw, ps, m.input, m.dt, m.params);
                if (ps.origin != m.after.origin && diffs++ < 5)
                    std::printf("move %zu differs from the recording: (%g %g %g) vs (%g %g %g)\n", i, ps.origin[0], ps.origin[1], ps.origin[2],
                                m.after.origin[0], m.after.origin[1], m.after.origin[2]);
                const auto under = cw.trace(ps.origin, {ps.origin[0], ps.origin[1], ps.origin[2] - 4000}, {0, 0, 0}, {0, 0, 0},
                                            m.params.traceMask, m.params.passEntity);
                if (!fell && under.fraction == 1 && !under.startSolid) {
                    fell = true;
                    std::printf("move %zu: nothing under the player after it\n", i);
                    for (size_t k = i > 12 ? i - 12 : 0; k <= i; ++k) {
                        const auto& q = moves[k];
                        std::printf("  move %zu dt %g fwd %g right %g jump %d stance %d->%d yaw %g onGround %d vel (%g %g %g)\n"
                                    "    from (%a %a %a) = (%g %g %g)\n    to   (%g %g %g)\n",
                                    k, q.dt, q.input.forward, q.input.right, q.input.jump, int(q.before.stance), int(q.input.stance),
                                    q.input.yaw, q.before.onGround, q.before.velocity[0], q.before.velocity[1], q.before.velocity[2],
                                    q.before.origin[0], q.before.origin[1], q.before.origin[2], q.before.origin[0], q.before.origin[1],
                                    q.before.origin[2], q.after.origin[0], q.after.origin[1], q.after.origin[2]);
                    }
                }
            }
            std::printf("replay: %d moves differ, %s\n", diffs, fell ? "fell out" : "stayed in the world");
            return 0;
        }
        if (argc > 5 && std::string(argv[3]) == "--spot") {
            // The view position printed by iw2view (eye = origin + 60 standing). Walks every 5 degrees around the
            // given yaw for a few seconds in each stance, reporting tunnels and falls below the map.
            iw2::game::Vec eye{};
            std::sscanf(argv[4], "%f,%f,%f", &eye[0], &eye[1], &eye[2]);
            const float yaw0 = std::stof(argv[5]);
            float floorZ = 1e9f;
            for (const auto& v : world.bsp().vertices()) floorZ = std::min(floorZ, v.position[2]);
            world.start();
            const iw2::game::CollisionWorld& cw = world.collision();
            iw2::game::MoveParams mp;
            mp.passEntity = world.player()->number;
            const uint32_t mask = mp.traceMask;
            const iw2::game::Vec org{eye[0], eye[1], eye[2] - 60};
            const auto down = cw.trace(eye, {eye[0], eye[1], eye[2] - 4000}, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity);
            std::printf("ray down: fraction %g z %g normal (%g %g %g) startSolid %d contents 0x%x; map floor %g\n", down.fraction,
                        down.endPos[2], down.normal[0], down.normal[1], down.normal[2], down.startSolid, down.contents, floorZ);
            // Drawn triangles under or over the spot (xy inside the triangle), for comparing with collision.
            {
                const auto& bsp = world.bsp();
                float zmax = -1e9f;
                for (const auto& v : bsp.vertices()) zmax = std::max(zmax, v.position[2]);
                std::printf("map vertex z range %g..%g\n", floorZ, zmax);
                for (const auto& so : bsp.soups())
                    for (uint32_t i = 0; i + 2 < so.indexCount; i += 3) {
                        const auto& a = bsp.vertices()[so.firstVertex + bsp.indices()[so.firstIndex + i]].position;
                        const auto& b = bsp.vertices()[so.firstVertex + bsp.indices()[so.firstIndex + i + 1]].position;
                        const auto& c = bsp.vertices()[so.firstVertex + bsp.indices()[so.firstIndex + i + 2]].position;
                        auto side = [&](const auto& p, const auto& q) { return (q[0] - p[0]) * (eye[1] - p[1]) - (q[1] - p[1]) * (eye[0] - p[0]); };
                        const float s0 = side(a, b), s1 = side(b, c), s2 = side(c, a);
                        if (!((s0 >= 0 && s1 >= 0 && s2 >= 0) || (s0 <= 0 && s1 <= 0 && s2 <= 0))) continue;
                        const float den = s0 + s1 + s2;
                        if (std::fabs(den) < 1e-6f) continue;
                        const float z = (s1 * a[2] + s2 * b[2] + s0 * c[2]) / den;
                        std::printf("drawn tri z %g material %s (surf 0x%x contents 0x%x)\n", z, bsp.materials()[so.material].name.c_str(),
                                    bsp.materials()[so.material].surfaceFlags, bsp.materials()[so.material].contentFlags);
                    }
            }
            for (float top : {10400.0f, 10290.0f, 10280.0f}) {
                const auto r = cw.trace({eye[0], eye[1], top}, {eye[0], eye[1], eye[2]}, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity);
                std::printf("ray from z %g down: fraction %g z %g normal z %g startSolid %d\n", top, r.fraction, r.endPos[2], r.normal[2], r.startSolid);
            }
            const auto box = cw.trace(org, org, mp.mins, mp.maxs, mask, mp.passEntity);
            std::printf("standing box at origin: startSolid %d allSolid %d\n", box.startSolid, box.allSolid);
            const int seconds = argc > 6 ? std::stoi(argv[6]) : 4;
            int bad = 0;
            if (std::getenv("SPOT_CLIPS")) {
                for (int f = 0; f < 40; ++f) world.frame();
                for (const auto& c : cw.entityClips()) {
                    const float dx = c.origin[0] - eye[0], dy = c.origin[1] - eye[1];
                    if (dx * dx + dy * dy < 3000.0f * 3000.0f)
                        std::printf("CLIP id %d model %d origin (%g %g %g) mins (%g %g %g) maxs (%g %g %g) contents 0x%x\n", c.id, c.model,
                                    c.origin[0], c.origin[1], c.origin[2], c.mins[0], c.mins[1], c.mins[2], c.maxs[0], c.maxs[1], c.maxs[2], c.contents);
                }
            }
            if (const char* h = std::getenv("SPOT_STAND")) {
                // The player standing still on the topmost surface (0.125 above it) on a fine grid: positions the
                // position test calls all solid, and positions after which nothing is under the player.
                const float r = std::stof(h);
                const float step = std::getenv("SPOT_STEP") ? std::stof(std::getenv("SPOT_STEP")) : 1.0f;
                int solid = 0, lost = 0, total = 0;
                for (float gx = -r; gx <= r; gx += step)
                    for (float gy = -r; gy <= r; gy += step) {
                        const iw2::game::Vec a{eye[0] + gx, eye[1] + gy, eye[2] + 1000}, b{a[0], a[1], eye[2] - 1000};
                        const auto ground = cw.trace(a, b, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity);
                        if (ground.fraction == 1 || ground.normal[2] < 0.7f) continue;
                        iw2::game::PlayerState ps;
                        ps.origin = {a[0], a[1], ground.endPos[2] + 0.125f};
                        ++total;
                        if (cw.trace(ps.origin, ps.origin, mp.mins, mp.maxs, mask, mp.passEntity).allSolid && solid++ < 50)
                            std::printf("ALLSOLID (%g %g %g)\n", ps.origin[0], ps.origin[1], ps.origin[2]);
                        iw2::game::PlayerInput in;
                        for (int f = 0; f < 30; ++f) iw2::game::playerMove(cw, ps, in, 1.0f / 60.0f, mp);
                        const auto under = cw.trace(ps.origin, {ps.origin[0], ps.origin[1], ps.origin[2] - 1500}, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity);
                        if (under.fraction == 1 && !under.startSolid && lost++ < 50)
                            std::printf("LOST from (%g %g %g) to (%g %g %g)\n", a[0], a[1], ground.endPos[2] + 0.125f, ps.origin[0], ps.origin[1], ps.origin[2]);
                    }
                std::printf("%d positions: %d all solid, %d lost\n", total, solid, lost);
                return 0;
            }
            if (const char* h = std::getenv("SPOT_SWEEP")) {
                // Standing capsules swept from 30 units above the surface to 30 below it (straight down and
                // slanted): sweeps that get through report the world surface they crossed.
                const float r = std::stof(h);
                const float step = std::getenv("SPOT_STEP") ? std::stof(std::getenv("SPOT_STEP")) : 1.0f;
                int through = 0, total = 0;
                const float dirs[5][2] = {{0, 0}, {6, 0}, {-6, 0}, {0, 6}, {0, -6}};
                for (float gx = -r; gx <= r; gx += step)
                    for (float gy = -r; gy <= r; gy += step) {
                        const iw2::game::Vec a{eye[0] + gx, eye[1] + gy, eye[2] + 1000}, b{a[0], a[1], eye[2] - 1000};
                        const auto ground = cw.trace(a, b, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity);
                        if (ground.fraction == 1 || ground.normal[2] < 0.7f) continue;
                        for (const auto& dv : dirs) {
                            const iw2::game::Vec s0{a[0] - dv[0], a[1] - dv[1], ground.endPos[2] + 30};
                            const iw2::game::Vec s1{a[0] + dv[0], a[1] + dv[1], ground.endPos[2] - 30};
                            const auto t = cw.trace(s0, s1, mp.mins, mp.maxs, mask, mp.passEntity);
                            ++total;
                            if (t.fraction == 1 && !t.startSolid && through++ < 200)
                                std::printf("THROUGH (%g %g %g) -> (%g %g %g)\n", s0[0], s0[1], s0[2], s1[0], s1[1], s1[2]);
                        }
                    }
                std::printf("%d of %d sweeps got through\n", through, total);
                return 0;
            }
            if (std::getenv("SPOT_DEBUG")) {
                // Capsule traces from the spot's origin: down by 0.25, 1, 9, 50, 400 units and a point ray.
                auto show = [&](const char* what, const iw2::game::TraceResult& t) {
                    std::printf("%s: fraction %g end z %g normal (%g %g %g) startSolid %d allSolid %d material %d\n", what, t.fraction,
                                t.endPos[2], t.normal[0], t.normal[1], t.normal[2], t.startSolid, t.allSolid, t.material);
                };
                show("position", cw.trace(org, org, mp.mins, mp.maxs, mask, mp.passEntity));
                for (float dz : {0.25f, 1.0f, 9.0f, 50.0f, 400.0f}) {
                    char name[64];
                    std::snprintf(name, sizeof name, "down %g", dz);
                    show(name, cw.trace({org[0], org[1], org[2] + 0.25f}, {org[0], org[1], org[2] - dz}, mp.mins, mp.maxs, mask, mp.passEntity));
                }
                show("point down", cw.trace(org, {org[0], org[1], org[2] - 400}, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity));
                show("point up", cw.trace(org, {org[0], org[1], org[2] + 100}, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity));
                for (float yaw : {-180.0f, 0.0f, 90.0f, -90.0f}) {
                    char name[64];
                    std::snprintf(name, sizeof name, "move yaw %g", yaw);
                    const float r = yaw * float(M_PI) / 180.0f;
                    show(name, cw.trace(org, {org[0] + 3 * std::cos(r), org[1] + 3 * std::sin(r), org[2]}, mp.mins, mp.maxs, mask, mp.passEntity));
                }
            }
            if (const char* h = std::getenv("SPOT_HOLES")) {
                // Point rays straight down on a grid: columns with no collision between eye z + 1000 and eye z − 1000.
                const float r = std::stof(h);
                int holes = 0;
                for (float gx = -r; gx <= r; gx += 4)
                    for (float gy = -r; gy <= r; gy += 4) {
                        const iw2::game::Vec a{eye[0] + gx, eye[1] + gy, eye[2] + 1000}, b{a[0], a[1], eye[2] - 1000};
                        const auto t = cw.trace(a, b, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity);
                        if (t.fraction == 1 && !t.startSolid && holes++ < 400) std::printf("HOLE %g %g\n", a[0], a[1]);
                    }
                std::printf("%d holes\n", holes);
                return 0;
            }
            // Starts: the spot itself, then the ground on a grid around it (SPOT_RADIUS, default 1024, step 128).
            std::vector<iw2::game::Vec> starts{org};
            const float radius = std::getenv("SPOT_RADIUS") ? std::stof(std::getenv("SPOT_RADIUS")) : 1024.0f;
            const float gstep = std::getenv("SPOT_STEP") ? std::stof(std::getenv("SPOT_STEP")) : 128.0f;
            const int dstep = std::getenv("SPOT_DSTEP") ? std::stoi(std::getenv("SPOT_DSTEP")) : 9;
            const float degStep = std::getenv("SPOT_DEG") ? std::stof(std::getenv("SPOT_DEG")) : 5.0f;
            const float dt = std::getenv("SPOT_DT") ? std::stof(std::getenv("SPOT_DT")) : 1.0f / 60.0f;
            for (float gx = -radius; gx <= radius; gx += gstep)
                for (float gy = -radius; gy <= radius; gy += gstep) {
                    // SPOT_TOP: start the drop from this z instead (to reach surfaces under another layer).
                    const float top = std::getenv("SPOT_TOP") ? std::stof(std::getenv("SPOT_TOP")) : eye[2] + 2000;
                    const iw2::game::Vec hi{eye[0] + gx, eye[1] + gy, top};
                    const auto g = cw.trace(hi, {hi[0], hi[1], hi[2] - 4000}, mp.mins, mp.maxs, mask, mp.passEntity);
                    if (g.fraction < 1 && !g.startSolid) starts.push_back({g.endPos[0], g.endPos[1], g.endPos[2] + 1});
                }
            std::printf("%zu starts\n", starts.size());
            for (size_t si = 0; si < starts.size(); ++si)
            for (int st = 0; st < 3; ++st)
                for (int d = -36; d < 36; d += si ? dstep : 1) {
                    iw2::game::PlayerState ps;
                    ps.origin = starts[si];
                    iw2::game::PlayerInput in;
                    in.forward = 1;
                    in.yaw = yaw0 + d * degStep;
                    in.stance = iw2::game::Stance(st);
                    // SPOT_RANDOM=1: random stance, strafe, jumps and frame times (1..16 ms) like --fall-test.
                    const bool rnd = std::getenv("SPOT_RANDOM") != nullptr;
                    const bool live = std::getenv("SPOT_LIVE") != nullptr; // run level frames (actors move)
                    std::mt19937 rng(uint32_t(si * 1000 + st * 100 + d + 50));
                    std::uniform_real_distribution<float> u(0, 1);
                    for (int f = 0; f < int(seconds / dt); ++f) {
                        in.jump = (f % 90) == 45 && st == 0;
                        float fdt = dt;
                        if (rnd) {
                            if (f % 40 == 0) {
                                in.right = u(rng) < 0.3f ? (u(rng) < 0.5f ? 1.0f : -1.0f) : 0.0f;
                                in.yaw += (u(rng) - 0.5f) * 60.0f;
                                const float sv = u(rng);
                                in.stance = sv < 0.6f ? iw2::game::Stance::Stand : sv < 0.8f ? iw2::game::Stance::Crouch : iw2::game::Stance::Prone;
                            }
                            in.jump = u(rng) < 0.03f;
                            fdt = (1 + int(u(rng) * 16)) * 0.001f;
                        }
                        const iw2::game::PlayerState before = ps;
                        iw2::game::playerMove(cw, ps, in, fdt, mp);
                        if (live && f % 3 == 0) {
                            world.setPlayerOrigin({ps.origin[0], ps.origin[1], ps.origin[2]}, {0, in.yaw, 0});
                            world.playerPmEvents(ps.eventSeq, ps.events, ps.stance == iw2::game::Stance::Crouch);
                            world.frame();
                        }
                        const iw2::game::Vec c0{before.origin[0], before.origin[1], before.origin[2] + 15};
                        const iw2::game::Vec c1{ps.origin[0], ps.origin[1], ps.origin[2] + 15};
                        const auto ray = cw.trace(c0, c1, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity);
                        const bool tunnel = ray.fraction < 1 && !ray.startSolid;
                        // Nothing under the player for 1500 units: it is below the terrain, like the reported spot.
                        bool voidBelow = false;
                        if (f % 10 == 9) {
                            const auto under = cw.trace(ps.origin, {ps.origin[0], ps.origin[1], ps.origin[2] - 1500}, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity);
                            voidBelow = under.fraction == 1 && !under.startSolid && ps.origin[2] - 1500 > floorZ;
                        }
                        if (tunnel || voidBelow || ps.origin[2] < floorZ - 64) {
                            std::printf("%s start %zu stance %d yaw %g frame %d from (%a %a %a) = (%g %g %g) to (%g %g %g) onGround %d; ray hit "
                                        "fraction %g normal (%g %g %g) material %d\n",
                                        tunnel ? "TUNNEL" : voidBelow ? "VOID" : "FELL", si, st, in.yaw, f, before.origin[0], before.origin[1],
                                        before.origin[2], before.origin[0], before.origin[1], before.origin[2], ps.origin[0], ps.origin[1],
                                        ps.origin[2], before.onGround, ray.fraction, ray.normal[0], ray.normal[1], ray.normal[2], ray.material);
                            ++bad;
                            break;
                        }
                    }
                }
            std::printf("spot test: %d bad walks\n", bad);
            return bad ? 1 : 0;
        }
        if (argc > 3 && std::string(argv[3]) == "--mantle-test") {
            // From every path node in 16 view directions: one standing step with the mantle button. Counts where a
            // mantle is offered (hint) and starts, runs the first `runs` to the end and checks the end position.
            const int runs = argc > 4 ? std::stoi(argv[4]) : 10;
            std::vector<iw2::assets::XAnim> owned;
            owned.reserve(11);
            iw2::game::MantleAnims anims;
            for (int i = 1; i < 11; ++i)
                if (const auto d = vfs.read(std::string("xanim/") + iw2::game::mantleAnimName(i))) {
                    owned.push_back(iw2::assets::parseXAnim(*d));
                    anims.anims[size_t(i)] = &owned.back();
                }
            if (!anims.loaded()) { std::cout << "mantle test: animations missing\n"; return 1; }
            iw2::game::CollisionWorld cw(world.bsp());
            iw2::game::MoveParams mp;
            mp.mantle = &anims;
            int hints = 0, starts = 0, ran = 0, bad = 0;
            for (const auto& e : world.bsp().entities()) {
                const std::string* cls = e.get("classname");
                const std::string* org = e.get("origin");
                iw2::game::Vec v{};
                if (!cls || !org || cls->rfind("node_", 0) != 0 || std::sscanf(org->c_str(), "%f %f %f", &v[0], &v[1], &v[2]) != 3) continue;
                for (int d = 0; d < 16; ++d) {
                    iw2::game::PlayerState ps;
                    ps.origin = {v[0], v[1], v[2] + 1};
                    if (cw.trace(ps.origin, ps.origin, mp.mins, mp.maxs, mp.traceMask).startSolid) break;
                    iw2::game::PlayerInput in;
                    in.yaw = float(d) * 22.5f;
                    iw2::game::playerMove(cw, ps, in, 0.016f, mp); // settle
                    in.jump = true;
                    const iw2::game::Vec from = ps.origin;
                    iw2::game::playerMove(cw, ps, in, 0.016f, mp);
                    if (ps.mantleFlags & 8) ++hints;
                    if (!ps.mantling) continue;
                    ++starts;
                    if (ran >= runs) continue;
                    ++ran;
                    in.jump = false;
                    int ms = 16;
                    iw2::game::Stance stance = ps.stance;
                    for (; ps.mantling && ms < 5000; ms += 16) {
                        if (ps.stanceEvent == 1) in.stance = iw2::game::Stance::Crouch;
                        if (ps.stanceEvent == 0) in.stance = iw2::game::Stance::Stand;
                        iw2::game::playerMove(cw, ps, in, 0.016f, mp);
                        if (std::getenv("MANTLE_TRACE")) std::printf("  t %d (%g %g %g) mantling %d\n", ps.mantleTimeMs, ps.origin[0], ps.origin[1], ps.origin[2], ps.mantling);
                        stance = ps.stance;
                    }
                    const iw2::game::Vec box{mp.maxs[0], mp.maxs[1], stance == iw2::game::Stance::Crouch ? 50.0f : 70.0f};
                    const bool solid = cw.trace(ps.origin, ps.origin, mp.mins, box, mp.traceMask).startSolid;
                    if (solid || ps.mantling) ++bad;
                    std::printf("mantle from (%g %g %g) yaw %g: trans %d flags %u, %d ms, up %g, to (%g %g %g)%s%s\n", from[0], from[1], from[2],
                                in.yaw, ps.mantleTrans, ps.mantleFlags, ms, ps.origin[2] - from[2], ps.origin[0], ps.origin[1], ps.origin[2],
                                solid ? (cw.trace(ps.origin, ps.origin, mp.mins, {15, 15, 50}, mp.traceMask).startSolid ? " IN SOLID (also 50)" : " IN SOLID (70 only)") : "", ps.mantling ? " NOT DONE" : "");
                }
            }
            std::printf("mantle test: %d hints, %d starts, %d run, %d bad\n", hints, starts, ran, bad);
            return bad ? 1 : 0;
        }
        if (argc > 4 && std::string(argv[3]) == "--ladder-test") {
            // Ladder climb check: around x,y,z (e.g. a ladder model's origin) find a surface with flag 0x8 (ladder) in the running
            // level's collision, put the player 20 units in front of it facing it, hold forward looking up for 4 s (pmove).
            world.start();
            for (int f = 0; f < 20; ++f) world.frame();
            iw2::game::Vec c{};
            std::sscanf(argv[4], "%f,%f,%f", &c[0], &c[1], &c[2]);
            // IW2_LADDER_RAISE=targetname: put that entity back at its realOrigin (maps/_utility.gsc triggerOn), e.g. moscow's
            // regroup_ladder, which the level script moves 10000 units down (triggerOff) until the ladder-setup animation ends.
            if (const char* tn = std::getenv("IW2_LADDER_RAISE"))
                for (const auto& e : world.entities())
                    if (e->obj && e->obj->get("targetname").toString() == tn) {
                        const auto ro = e->obj->get("realorigin");
                        e->obj->set("origin", ro.isVector() ? ro : iw2::script::Value(iw2::script::Vec3{0, 0, 0}));
                    }
            for (int f = 0; f < 5; ++f) world.frame();
            const auto& cw = world.collision();
            if (std::getenv("IW2_LADDER_DEBUG"))
                for (const auto& ec : cw.entityClips())
                    if (ec.model == 59 || ec.model == 60)
                        std::printf("clip model %d id %d origin %.0f %.0f %.0f contents 0x%x\n", ec.model, ec.id, ec.origin[0], ec.origin[1], ec.origin[2], ec.contents);
            bool found = false;
            for (int dz = 0; dz <= 96 && !found; dz += 16)
                for (int a = 0; a < 32 && !found; ++a) {
                    const float yaw = float(a) * 3.14159265f / 16.0f;
                    const iw2::game::Vec from{c[0], c[1], c[2] + float(dz)};
                    const auto tr = cw.trace(from, {c[0] + std::cos(yaw) * 64.0f, c[1] + std::sin(yaw) * 64.0f, c[2] + float(dz)}, {0, 0, 0}, {0, 0, 0}, std::getenv("IW2_LADDER_MASK") ? uint32_t(std::strtoul(std::getenv("IW2_LADDER_MASK"), nullptr, 0)) : 0x2810011u, -1);
                    if (std::getenv("IW2_LADDER_DEBUG") && tr.fraction < 1.0f)
                        std::printf("hit dz %d a %d: surf 0x%x contents 0x%x entity %d at %.0f %.0f %.0f\n", dz, a, tr.surfaceFlags, tr.contents, tr.entity,
                                    tr.endPos[0], tr.endPos[1], tr.endPos[2]);
                    if (tr.fraction >= 1.0f || !(tr.surfaceFlags & 8)) continue;
                    found = true;
                    std::printf("ladder surface at %.1f %.1f %.1f normal %.2f %.2f %.2f entity %d contents 0x%x\n", tr.endPos[0], tr.endPos[1],
                                tr.endPos[2], tr.normal[0], tr.normal[1], tr.normal[2], tr.entity, tr.contents);
                    iw2::game::PlayerState ps;
                    ps.origin = {tr.endPos[0] + tr.normal[0] * 20.0f, tr.endPos[1] + tr.normal[1] * 20.0f, c[2] + 1.0f};
                    for (int k = 0; k < 30; ++k) iw2::game::playerMove(cw, ps, {}, 1.0f / 60.0f, {});
                    const float z0 = ps.origin[2];
                    iw2::game::PlayerInput in;
                    in.forward = 1;
                    in.yaw = std::atan2(-tr.normal[1], -tr.normal[0]) * 180.0f / 3.14159265f;
                    in.pitch = -60.0f;
                    iw2::game::MoveParams mp;
                    mp.passEntity = world.player() ? world.player()->number : -1;
                    bool climbed = false;
                    const bool jumpTop = std::getenv("IW2_LADDER_JUMP") != nullptr; // hold jump (the mantle button) from 1.4 s
                    for (int k = 0; k < 240; ++k) {
                        in.jump = jumpTop && k >= 84;
                        iw2::game::playerMove(cw, ps, in, 1.0f / 60.0f, mp);
                        if (std::getenv("IW2_LADDER_DEBUG") && k >= 70 && k < 130 && k % 4 == 0)
                            std::printf("  k %d z %.1f y %.1f onLadder %d mantleFlags %d mantling %d\n", k, ps.origin[2], ps.origin[1], ps.onLadder,
                                        ps.mantleFlags, ps.mantling);
                        climbed = climbed || ps.onLadder;
                        if (k % 30 == 0 || k < 4) std::printf("t=%.2f pos %.1f %.1f %.1f vz=%.1f onLadder=%d onGround=%d\n", k / 60.0f, ps.origin[0], ps.origin[1], ps.origin[2], ps.velocity[2], ps.onLadder, ps.onGround);
                    }
                    {
                        const auto up = cw.trace(ps.origin, {ps.origin[0], ps.origin[1], ps.origin[2] + 64}, {-15, -15, 0}, {15, 15, 70}, 0x2810011u, mp.passEntity);
                        if (std::getenv("IW2_LADDER_SCAN"))
                            for (float yy = 680; yy <= 840; yy += 4)
                                for (float xx = 590; xx <= 700; xx += 4) {
                                    const iw2::game::Vec o{xx, yy, ps.origin[2]};
                                    const auto t0 = cw.trace(o, o, {-15, -15, 0}, {15, 15, 70}, 0x2810011u, mp.passEntity);
                                    if (t0.startSolid) continue;
                                    const auto t1 = cw.trace(o, {xx, yy, o[2] + 120}, {-15, -15, 0}, {15, 15, 70}, 0x2810011u, mp.passEntity);
                                    if (t1.fraction > 0.9f) std::printf("open above at %.0f %.0f (%.2f)\n", xx, yy, t1.fraction);
                                }
                        for (float yy : {700.0f, 720.0f, 740.0f, 750.0f, 770.0f, 790.0f, 810.0f}) {
                            const float top = std::getenv("IW2_LADDER_FLOORZ") ? std::stof(std::getenv("IW2_LADDER_FLOORZ")) : 100.0f;
                            const auto dn = cw.trace({644, yy, top}, {644, yy, -300}, {-15, -15, 0}, {15, 15, 70}, 0x2810011u, mp.passEntity);
                            std::printf("floor at y %.0f: z %.1f (start %d)\n", yy, dn.endPos[2], dn.startSolid);
                        }
                        if (std::getenv("IW2_LADDER_SHAFT")) {
                            const auto up2 = cw.trace({646, 788, -201}, {646, 788, 200}, {-15, -15, 0}, {15, 15, 70}, 0x2810011u, mp.passEntity);
                            std::printf("shaft up from z -201: ends at %.1f\n", up2.endPos[2]);
                            for (float zz = -200; zz <= up2.endPos[2]; zz += 10)
                                for (int a = 0; a < 8; ++a) {
                                    const float ya = a * 3.14159265f / 4.0f;
                                    const auto side = cw.trace({646, 788, zz}, {646 + std::cos(ya) * 60, 788 + std::sin(ya) * 60, zz}, {-15, -15, 0}, {15, 15, 70}, 0x2810011u, mp.passEntity);
                                    if (side.fraction > 0.99f) std::printf("side opening at z %.0f dir %d\n", zz, a);
                                }
                        }
                        std::printf("above: fraction %.2f entity %d contents 0x%x surf 0x%x normal %.2f %.2f %.2f start %d\n", up.fraction, up.entity, up.contents,
                                    up.surfaceFlags, up.normal[0], up.normal[1], up.normal[2], up.startSolid);
                    }
                    std::printf("ladder test: climbed %d, rose %.1f units\n", climbed, ps.origin[2] - z0);
                    return climbed && ps.origin[2] - z0 > 40.0f ? 0 : 1;
                }
            std::printf("ladder test: no ladder surface found near %s\n", argv[4]);
            return 1;
        }
        if (argc > 3 && std::string(argv[3]) == "--fall-test") {
            // Random walks from the spawn point and the path nodes. Reports a walk whose lower capsule sphere centre
            // crosses world geometry (tunnel), that ends up inside solid, or that drops below the map's lowest vertex.
            const int agents = argc > 4 ? std::stoi(argv[4]) : 50;
            const int seconds = argc > 5 ? std::stoi(argv[5]) : 60;
            iw2::game::CollisionWorld ownCw(world.bsp());
            float floorZ = 1e9f;
            for (const auto& v : world.bsp().vertices()) floorZ = std::min(floorZ, v.position[2]);
            world.start();
            // FALL_WORLD=1: trace the running level's collision (entity clips) and run its frames, like iw2view.
            const bool live = std::getenv("FALL_WORLD") != nullptr;
            const iw2::game::CollisionWorld& cw = live ? world.collision() : ownCw;
            const auto o = world.player()->obj->get("origin").asVector();
            std::vector<iw2::game::Vec> starts{{o[0], o[1], o[2]}};
            for (const auto& e : world.bsp().entities()) {
                const std::string* cls = e.get("classname");
                const std::string* org = e.get("origin");
                iw2::game::Vec v{};
                if (cls && org && cls->rfind("node_", 0) == 0 && std::sscanf(org->c_str(), "%f %f %f", &v[0], &v[1], &v[2]) == 3)
                    starts.push_back(v);
            }
            iw2::game::MoveParams mp;
            if (live) mp.passEntity = world.player()->number;
            const uint32_t mask = mp.traceMask;
            int fell = 0, stuck = 0, tunnels = 0;
            auto print = [](const char* what, int a, int f, const iw2::game::Vec& p) {
                std::printf("%s agent %d frame %d at (%a %a %a) = (%g %g %g)\n", what, a, f, p[0], p[1], p[2], p[0], p[1], p[2]);
            };
            for (int a = 0; a < agents; ++a) {
                std::mt19937 rng(a + 1);
                std::uniform_real_distribution<float> u(0, 1);
                iw2::game::PlayerState ps;
                ps.origin = starts[a == 0 ? 0 : std::uniform_int_distribution<size_t>(0, starts.size() - 1)(rng)];
                ps.origin[2] += 8;
                const auto box = [&](const iw2::game::PlayerState& p) {
                    return iw2::game::Vec{mp.maxs[0], mp.maxs[1], p.stance == iw2::game::Stance::Prone ? 30.0f : p.stance == iw2::game::Stance::Crouch ? 50.0f : 70.0f};
                };
                if (cw.trace(ps.origin, ps.origin, mp.mins, box(ps), mask, mp.passEntity).startSolid) continue; // node inside solid
                iw2::game::PlayerInput in;
                bool solidSeen = false;
                for (int f = 0; f < seconds * 60; ++f) {
                    if (f % 120 == 0) {
                        in.forward = u(rng) < 0.7f ? 1.0f : u(rng) < 0.5f ? -1.0f : 0.0f;
                        in.right = u(rng) < 0.3f ? (u(rng) < 0.5f ? 1.0f : -1.0f) : 0.0f;
                        in.yaw = u(rng) * 360.0f;
                        const float s = u(rng);
                        in.stance = s < 0.8f ? iw2::game::Stance::Stand : s < 0.9f ? iw2::game::Stance::Crouch : iw2::game::Stance::Prone;
                    }
                    in.jump = u(rng) < 0.02f;
                    const iw2::game::PlayerState before = ps;
                    iw2::game::playerMove(cw, ps, in, (1 + int(u(rng) * 16)) * 0.001f, mp);
                    if (live && f % 6 == 0) {
                        world.setPlayerOrigin({ps.origin[0], ps.origin[1], ps.origin[2]}, {0, in.yaw, 0});
                        world.frame();
                    }
                    const iw2::game::Vec c0{before.origin[0], before.origin[1], before.origin[2] + 15};
                    const iw2::game::Vec c1{ps.origin[0], ps.origin[1], ps.origin[2] + 15};
                    const auto ray = cw.trace(c0, c1, {0, 0, 0}, {0, 0, 0}, mask, mp.passEntity);
                    if (ray.fraction < 1 && !ray.startSolid) {
                        print("TUNNEL", a, f, before.origin);
                        ++tunnels;
                        break;
                    }
                    if (ps.origin[2] < floorZ - 64) {
                        print("FELL", a, f, before.origin);
                        ++fell;
                        break;
                    }
                    if (!solidSeen && cw.trace(ps.origin, ps.origin, mp.mins, box(ps), mask, mp.passEntity).startSolid) {
                        print("SOLID", a, f, before.origin);
                        solidSeen = true;
                        ++stuck;
                    }
                }
            }
            std::cout << "fall test: " << agents << " agents, " << tunnels << " tunnels, " << fell << " fell, " << stuck << " in solid\n";
            return tunnels + fell ? 1 : 0;
        }
        if (argc > 3 && std::string(argv[3]) == "--lookat-test") {
            // For each trigger_lookat: search a view direction from the player's eye whose look trace (mask 0x2280e801)
            // first hits it, then run frames looking there (expect touches) and in the opposite direction (expect none).
            world.start();
            world.frame();
            int fail = 0, tested = 0;
            for (const auto& ep : world.entities()) {
                if (ep->classname != "trigger_lookat" || ep->obj->removed) continue;
                const auto o = world.player()->obj->get("origin").asVector();
                iw2::game::World::PlayerCommand cmd;
                const iw2::game::Vec3 eye{o[0], o[1], o[2] + cmd.viewHeight};
                iw2::game::Vec3 standAt{};
                bool found = false;
                float fp = 0, fy = 0;
                {
                    std::printf("trigger_lookat #%d: model %s brush contents 0x%x\n", ep->number, ep->obj->get("model").toString().c_str(),
                                world.collision().modelContents(std::atoi(ep->obj->get("model").toString().c_str() + 1)));
                    // Where is the brush? Ray search with only the lookat contents; stand 150 units in front of it.
                    for (float pitch = -80; pitch <= 80 && !found; pitch += 2)
                        for (float yaw = 0; yaw < 360 && !found; yaw += 2) {
                            const float cp = std::cos(pitch * 3.14159265f / 180), sp = std::sin(pitch * 3.14159265f / 180);
                            const float cy = std::cos(yaw * 3.14159265f / 180), sy = std::sin(yaw * 3.14159265f / 180);
                            const iw2::game::Vec3 end{eye[0] + 15000 * cp * cy, eye[1] + 15000 * cp * sy, eye[2] - 15000 * sp};
                            const iw2::game::Vec3 mo = ep->obj->get("origin").isVector() ? ep->obj->get("origin").asVector() : iw2::game::Vec3{0, 0, 0};
                            const iw2::game::Vec3 ma = ep->obj->get("angles").isVector() ? ep->obj->get("angles").asVector() : iw2::game::Vec3{0, 0, 0};
                            const auto tr = world.collision().traceModel(std::atoi(ep->obj->get("model").toString().c_str() + 1), mo, ma, eye, end, {0, 0, 0}, {0, 0, 0}, 1u);
                            if (tr.fraction < 1.0f) {
                                found = true;
                                standAt = {tr.endPos[0] - cp * cy * 120.0f, tr.endPos[1] - cp * sy * 120.0f, tr.endPos[2] + sp * 120.0f - cmd.viewHeight};
                                std::printf("trigger_lookat #%d: lookat-only ray from the spawn eye hits at (%.0f %.0f %.0f)\n", ep->number, tr.endPos[0], tr.endPos[1], tr.endPos[2]);
                            }
                        }
                    if (!found) std::printf("trigger_lookat #%d: not hit by a lookat-contents ray at all\n", ep->number);
                    if (found) world.setPlayerOrigin(standAt, world.player()->obj->get("angles").asVector());
                    found = false;
                }
                const auto o2 = world.player()->obj->get("origin").asVector();
                const iw2::game::Vec3 eye2{o2[0], o2[1], o2[2] + cmd.viewHeight};
                for (float pitch = -60; pitch <= 60 && !found; pitch += 2)
                    for (float yaw = 0; yaw < 360 && !found; yaw += 2) {
                        const float cp = std::cos(pitch * 3.14159265f / 180), sp = std::sin(pitch * 3.14159265f / 180);
                        const float cy = std::cos(yaw * 3.14159265f / 180), sy = std::sin(yaw * 3.14159265f / 180);
                        const iw2::game::Vec3 end{eye2[0] + 15000 * cp * cy, eye2[1] + 15000 * cp * sy, eye2[2] - 15000 * sp};
                        const auto tr = world.collision().trace(eye2, end, {0, 0, 0}, {0, 0, 0}, 0x2280e801u, world.player()->number);
                        if (tr.entity == ep->number) { found = true; fp = pitch; fy = yaw; }
                    }
                ++tested;
                if (!found) {
                    std::printf("trigger_lookat #%d: no direction from the spawn eye hits it (blocked or out of view)\n", ep->number);
                    continue;
                }
                const int b0 = world.stats.lookatTouches;
                cmd.viewAngles = {fp, fy, 0};
                world.setPlayerCommand(cmd);
                for (int f = 0; f < 10; ++f) world.frame();
                const int looked = world.stats.lookatTouches - b0;
                cmd.viewAngles = {fp, fy + 180.0f, 0};
                world.setPlayerCommand(cmd);
                const int b1 = world.stats.lookatTouches;
                for (int f = 0; f < 10; ++f) world.frame();
                const int away = world.stats.lookatTouches - b1;
                std::printf("trigger_lookat #%d: look (pitch %.0f yaw %.0f) touches %d, away touches %d\n", ep->number, fp, fy, looked, away);
                if (looked == 0 || away != 0) ++fail;
            }
            std::printf("lookat test: %d trigger_lookat entities, %d failed\n", tested, fail);
            return fail ? 1 : 0;
        }
        int seconds = 10;
        bool spawnAll = false;
        int traceActor = -1;
        std::string throwClass;
        bool playerShoots = false;
        bool shootBarrels = false; // --shoot-barrels: from 1 s the player's bullet hits each explodable barrel from 60 units, twice a second
        bool drive = false;
        bool controls = false;
        // --binoc-strike T target: the artillery request through the binoculars (docs/debug-flags.md): from T the player stands next
        // to level.artillery["radioman"], holds +binoculars aimed at the target vehicle (entity number, or "axis" = the nearest live axis
        // script_vehicle) and presses use at T+1.5 s (binocular_fire); the target's health is printed every 0.5 s and at its death.
        float binocStrikeAt = -1.0f;
        std::string binocStrikeTarget;
        int strikeImpacts = 0, strikeKillShell = 0; // "artillery shell impact" level notifies; the impact count when the target died
        std::string strikeDenial;                   // the last "artillery_denial" reason
        int turretTest = -1; // --turret N: stand behind the N-th usable turret, F at 1 s, aim + fire 2–3 s, F at 4 s
        iw2::game::Entity* testTurret = nullptr;
        bool pmove = false;
        int pmoveEventsDone = 0;
        iw2::game::PlayerState pmoveState;
        bool pmoveInit = false;
        std::vector<std::pair<float, iw2::game::Vec3>> playerPath; // --player-at T x,y,z: player origin from time T (linear between)
        bool moveStats = false;
        std::vector<std::string> menuAnswers; // --answer-menus a,b: respond to the script menus that open, in order (headless test)
        size_t menuAnswered = 0;
        float fireVehiclesAt = std::getenv("IW2_FIRE_VEHICLES") ? float(std::atof(std::getenv("IW2_FIRE_VEHICLES"))) : -1.0f;
        float touchTestAt = std::getenv("IW2_TOUCH_TEST") ? float(std::atof(std::getenv("IW2_TOUCH_TEST"))) : -1.0f, touchReportAt = -1.0f;
        bool touchTestIsRocket = false;
        float combatSceneAt = std::getenv("IW2_COMBAT_SCENE") ? float(std::atof(std::getenv("IW2_COMBAT_SCENE"))) : -1.0f;
        decltype(world.player()) sceneA = nullptr, sceneB = nullptr;
        int sceneCoverNode = -1;
        int touchBefore = 0;
        decltype(world.player()) touchTarget = nullptr;
        if (std::getenv("IW2_ROCKET_TEST")) {
            touchTestAt = float(std::atof(std::getenv("IW2_ROCKET_TEST")));
            touchTestIsRocket = true;
        }
        float killAxisAt = std::getenv("IW2_KILL_AXIS") ? float(std::atof(std::getenv("IW2_KILL_AXIS"))) : -1.0f;
        float killReportAt = -1.0f, fireVehiclesReportAt = -1.0f;
        float killVehiclesAt = std::getenv("IW2_KILL_VEHICLES") ? float(std::atof(std::getenv("IW2_KILL_VEHICLES"))) : -1.0f;
        std::vector<std::pair<float, std::array<float, 2>>> playerLooks, playerFires; // --player-look / --player-fire T yaw,pitch
        std::vector<std::pair<float, iw2::game::Vec3>> playerFireAts; // --player-fire-at T x,y,z: one bullet from the eye at the point
        std::vector<std::pair<float, iw2::game::Vec3>> playerMelees;  // --player-melee T x,y,z: one melee blow looking at the point
        std::vector<std::pair<float, std::array<float, 2>>> playerThrows; // autoplay: throw the offhand grenade at T along yaw,pitch
        std::vector<std::pair<float, float>> playerAds;               // --player-ads T frac: the aim fraction from T
        std::vector<std::pair<float, std::string>> playerWeapons;     // --player-weapon T name: the player's current weapon from T
        bool godMode = false; // --god: the player takes no damage
        std::vector<std::pair<float, std::array<float, 2>>> playerUses; // --player-use T yaw,pitch: press the use key once at T looking that way (headless test)
        struct LevelCall { float t; std::string file, func; };
        std::vector<LevelCall> levelCalls; // --level-call T file.gsc function: starts a thread on level at T seconds (headless test)
        std::vector<std::pair<float, std::string>> levelNotifies; // --level-notify T name: level notify at T seconds (headless test)
        std::string saveDir;   // --save-dir DIR: write the saves of the level (autosaves, --save-at) to DIR/<name>.svg
        std::string loadFile;  // --load FILE: start from a savegame instead of running the level script
        std::vector<std::pair<float, std::string>> saveAts; // --save-at T name: queue a manual save (type 0, flags 6) at T seconds
        // --autoplay [stallSecs]: a god-mode bot follows the level's own gating: when no
        // novel level notify / objective change / autosave / level change has happened for stallSecs of sim time it enters the
        // nearest trigger a script thread waits for, then kills the actors a script waits the death of (or the remaining axis),
        // then (with --autoplay-force) notifies the level event a script waits for, else records the stall with the wait sites.
        bool autoplay = false, autoplayForce = false;
        // Substrings of a waiting function's name / a trigger's targetname that keep the autoplay bot out of a trigger (kill-player,
        // desertion, minefield triggers); --autoplay-skip a,b adds more.
        std::vector<std::string> autoplaySkip = {"killplayer", "kill_player", "playerkill", "desert", "awol", "minefield", "missionfail", "wrongway", "shoot_prisoner"};
        float stallSecs = 25.0f;
        // --carry-out FILE: at the first persistent level change writes the player state handed to the next map. --carry-from FILE: starts
        // with that state (what iw2view hands over) and, --inventory-check S (default 8) seconds in, compares it with the inventory.
        std::string carryOut, carryFrom;
        double endLevelAt = -1; // --end-level T: at sim time T starts maps/_endmission.gsc nextmission (what a finished mission calls), stops at the change
        bool endLevelDone = false;
        double inventoryCheckSecs = -1;
        std::string reportFile; // --report FILE: machine-readable summary of the run (errors, built-ins, objectives, stalls, actions)
        std::vector<std::string> targets; // --targets FILE: the level notifies a complete run of this map reaches (`map: a b c` lines), "reached k of n"
        for (int i = 3; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--save-dir" && i + 1 < argc) {
                saveDir = argv[++i];
            } else if (a == "--load" && i + 1 < argc) {
                loadFile = argv[++i];
            } else if (a == "--save-at" && i + 2 < argc) {
                const float t = std::stof(argv[++i]);
                saveAts.emplace_back(t, argv[++i]);
            } else if (a == "--trace-actor" && i + 1 < argc) {
                traceActor = std::stoi(argv[++i]);
            } else if (a == "--move-stats") {
                moveStats = true; // speed of actors moving along a path (anim mode 1, movemode walk/run)
            } else if (a == "--shoot-barrels") {
                shootBarrels = true;
            } else if (a == "--player-shoots") {
                playerShoots = true; // the player fires at the nearest axis actor twice a second
            } else if (a == "--god") {
                godMode = true;
            } else if (a == "--answer-menus" && i + 1 < argc) {
                std::string list = argv[++i];
                for (size_t p = 0; p <= list.size();) {
                    const size_t q = std::min(list.find(',', p), list.size());
                    menuAnswers.push_back(list.substr(p, q - p));
                    p = q + 1;
                }
            } else if (a == "--spawn-all") {
                spawnAll = true;
            } else if (a == "--player-throw" && i + 1 < argc) {
                throwClass = argv[++i]; // frag | smoke: +frag / +smoke held 1 s .. 2 s through PM_Weapon (implies --controls)
                controls = true;
            } else if (a == "--binoc-strike" && i + 2 < argc) {
                binocStrikeAt = std::stof(argv[++i]);
                binocStrikeTarget = argv[++i];
                controls = true;
            } else if (a == "--controls") {
                controls = true; // default.cfg keys through the client commands and PM_Weapon: 1, SHIFT, G, C, SPACE
            } else if (a == "--turret" && i + 1 < argc) {
                turretTest = std::stoi(argv[++i]);
            } else if (a == "--drive") {
                drive = true; // in a vehicle: forward, turn right, turn to the view (jump), fire; prints the vehicle each second
            } else if (a == "--level-call" && i + 3 < argc) {
                const float t = std::stof(argv[++i]);
                std::string file = argv[++i];
                levelCalls.push_back({t, file, argv[++i]});
            } else if (a == "--level-notify" && i + 2 < argc) {
                const float t = std::stof(argv[++i]);
                levelNotifies.push_back({t, argv[++i]});
            } else if ((a == "--player-look" || a == "--player-fire") && i + 2 < argc) {
                const float t = std::stof(argv[++i]);
                std::array<float, 2> ang{};
                std::sscanf(argv[++i], "%f,%f", &ang[0], &ang[1]);
                (a == "--player-look" ? playerLooks : playerFires).push_back({t, ang});
            } else if (a == "--player-fire-at" && i + 2 < argc) {
                const float t = std::stof(argv[++i]);
                iw2::game::Vec3 p{};
                std::sscanf(argv[++i], "%f,%f,%f", &p[0], &p[1], &p[2]);
                playerFireAts.push_back({t, p});
            } else if (a == "--player-melee" && i + 2 < argc) {
                const float t = std::stof(argv[++i]);
                iw2::game::Vec3 p{};
                std::sscanf(argv[++i], "%f,%f,%f", &p[0], &p[1], &p[2]);
                playerMelees.push_back({t, p});
            } else if (a == "--player-ads" && i + 2 < argc) {
                const float t = std::stof(argv[++i]);
                playerAds.push_back({t, std::stof(argv[++i])});
            } else if (a == "--player-weapon" && i + 2 < argc) {
                const float t = std::stof(argv[++i]);
                playerWeapons.push_back({t, argv[++i]});
            } else if (a == "--player-use" && i + 2 < argc) {
                const float t = std::stof(argv[++i]);
                std::array<float, 2> ang{};
                std::sscanf(argv[++i], "%f,%f", &ang[0], &ang[1]);
                playerUses.push_back({t, ang});
            } else if (a == "--player-at" && i + 2 < argc) {
                iw2::game::Vec3 p{};
                const float t = std::stof(argv[++i]);
                std::sscanf(argv[++i], "%f,%f,%f", &p[0], &p[1], &p[2]);
                playerPath.push_back({t, p});
            } else if (a == "--pmove") {
                pmove = true; // the player stands still under pmove (pushed by entities, falls) as in iw2view
            } else if (a == "--mixer") {
            } else if (a == "--autoplay") {
                autoplay = true;
                if (i + 1 < argc && std::string(argv[i + 1]).find_first_not_of("0123456789.") == std::string::npos) stallSecs = std::stof(argv[++i]);
            } else if (a == "--autoplay-skip" && i + 1 < argc) {
                std::string list = argv[++i];
                for (size_t p = 0; p <= list.size();) {
                    const size_t q = list.find(',', p);
                    autoplaySkip.push_back(list.substr(p, q == std::string::npos ? std::string::npos : q - p));
                    if (q == std::string::npos) break;
                    p = q + 1;
                }
            } else if (a == "--autoplay-force") {
                autoplay = autoplayForce = true;
            } else if (a == "--end-level" && i + 1 < argc) {
                endLevelAt = std::atof(argv[++i]);
            } else if (a == "--carry-out" && i + 1 < argc) {
                carryOut = argv[++i];
            } else if (a == "--carry-from" && i + 1 < argc) {
                carryFrom = argv[++i];
            } else if (a == "--inventory-check" && i + 1 < argc) {
                inventoryCheckSecs = std::atof(argv[++i]);
            } else if (a == "--report" && i + 1 < argc) {
                reportFile = argv[++i];
            } else if (a == "--targets" && i + 1 < argc) {
                std::ifstream tf(argv[++i]);
                for (std::string line; std::getline(tf, line);) {
                    if (line.empty() || line[0] == '#' || line.rfind(std::string(argv[2]) + ":", 0) != 0) continue;
                    // `map: name one; name two;` (notify names may contain spaces, so ';' separates them)
                    std::istringstream ss(line.substr(std::strlen(argv[2]) + 1));
                    for (std::string n; std::getline(ss, n, ';');) {
                        const size_t b = n.find_first_not_of(" \t"), e = n.find_last_not_of(" \t\r");
                        if (b != std::string::npos) targets.push_back(n.substr(b, e - b + 1));
                    }
                }
            } else if (a == "--cvar" && i + 1 < argc) {
                const std::string kv = argv[++i];
                const auto eq = kv.find('=');
                world.cvars[kv.substr(0, eq)] = eq == std::string::npos ? "1" : kv.substr(eq + 1);
            } else {
                seconds = std::stoi(a);
            }
        }
        world.print = [](const std::string& s) { std::cout << "[script] " << s << "\n"; };
        // Deterministic loop guard: a script spinning without suspending is killed after IW2_LOOP_GUARD_ITERS backward jumps
        // (default 200000) instead of after 2500 ms of wall time (the exe's rule, kept by iw2view); 0 restores the wall clock.
        world.vm().setLoopGuardIterations(std::getenv("IW2_LOOP_GUARD_ITERS") ? size_t(std::strtoull(std::getenv("IW2_LOOP_GUARD_ITERS"), nullptr, 10)) : 200000u);
        // Sounds are not played here; count requests and aliases that do not resolve.
        iw2::audio::SoundAliases aliases;
        aliases.load(vfs, argv[2]);
        std::mt19937 soundRng(1);
        std::map<std::string, int> soundsPlayed, soundsUnknown;
        // --mixer: start sounds in an (unheard) mixer as iw2view does, so scripts get the real sound lengths.
        std::unique_ptr<iw2::audio::Mixer> mixer;
        for (int i = 3; i < argc; ++i)
            if (std::string(argv[i]) == "--mixer") mixer = std::make_unique<iw2::audio::Mixer>(vfs, aliases, 44100);
        const bool soundLog = std::getenv("IW2_SOUND_LOG") != nullptr; // debug: every sound start with its sim time
        world.soundExists = [&](const std::string& n) { return aliases.exists(n); };
        world.playSound = [&](const std::string& alias, const iw2::game::Vec3* origin, float* duration, int owner) {
            if (soundLog) std::cout << "[sound " << world.timeMs() << "ms] " << alias << "\n";
            if (mixer) {
                const int h = mixer->play(alias, origin ? std::optional<iw2::audio::Vec3>(*origin) : std::nullopt, duration, {.owner = owner});
                if (soundLog && !h) std::cout << "[sound " << world.timeMs() << "ms] NOT STARTED " << alias << " (mixer voices " << mixer->active() << ")\n";
                if (soundLog && !h && alias.rfind("grenade", 0) == 0) for (const auto& d : mixer->describeVoices()) std::cout << "    voice " << d << "\n";
                return h;
            }
            if (aliases.pick(alias, soundRng)) ++soundsPlayed[alias];
            else ++soundsUnknown[alias];
            return 1;
        };
        // Progress record (--autoplay / --report): first occurrence of every level notify, objective states, saves, level change.
        std::set<std::string> seenNotifies;
        std::vector<std::string> notifyTimeline; // "T name" of each first occurrence
        std::vector<std::string> autoplayLog;    // every autoplay action / stall record
        std::vector<std::string> forcedEvents;
        std::map<int, int> enteredTriggers;
        // Driving: when the player rides a usable vehicle (libya, 88ridge tanks) the bot drives it at the target instead of walking:
        // forward held, the view yaw at the target and the jump button (the hull turns toward the view).
        bool driving = false;
        iw2::game::Vec3 driveTarget{};
        float driveUntilT = 0.0f, driveStartT = 0.0f, unstickUntil = 0.0f;
        float unstickSide = 1.0f;
        iw2::game::Vec3 lastDrivePos{};
        bool driveFollow = false; // after two stuck events: follow the nearest moving allied vehicle instead of driving straight
        int startVehicle = -2;    // the vehicle the player rides at the first decision (libya / 88ridge tanks): the only one the bot drives;
                                  // a vehicle entered later (beltot's truck) follows its own script path and is only ridden
        int stuckCount = 0;
        std::map<int, iw2::game::Vec3> vehicleLastPos;
        std::set<int> placedItems; // weapon_* entities present at the first autoplay decision (map-placed, not AI drops)
        int pickupsDone = 0, squadWaits = 0, squadWaitsTotal = 0, actorShots = 0;
        bool placedItemsTaken = false;
        float lastProgressT = 0.0f;
        int stallCount = 0, savesSeen = 0;
        iw2::tools::DeathSeen deathSeen; // autoplay: when each "death" wait first showed up (tools/iw2game/deathseen.h)
        int actionsSinceProgress = 0; // autoplay actions since the last real progress: escalation level
        float lastActionT = 0.0f, lastSeenProgressT = 0.0f;
        std::array<int, 16> objStates{};
        // Objective positions of the last frame: a visible objective (active / current) whose position becomes exactly
        // (0, 0, 0) shows no compass star (docs/spec/campaign.md), so each such change is logged for the report.
        std::array<std::array<std::array<float, 3>, 8>, 16> objPositions{};
        std::vector<std::string> zeroPositionLines;
        // Built-in calls that get an origin-less brush-model entity (a "*N" model whose origin field is (0, 0, 0)) as self or as an
        // argument, by built-in and script site: the candidates of the zero-position class (docs/spec/entities.md "Brush-model positions").
        std::map<std::string, int> brushCalls;
        std::map<std::string, int> objectiveZeroCalls;
        if (!reportFile.empty()) world.vm().builtinHook = [&](const std::string& name, const iw2::script::Value& self, const std::vector<iw2::script::Value>& args,
                                     const std::string& file, int line) {
            auto originless = [](const iw2::script::Value& v) {
                if (!v.isObject()) return false;
                const iw2::script::Value m = v.asObject()->get("model"), o = v.asObject()->get("origin");
                return m.isString() && !m.asString().empty() && m.asString()[0] == '*' && o.isVector() &&
                       o.asVector() == iw2::script::Vec3{0, 0, 0};
            };
            std::string role;
            if (originless(self)) role = "self";
            for (size_t i = 0; i < args.size(); ++i)
                if (originless(args[i])) role += (role.empty() ? "arg" : ",arg") + std::to_string(i);
            if (!role.empty()) ++brushCalls[name + " " + role + " " + file + ":" + std::to_string(line)];
            // objective built-ins given the zero vector: the script sites behind the `zero` lines (a literal (0, 0, 0) removes a star on purpose)
            if (name.rfind("objective_", 0) == 0)
                for (size_t i = 0; i < args.size(); ++i)
                    if (args[i].isVector() && args[i].asVector() == iw2::script::Vec3{0, 0, 0})
                        ++objectiveZeroCalls[name + " arg" + std::to_string(i) + " " + file + ":" + std::to_string(line)];
        };
        world.vm().notifyHook = [&](const iw2::script::ObjectPtr& o, const std::string& ev) {
            if (o->kind != "level") return;
            if (ev == "artillery shell impact") ++strikeImpacts;
            if (seenNotifies.insert(ev).second) {
                char buf[64];
                std::snprintf(buf, sizeof buf, "%.2f ", world.timeMs() / 1000.0f);
                notifyTimeline.push_back(buf + ev);
                lastProgressT = world.timeMs() / 1000.0f;
            }
        };
        const auto t0 = std::chrono::steady_clock::now();
        world.fireMon.enabled = !reportFile.empty();
        std::optional<iw2::game::World::CarriedPlayer> carriedIn;
        if (!carryFrom.empty()) {
            std::ifstream cf(carryFrom);
            carriedIn = iw2::game::parseCarried(std::string((std::istreambuf_iterator<char>(cf)), {}));
            if (!carriedIn) throw std::runtime_error(carryFrom + ": not a carried player state");
            world.setCarriedPlayer(*carriedIn);
            if (inventoryCheckSecs < 0) inventoryCheckSecs = 8;
        }
        bool carryWritten = false, inventoryChecked = false;
        std::vector<std::string> inventoryLines;
        int inventoryLost = 0, inventoryUnexplained = 0;
        if (!loadFile.empty()) {
            std::ifstream lf(loadFile, std::ios::binary);
            const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(lf)), {});
            iw2::game::LoadedSave ls;
            const std::string err = iw2::game::parseSaveFile(bytes, ls);
            if (!err.empty()) throw std::runtime_error(loadFile + ": " + err);
            if (ls.info.mapName != argv[2]) throw std::runtime_error(loadFile + " is a save of " + ls.info.mapName);
            world.prepareStart();
            iw2::game::restoreSave(world, ls);
            std::cout << "loaded " << loadFile << " (" << ls.name << ", time " << world.timeMs() << " ms, threads " << world.vm().liveThreadCount() << ")\n";
        } else {
            world.start();
        }
        auto writeSaves = [&] {
            for (auto& f : world.takeSaveFiles()) {
                ++savesSeen;
                lastProgressT = world.timeMs() / 1000.0f;
                if (saveDir.empty()) { std::cout << "save " << f.name << " (" << f.bytes.size() << " bytes, not written: no --save-dir)\n"; continue; }
                const std::filesystem::path path = std::filesystem::path(saveDir) / (f.name + ".svg");
                std::filesystem::create_directories(path.parent_path());
                std::ofstream of(path, std::ios::binary);
                of.write(reinterpret_cast<const char*>(f.bytes.data()), std::streamsize(f.bytes.size()));
                std::cout << "saved " << path.string() << " (" << f.bytes.size() << " bytes at " << world.timeMs() << " ms)\n";
            }
        };
        if (spawnAll) {
            std::cout << "spawned " << world.spawnAllActors() << " actors\n";
            if (traceActor >= 0) {
                int k = 0;
                for (const auto& e : world.entities())
                    if (e->isActor && k++ == traceActor) { world.vm().traceSelf = e->obj; break; }
            }
            for (const auto& e : world.entities())
                if (e->isActor) {
                    std::cout << "first actor model " << e->obj->get("model").toString() << ", attachments:";
                    for (const auto& a : e->attachments) std::cout << " " << a.model << "@" << a.tag;
                    std::cout << "\n";
                    break;
                }
        }
        int playerHits = 0;
        struct MoveStat { int frames = 0, stalls = 0; double sum = 0; float max = 0; };
        std::map<int, MoveStat> moveStatsBy;
        iw2::game::ClientInput input;
        iw2::game::PlayerWeapon pweapon;
        std::string weaponSelect;
        std::map<int, int> weaponEvents;
        if (controls) {
            if (const auto cfg = vfs.read("default.cfg")) input.loadConfig(std::string(cfg->begin(), cfg->end()));
            pweapon.lookup = [&](const std::string& n) { return world.weapon(n); };
            pweapon.findOffhand = [&](const std::string& cls) { return world.playerOffhandFor(cls); };
            pweapon.binocularDef = [&]() { return world.binocularWeapon(); };
        }
        const iw2::game::Entity* strikeTarget = nullptr;
        bool strikeTargetDead = false;
        iw2::game::Vec3 playerLookAngles{};
        std::optional<iw2::game::LevelChange> lastChange; // the last level change that fell due
        for (int f = 0; f < seconds * 20; ++f) {
            if (godMode && world.player()) world.player()->obj->set("$godmode", iw2::script::Value(1)); // --god: FL_GODMODE
            // IW2_HEALTH_LOG=1: the player's health and the low-health overlay hud element's alpha every 0.5 s.
            if (std::getenv("IW2_HEALTH_LOG") && world.player() && f % 10 == 0) {
                float overlayAlpha = -1;
                for (const auto& h : world.hudElems())
                    if (h->get("$shader").toString() == "overlay_low_health") overlayAlpha = h->get("alpha").isNumber() ? h->get("alpha").asFloat() : -2;
                const auto lvl = world.vm().level();
                const auto fl = lvl->get("flag");
                std::printf("t=%.1f dmgEvent %d yaw %d health %s overlay alpha %g cutoff %s gameskill %s flag %s\n", f * 0.05f,
                            world.playerDamageFeedback().event, world.playerDamageFeedback().yaw, world.player()->obj->get("health").toString().c_str(), overlayAlpha,
                            lvl->get("healthoverlaycutoff").toString().c_str(), lvl->get("gameskill").toString().c_str(),
                            fl.isObject() ? fl.asObject()->get("player_has_red_flashing_overlay").toString().c_str() : "?");
            }
            if (controls && world.player()) {
                // A key script: weapnext at 1 s, melee at 3 s, frag held 5–6 s, crouch at 8 s, stand up at 9 s.
                const std::map<int, std::pair<const char*, bool>> keys{
                    {20, {"1", true}},     {21, {"1", false}},    {60, {"SHIFT", true}}, {62, {"SHIFT", false}},
                    {100, {"G", true}},    {120, {"G", false}},   {160, {"C", true}},    {161, {"C", false}},
                    {180, {"SPACE", true}}, {181, {"SPACE", false}}};
                if (binocStrikeAt >= 0) {
                    // --binoc-strike: no key script
                } else if (!throwClass.empty()) {
                    const char* key = throwClass == "smoke" ? "4" : "G";
                    if (f == 20) input.key(key, true);
                    if (f == 40) input.key(key, false);
                } else if (auto k = keys.find(f); k != keys.end()) input.key(k->second.first, k->second.second);
                const uint32_t b = input.buttons(false);
                const auto w = world.player()->obj->get("$weapon");
                if (weaponSelect.empty() || (w.isString() && w.asString() != pweapon.name() && pweapon.equipped() && f % 20 == 0))
                    weaponSelect = w.isString() && !w.asString().empty() ? w.asString() : "none";
                if (!pweapon.equipped())
                    if (const auto* d = world.weapon(weaponSelect)) pweapon.equip(weaponSelect, *d);
                if (input.takeWeaponCycle()) {
                    const auto& inv = world.inventory(*world.player());
                    const std::string& other = inv.slot[inv.slot[2] == weaponSelect ? 1 : 2];
                    if (!other.empty()) weaponSelect = other;
                }
                pweapon.grenadeCook = world.cvarFloat("iw2_grenadeCook", 1.0f) != 0;
                iw2::game::PlayerWeapon::Input wi;
                wi.fire = b & iw2::game::Button::Attack;
                wi.melee = b & iw2::game::Button::Melee;
                wi.frag = b & iw2::game::Button::Frag;
                wi.smoke = b & iw2::game::Button::Smoke;
                wi.weapon = weaponSelect;
                if (binocStrikeAt >= 0 && f * 0.05f >= binocStrikeAt) {
                    const float t = f * 0.05f;
                    if (!strikeTarget) {
                        float best = 1e30f;
                        const auto po = world.player()->obj->get("origin").asVector();
                        for (const auto& e : world.entities()) {
                            if (e->obj->removed || !e->vehicle) continue;
                            if (binocStrikeTarget == "axis") {
                                if (e->obj->get("script_team").toString() != "axis" || e->obj->get("health").asFloat() <= 0) continue;
                            } else if (e->number != std::stoi(binocStrikeTarget)) continue;
                            const auto o = e->obj->get("origin").asVector();
                            const float d = (o[0] - po[0]) * (o[0] - po[0]) + (o[1] - po[1]) * (o[1] - po[1]);
                            if (d < best) best = d, strikeTarget = e.get();
                        }
                        const auto art = world.vm().level()->get("artillery");
                        iw2::script::Value radio;
                        if (art.isArray()) {
                            iw2::script::ArrayKey k;
                            k.isString = true;
                            k.s = "radioman";
                            if (const auto* v = std::get<iw2::script::ArrayPtr>(art.v)->get(k)) radio = *v;
                        }
                        if (radio.isObject()) {
                            const auto ro = radio.asObject()->get("origin").asVector();
                            world.setPlayerOrigin({ro[0] + 64.0f, ro[1], ro[2] + 8.0f}, world.player()->obj->get("angles").asVector());
                        }
                        std::printf("binoc-strike t=%.2f target %d (%s) radioman %s\n", t, strikeTarget ? strikeTarget->number : -1,
                                    strikeTarget ? strikeTarget->classname.c_str() : "-", radio.isObject() ? "placed" : "undefined");
                    }
                    if (strikeTarget && !strikeTarget->obj->removed) {
                        const auto o = world.player()->obj->get("origin").asVector();
                        const auto to = strikeTarget->obj->get("origin").asVector();
                        const float dx = to[0] - o[0], dy = to[1] - o[1], dz = to[2] + 40.0f - (o[2] + 60.0f);
                        const float yaw = std::atan2(dy, dx) * 180.0f / 3.14159265f;
                        const float pitch = -std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * 180.0f / 3.14159265f;
                        if (t < binocStrikeAt + 4.0f) {
                            playerLookAngles = {pitch, yaw, 0};
                            world.player()->obj->set("angles", iw2::script::Value(iw2::script::Vec3{pitch, yaw, 0}));
                            iw2::game::World::PlayerCommand pc;
                            pc.viewAngles = playerLookAngles;
                            pc.buttons = iw2::game::Button::Binoculars;
                            world.setPlayerCommand(pc);
                        }
                        if (f % 10 == 0 || (!strikeTargetDead && strikeTarget->obj->get("health").asFloat() <= 0)) {
                            std::printf("binoc-strike t=%.2f target health %s origin %.0f,%.0f,%.0f classname %s\n", t,
                                        strikeTarget->obj->get("health").toString().c_str(), to[0], to[1], to[2], strikeTarget->classname.c_str());
                            if (strikeTarget->obj->get("health").asFloat() <= 0 && !strikeTargetDead) strikeKillShell = strikeImpacts;
                            if (strikeTarget->obj->get("health").asFloat() <= 0) strikeTargetDead = true;
                        }
                    }
                    wi.binoculars = t < binocStrikeAt + 4.0f;
                    wi.use = t >= binocStrikeAt + 1.5f && t < binocStrikeAt + 1.6f;
                }
                // CONTROLS_SUBSTEPS=n: n weapon updates per 50 ms server frame, like iw2view's per-frame updates.
                {
                    static const int sub = std::getenv("CONTROLS_SUBSTEPS") ? std::max(1, std::atoi(std::getenv("CONTROLS_SUBSTEPS"))) : 1;
                    for (int k = 0; k < sub; ++k) pweapon.update(0.05f / float(sub), wi);
                }
                if (pweapon.equipped()) world.player()->obj->set("$weapon", iw2::script::Value(pweapon.name()));
                const auto o = world.player()->obj->get("origin").asVector();
                const iw2::game::Vec3 eye{o[0], o[1], o[2] + 60.0f};
                for (const auto& e : pweapon.takeEvents()) {
                    ++weaponEvents[int(e.kind)];
                    if (e.kind == iw2::game::PlayerWeapon::Event::MeleeHit) world.playerMelee(eye, {0, 0, 0});
                    if (e.kind == iw2::game::PlayerWeapon::Event::OffhandThrow) world.playerThrowGrenade(e.weapon, eye, {-20, 0, 0}, {0, 0, 0}, pweapon.takeFuseMs());
                    if (e.kind == iw2::game::PlayerWeapon::Event::OffhandExplode) world.playerGrenadeInHand(eye, e.weapon);
                    if (e.kind >= iw2::game::PlayerWeapon::Event::BinocularEnter && e.kind <= iw2::game::PlayerWeapon::Event::BinocularDrop) {
                        static const char* const kN[] = {"binocular_enter", "binocular_exit", "binocular_fire", "binocular_release", "binocular_drop"};
                        world.notifyPlayer(kN[e.kind - iw2::game::PlayerWeapon::Event::BinocularEnter]);
                    }
                    std::printf("controls t=%.2f event %d %s (state %d, weapon %s, stance %d)\n", f * 0.05f, int(e.kind),
                                e.weapon.c_str(), pweapon.stateNumber(), pweapon.name().c_str(), input.stance());
                }
                world.noteCooking(*world.player(), pweapon.viewWeaponName(), pweapon.cookedFuseMs());
                if (!throwClass.empty()) {
                    static int seenG = 0, seenX = 0;
                    if (world.stats.grenades != seenG || world.stats.grenadeExplosions != seenX) {
                        seenG = world.stats.grenades;
                        seenX = world.stats.grenadeExplosions;
                        std::printf("throw t=%.2f grenades thrown %d exploded %d\n", f * 0.05f, seenG, seenX);
                    }
                }
                if (f == 170 || f == 190) std::printf("controls t=%.2f buttons %x stance %d\n", f * 0.05f, b, input.stance());
            }
            if (shootBarrels && f >= 20 && f % 10 == 0 && world.player()) {
                for (const auto& e : world.entities()) {
                    if (e->obj->removed || e->classname != "script_model" || e->obj->get("targetname").toString() != "explodable_barrel") continue;
                    if (e->obj->get("model").toString().find("prop_barrel_benzin") == std::string::npos) continue;
                    const auto o = e->obj->get("origin").asVector();
                    const int before = world.stats.hits;
                    static const float dirs[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}}; // shoot from +x, +y, −x, −y until one hits
                    for (const auto& d : dirs) {
                        world.playerFire({o[0] + 60.0f * d[0], o[1] + 60.0f * d[1], o[2] + 30.0f}, {-d[0], -d[1], 0});
                        if (world.stats.hits != before) break;
                    }
                    if (world.stats.hits == before) std::printf("barrel %d: shot missed at t=%.2f\n", e->number, f * 0.05f);
                }
            }
            if (playerShoots && f % 10 == 0 && world.player()) {
                const auto eye = iw2::script::Vec3{world.player()->obj->get("origin").asVector()[0], world.player()->obj->get("origin").asVector()[1],
                                              world.player()->obj->get("origin").asVector()[2] + 60.0f};
                iw2::game::Entity* best = nullptr;
                float bestD = 1e30f;
                for (const auto& e : world.entities()) {
                    if (!e->isActor || !world.isAlive(*e) || e->obj->get("team").toString() != "axis" || !world.canSee(*world.player(), *e)) continue;
                    const auto o = e->obj->get("origin").asVector();
                    const float d = (o[0] - eye[0]) * (o[0] - eye[0]) + (o[1] - eye[1]) * (o[1] - eye[1]);
                    if (d < bestD) { bestD = d; best = e.get(); }
                }
                if (best) {
                    const auto o = best->obj->get("origin").asVector();
                    iw2::script::Vec3 dir{o[0] - eye[0], o[1] - eye[1], o[2] + 40.0f - eye[2]};
                    const float l = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                    for (auto& c : dir) c /= l;
                    const int before = world.stats.hits;
                    world.playerFire(eye, dir);
                    playerHits += world.stats.hits - before;
                }
            }
            if (turretTest >= 0 && world.player()) {
                iw2::game::World::PlayerCommand cmd;
                if (f == 19) {
                    const auto p0 = world.player()->obj->get("origin").asVector();
                    std::printf("turret: player start %.1f %.1f %.1f\n", p0[0], p0[1], p0[2]);
                    int k = 0;
                    for (const auto& e : world.entities())
                        if (e->turret && !e->obj->removed && (e->turret->flags & 0x1000u) && !e->turret->inUse && k++ == turretTest) {
                            testTurret = e.get();
                            break;
                        }
                    if (!testTurret) std::printf("turret: no usable turret %d\n", turretTest);
                }
                if (testTurret) {
                    const auto to = testTurret->obj->get("origin").asVector(), ta = testTurret->obj->get("angles").asVector();
                    const float yr = ta[1] * 0.0174532924f;
                    cmd.viewAngles = {0, ta[1], 0};
                    if (f == 19) {
                        // Stand on the ground 34 units behind the gun (where the turret code would put the player).
                        const iw2::game::Vec start{to[0] - std::cos(yr) * 34.0f, to[1] - std::sin(yr) * 34.0f, to[2]};
                        const auto tr = world.collision().trace(start, {start[0], start[1], start[2] - 200.0f}, {-15, -15, 0}, {15, 15, 70},
                                                               iw2::game::Contents::PlayerClipMask, world.player()->number);
                        world.setPlayerOrigin({tr.endPos[0], tr.endPos[1], tr.endPos[2]}, {0, ta[1], 0});
                        std::printf("turret %d at %.1f %.1f %.1f yaw %.1f: player at %.1f %.1f %.1f\n", testTurret->number, to[0], to[1],
                                    to[2], ta[1], tr.endPos[0], tr.endPos[1], tr.endPos[2]);
                    }
                    if (f == 20 || f == 80) cmd.buttons |= 8;                    // F
                    if (f >= 40 && f < 80) cmd.viewAngles = {10.0f, ta[1] + 80.0f, 0}; // past any arc
                    if (f >= 40 && f < 60) cmd.buttons |= 1;                    // fire
                    if (f == 21 || f == 39 || f == 45 || f == 59 || f == 81) {
                        float cp = cmd.viewAngles[0], cy = cmd.viewAngles[1];
                        world.clampPlayerView(cp, cy);
                        iw2::game::Vec3 eye{};
                        const bool hasEye = world.playerTurretEye(eye);
                        const auto po = world.player()->obj->get("origin").asVector();
                        std::printf("turret t=%.2f on %d inUse %d player %.1f %.1f %.1f eye %s %.1f %.1f %.1f view clamp %.1f %.1f turret "
                                    "angles %s shots %d\n",
                                    f * 0.05f, world.playerOnTurret(), testTurret->turret->inUse, po[0], po[1], po[2], hasEye ? "yes" : "no",
                                    eye[0], eye[1], eye[2], cp, cy, testTurret->obj->get("$turretangles").toString().c_str(), world.stats.shots);
                    }
                    if (const auto rel = world.takeTurretRelease())
                        std::printf("turret t=%.2f released: origin %.1f %.1f %.1f stance %d\n", f * 0.05f, rel->origin[0], rel->origin[1],
                                    rel->origin[2], rel->stance);
                }
                world.setPlayerCommand(cmd);
            }
            if (drive && world.player()) {
                iw2::game::World::PlayerCommand cmd;
                if (world.player()->usingVehicle >= 0) {
                    static int t = 0;
                    const int phase = t / 60; // 3 s each
                    cmd.forward = phase < 3 ? 127 : 0;
                    cmd.right = phase == 1 ? 127 : 0;
                    cmd.viewAngles = {0, 90, 0};
                    if (phase == 2) cmd.buttons |= 0x400;
                    if (phase == 3 && t % 20 == 0) cmd.buttons |= 1;
                    if (t % 20 == 0) {
                        const auto* v = world.entities()[0].get();
                        for (const auto& e : world.entities())
                            if (e->number == world.player()->usingVehicle) v = e.get();
                        const auto o = v->obj->get("origin").asVector(), a = v->obj->get("angles").asVector();
                        const auto ta = v->obj->get("$turretangles");
                        std::printf("drive t=%.1f phase %d: origin %.1f %.1f %.1f angles %.1f %.1f %.1f speed %.1f turret %s flags %x\n",
                                    t * 0.05f, phase, o[0], o[1], o[2], a[0], a[1], a[2], v->vehicle ? v->vehicle->forwardSpeed : 0.0f,
                                    ta.toString().c_str(), world.playerPmFlags());
                        iw2::game::Vec3 tp{}, tu{}, ey{};
                        if (world.playerVehicleSeat(tp, tu, ey))
                            std::printf("  seat tag %.1f %.1f %.1f up %.3f %.3f %.3f eye %.1f %.1f %.1f (eye-tag %.1f %.1f %.1f)\n", tp[0], tp[1], tp[2], tu[0], tu[1], tu[2],
                                        ey[0], ey[1], ey[2], ey[0] - tp[0], ey[1] - tp[1], ey[2] - tp[2]);
                        if (v->vehicle) std::printf("  velocity %.1f %.1f %.1f\n", v->vehicle->velocity[0], v->vehicle->velocity[1], v->vehicle->velocity[2]);
                    }
                    ++t;
                }
                world.setPlayerCommand(cmd);
            }
            if (killAxisAt >= 0 && f * 0.05f >= killAxisAt) { // IW2_KILL_AXIS=<s>: 100000 damage to every living axis actor
                killAxisAt = -1;
                int n = 0;
                for (const auto& ep : world.entities())
                    if (ep->isActor && !ep->obj->removed && ep->obj->get("health").asInt() > 0 && ep->obj->get("team").toString() == "axis") {
                        world.debugDamage(*ep, 100000);
                        ++n;
                    }
                std::printf("killed %d axis actors at %.1f s\n", n, f * 0.05f);
            }
            if (killVehiclesAt >= 0 && f * 0.05f >= killVehiclesAt) { // IW2_KILL_VEHICLES=<s>: 100000 damage to every vehicle
                killVehiclesAt = -1;
                killReportAt = f * 0.05f + 5.0f;
                int n = 0;
                for (const auto& ep : world.entities())
                    if (ep->vehicle && !ep->obj->removed) {
                        if (std::getenv("IW2_KILL_VERBOSE")) std::printf("  vehicle %d %s health %s\n", ep->number, ep->obj->get("model").toString().c_str(), ep->obj->get("health").toString().c_str());
                        world.debugDamage(*ep, 100000);
                        ++n;
                    }
                std::printf("killed %d vehicles at %.1f s\n", n, f * 0.05f);
            }
            if (combatSceneAt >= 0 && f * 0.05f >= combatSceneAt) { // IW2_COMBAT_SCENE=<s>: two actors of opposite teams fight, step log
                if (!sceneA) {
                    float best = 1e30f; // the closest living axis/allies pair
                    for (const auto& ea : world.entities()) {
                        if (!ea->isActor || ea->obj->removed || ea->obj->get("health").asInt() <= 0 || ea->obj->get("team").toString() != "axis") continue;
                        for (const auto& eb : world.entities()) {
                            if (!eb->isActor || eb->obj->removed || eb->obj->get("health").asInt() <= 0 || eb->obj->get("team").toString() != "allies" || eb->ai.stack[size_t(eb->ai.depth)] == 7) continue;
                            const auto oa = ea->obj->get("origin").asVector(), ob = eb->obj->get("origin").asVector();
                            const float d = (oa[0] - ob[0]) * (oa[0] - ob[0]) + (oa[1] - ob[1]) * (oa[1] - ob[1]) + (oa[2] - ob[2]) * (oa[2] - ob[2]);
                            if (d < best) { best = d; sceneA = ea.get(); sceneB = eb.get(); }
                        }
                    }
                    if (sceneA) std::printf("[scene] closest pair distance %.0f\n", std::sqrt(best));
                    // Search for an axis actor with a clear line to where B is placed (the shot must reach B).
                    if (sceneA && sceneB && std::getenv("IW2_SCENE_COVER")) { // cover scene: a cover node next to B, A in front of it
                        sceneCoverNode = world.debugCoverSetup(*sceneA, *sceneB);
                        std::printf("[scene] cover node %d (type %d)\n", sceneCoverNode, sceneCoverNode >= 0 ? world.nodes()[size_t(sceneCoverNode)].typeNum : 0);
                        if (sceneCoverNode < 0) sceneA = sceneB = nullptr;
                    } else if (sceneA && sceneB)
                        for (const auto& ea : world.entities()) {
                            if (!ea->isActor || ea->obj->removed || ea->obj->get("health").asInt() <= 0 || ea->obj->get("team").toString() != "axis") continue;
                            world.debugPlaceBefore(*sceneB, *ea);
                            if (world.debugClearShot(*ea, *sceneB)) { sceneA = ea.get(); break; }
                        }
                    if (sceneA && sceneB) {
                        if (sceneCoverNode < 0) world.debugPlaceBefore(*sceneB, *sceneA);
                        std::printf("[scene] B placed\n");
                        if (!std::getenv("IW2_SCENE_LETHAL")) sceneB->obj->set("health", iw2::script::Value(1000)); // survive to show the pain reaction
                        world.debugSetEnemy(*sceneA, sceneB);
                        world.debugSetEnemy(*sceneB, sceneA);
                        std::printf("[scene %.2f] A=#%d (axis) B=#%d (allies) now enemies\n", f * 0.05f, sceneA->number, sceneB->number);
                    } else { std::printf("[scene] no axis/allies actor pair\n"); combatSceneAt = -1; }
                }
                if (sceneA && sceneB && f % 6 == 0 && f * 0.05f < combatSceneAt + 3.0f && (sceneCoverNode >= 0 || (world.debugPlaceBefore(*sceneB, *sceneA), true))) std::printf("[scene %.2f] shot hit entity %d (shots %d hits %d)\n", f * 0.05f, world.debugShoot(*sceneA, *sceneB), world.stats.shots, world.stats.hits);
                if (sceneA && sceneB && f * 0.05f < combatSceneAt + 8.0f) {
                    for (auto* a : {sceneA, sceneB}) {
                        int planes = 0;
                        for (const auto& dp : a->dangerPlanes) planes += dp.timeMs != 0;
                        {
                            const auto ao = a->obj->get("origin").asVector();
                            float dn = -1;
                            if (sceneCoverNode >= 0) { const auto no = world.nodes()[size_t(sceneCoverNode)].obj->get("origin").asVector(); dn = std::sqrt((ao[0] - no[0]) * (ao[0] - no[0]) + (ao[1] - no[1]) * (ao[1] - no[1])); }
                            std::printf("[scene %.2f] #%d state %d sub %d hp %d planes %d pain %lld node %d distToCoverNode %.0f pos %.0f %.0f\n", f * 0.05f, a->number, a->ai.stack[size_t(a->ai.depth)], a->ai.substate, a->obj->get("health").asInt(), planes, (long long)a->ai.painStartMs, a->claimedNode, dn, ao[0], ao[1]);
                            if (std::getenv("IW2_COVER_LOG") && a->animScriptThread) std::printf("[scene %.2f]   anim thread: %s\n", f * 0.05f, world.vm().describeThread(a->animScriptThread).c_str());
                            if (std::getenv("IW2_COVER_LOG") && a == sceneB && a->anim && f % 20 == 0) std::printf("%s", a->anim->debugString().c_str());
                        }
                    }
                } else if (sceneA) combatSceneAt = -1;
            }
            if (const char* ts = std::getenv("IW2_TRAVERSE_SCENE")) { // IW2_TRAVERSE_SCENE=<s>[,<pair index>]: an actor crosses a negotiation pair
                static iw2::game::Entity* tActor = nullptr;
                static int tBegin = -1, tEnd = -1;
                static bool tDone = false;
                const float tAt = float(std::atof(ts));
                if (!tDone && f * 0.05f >= tAt) {
                    tDone = true;
                    const char* comma = std::strchr(ts, ',');
                    const int which = comma ? std::atoi(comma + 1) : 0;
                    for (const auto& ep : world.entities())
                        if (!tActor && ep->isActor && !ep->obj->removed && ep->obj->get("health").asInt() > 0 && ep->ai.stack[size_t(ep->ai.depth)] != 7) tActor = ep.get();
                    if (tActor) tBegin = world.debugTraversalSetup(*tActor, which, tEnd);
                    if (tBegin < 0) { std::printf("[trav] no pair/actor\n"); tActor = nullptr; }
                    else std::printf("[trav] actor #%d from begin %d (%s) end %d, goal %s, begin at %s end at %s\n", tActor->number, tBegin, world.nodes()[size_t(tBegin)].obj->get("animscript").toString().c_str(), tEnd, tActor->obj->get("$goalpos").toString().c_str(), world.nodes()[size_t(tBegin)].obj->get("origin").toString().c_str(), world.nodes()[size_t(tEnd)].obj->get("origin").toString().c_str());
                }
                static iw2::script::Value tGoal;
                if (tActor && !tGoal.isDefined()) tGoal = tActor->obj->get("$goalpos");
                if (tActor && f * 0.05f < tAt + 40.0f) { tActor->obj->set("$goalpos", tGoal); tActor->obj->set("enemy", iw2::script::Value()); } // the map scripts would send it elsewhere or into combat
                if (tActor && f % (std::getenv("IW2_TRAVERSE_EVERY") ? std::atoi(std::getenv("IW2_TRAVERSE_EVERY")) : 10) == 0 && f * 0.05f < tAt + 40.0f) {
                    const auto ao = tActor->obj->get("origin").asVector(), eo = world.nodes()[size_t(tEnd)].obj->get("origin").asVector();
                    std::printf("[trav %.1f] state %d sub %d goal %s script %s path %d trav %d flags %x stopsoon %lld pos %.0f %.0f %.0f distEnd %.0f\n", f * 0.05f, tActor->ai.stack[size_t(tActor->ai.depth)], tActor->ai.substate, tActor->obj->get("$goalpos").toString().c_str(), tActor->animScript.c_str(), tActor->path.count, tActor->path.traversal, tActor->path.flags, (long long)tActor->ai.stopSoonMs, ao[0], ao[1], ao[2], std::sqrt((ao[0] - eo[0]) * (ao[0] - eo[0]) + (ao[1] - eo[1]) * (ao[1] - eo[1])));
                }
            }
            if (const char* fs = std::getenv("IW2_FOLLOW_SCENE")) { // IW2_FOLLOW_SCENE=<s>: a path-walking actor bumps a second one placed 20 units ahead
                static iw2::game::Entity *fA = nullptr, *fB = nullptr;
                static bool fDone = false;
                static iw2::game::Vec3 fPin{};
                const float fAt = float(std::atof(fs));
                if (!fDone && f * 0.05f >= fAt) {
                    for (const auto& ep : world.entities())
                        if (!fA && ep->isActor && !ep->obj->removed && ep->obj->get("health").asInt() > 0 && ep->path.count > 1 && ep->ai.stack[size_t(ep->ai.depth)] != 7) fA = ep.get();
                    if (fA) {
                        for (const auto& ep : world.entities())
                            if (!fB && ep.get() != fA && ep->isActor && !ep->obj->removed && ep->obj->get("health").asInt() > 0) fB = ep.get();
                        if (fB) {
                            const auto ao = fA->obj->get("origin").asVector();
                            fB->obj->set("origin", iw2::script::Value(iw2::game::Vec3{ao[0] + fA->path.lookDir[0] * 20.0f, ao[1] + fA->path.lookDir[1] * 20.0f, ao[2]}));
                            fDone = true;
                            fA->ai.noPush = true; // the clip mask 0x2820011 holds the actor bodies (0x2000000), 0x820011 does not
                            fPin = iw2::game::Vec3{ao[0] + fA->path.lookDir[0] * 20.0f, ao[1] + fA->path.lookDir[1] * 20.0f, ao[2]};
                            std::printf("[follow] walker #%d bumps #%d placed 20 units ahead\n", fA->number, fB->number);
                        }
                    }
                    if (!fDone && f * 0.05f > fAt + 30.0f) fDone = true;
                }
                if (fA && fB && fDone && f * 0.05f < fAt + 20.0f) { fB->obj->set("origin", iw2::script::Value(fPin)); fB->obj->set("$goalpos", iw2::script::Value()); }
                // Actor bodies (contents 0x4000) are not in the actor clip mask 0x2820011, so no trace ever hits another actor and the
                // bump link (0x501c8b) cannot fire here: the link is forced one second after the placement to exercise the followed branch.
                if (fA && fB && fDone && f * 0.05f >= fAt + 1.0f && f * 0.05f < fAt + 1.0f + 0.05f) {
                    const auto ao = fA->obj->get("origin").asVector();
                    fPin = iw2::game::Vec3{ao[0] + fA->path.lookDir[0] * 33.0f, ao[1] + fA->path.lookDir[1] * 33.0f, ao[2]}; // between 30 and 37.5 units
                    fA->ai.followed = fB;
                }
                if (fA && fB && f * 0.05f < fAt + 20.0f && f % 5 == 0) {
                    const auto ao = fA->obj->get("origin").asVector(), bo = fB->obj->get("origin").asVector();
                    std::printf("[follow %.2f] A#%d pos %.0f %.0f v %.0f path %d followed %d bumped %d | B#%d pos %.0f %.0f path %d followed %d | links/releases %d/%d\n", f * 0.05f, fA->number, ao[0], ao[1], std::sqrt(fA->velocity[0] * fA->velocity[0] + fA->velocity[1] * fA->velocity[1]), fA->path.count, fA->ai.followed ? fA->ai.followed->number : -1, fA->ai.bumpedEnt, fB->number, bo[0], bo[1], fB->path.count, fB->ai.followed ? fB->ai.followed->number : -1, world.stats.followLinks, world.stats.followReleases);
                }
            }
            if (const char* tr = std::getenv("IW2_ACTOR_TRACE")) { // IW2_ACTOR_TRACE=<entity number>[,<from s>[,<every n frames>]]: state/goal/path of one actor
                int from = 0, every = 20;
                if (const char* c1 = std::strchr(tr, ',')) { from = std::atoi(c1 + 1); if (const char* c2 = std::strchr(c1 + 1, ',')) every = std::max(1, std::atoi(c2 + 1)); }
                if (f * 0.05f >= float(from) && f % every == 0)
                    for (const auto& ep : world.entities())
                        if (ep->isActor && ep->number == std::atoi(tr)) {
                            const auto ao = ep->obj->get("origin").asVector();
                            { const auto av = ep->obj->get("angles"); const auto dv = ep->obj->get("desiredangle"); std::printf("[atrace %.1f] state %d sub %d goal %s script %s path %d trav %d flags %x stopsoon %lld pos %.0f %.0f %.0f yaw %.4f desired %.1f facing %d orient %d animmode %d\n", f * 0.05f, ep->ai.stack[size_t(ep->ai.depth)], ep->ai.substate, ep->obj->get("$goalpos").toString().c_str(), ep->animScript.c_str(), ep->path.count, ep->path.traversal, ep->path.flags, (long long)ep->ai.stopSoonMs, ao[0], ao[1], ao[2], av.isVector() ? av.asVector()[1] : 0.0f, dv.isNumber() ? dv.asFloat() : 0.0f, ep->ai.facing, ep->ai.orient, ep->ai.animMode); }
                            { // the current enemy: entity number, distance and whether the eye-to-eye line is clear
                                bool seen = false;
                                const auto en = world.debugEnemy(*ep, &seen);
                                if (en && en->obj->get("origin").isVector()) {
                                    const auto eo = en->obj->get("origin").asVector();
                                    std::printf("  enemy #%d %s dist %.0f sight %d\n", en->number, en->classname.c_str(), std::sqrt((eo[0] - ao[0]) * (eo[0] - ao[0]) + (eo[1] - ao[1]) * (eo[1] - ao[1]) + (eo[2] - ao[2]) * (eo[2] - ao[2])), seen ? 1 : 0);
                                } else
                                    std::printf("  enemy none\n");
                            }
                            if (std::getenv("IW2_ACTOR_TRACE_THREADS")) { // the actor's script threads and animation nodes
                                for (const auto& d : world.vm().describeThreadsOf(ep->obj, true))
                                    if (d.find("battlechatter") == std::string::npos && d.find("coldbreath") == std::string::npos) std::printf("    thread %s\n", d.c_str());
                                if (ep->anim) std::printf("%s", ep->anim->debugString().c_str());
                            }
                            if (std::getenv("IW2_ACTOR_TRACE_LINKS")) // links of every path point's node: node (distance)
                                for (int i = 0; i < ep->path.count; ++i) if (ep->path.pts[size_t(i)].node >= 0) {
                                    std::printf("    links of %d:", ep->path.pts[size_t(i)].node);
                                    for (const auto& l : world.paths().links(size_t(ep->path.pts[size_t(i)].node))) std::printf(" %d(%.0f)", int(l.target), l.distance);
                                    std::printf("\n");
                                }
                            if (ep->anim) { const auto d = ep->anim->delta(ep->ai.animDeltaGoalWeights); std::printf("    animdelta %.2f %.2f %.2f groundEnt %d look %.2f %.2f dist %.1f budget %.0f plan %lld lookIdx %d\n", d.trans[0], d.trans[1], d.trans[2], int(ep->ai.groundEnt), ep->path.lookDir[0], ep->path.lookDir[1], ep->path.lookDist, ep->path.budget, (long long)ep->path.planMs, ep->path.lookIndex); }
                            for (int i = 0; i < ep->path.count; ++i) std::printf("    pt %d node %d (%.0f %.0f %.0f)\n", i, ep->path.pts[size_t(i)].node, ep->path.pts[size_t(i)].pos[0], ep->path.pts[size_t(i)].pos[1], ep->path.pts[size_t(i)].pos[2]);
                        }
            }
            if (touchTestAt >= 0 && f * 0.05f >= touchTestAt) { // IW2_TOUCH_TEST=<s> / IW2_ROCKET_TEST=<s>
                const bool rocket = touchTestIsRocket;
                touchTestAt = -1;
                auto* pl = world.player();
                if (std::getenv("IW2_TEST_ACTOR")) { // target the first living actor instead of the player
                    pl = nullptr;
                    for (const auto& ep : world.entities())
                        if (!pl && ep->isActor && !ep->obj->removed && ep->obj->get("health").asInt() > 0) pl = ep.get();
                }
                if (std::getenv("IW2_TEST_MOVER")) { // target the first script_model: take-damage on (setcandamage), health 100
                    pl = nullptr;
                    for (const auto& ep : world.entities())
                        if (!pl && ep->classname == "script_model" && !ep->obj->removed && ep->obj->get("origin").isVector()) pl = ep.get();
                    if (pl) { pl->obj->set("$takedamage", iw2::script::Value(true)); pl->obj->set("health", iw2::script::Value(int32_t(100))); }
                }
                decltype(world.player()) veh = nullptr;
                for (const auto& ep : world.entities())
                    if (!veh && ep->vehicle && ep->vehicle->info && !ep->obj->removed && (rocket || ep->vehicle->info->collisionDamage > 0)) veh = ep.get();
                if (!pl || !veh) {
                    std::printf("touch/rocket test: no player or suitable vehicle\n");
                } else {
                    touchTarget = pl;
                    touchBefore = pl->obj->get("health").asInt();
                    if (rocket) world.debugVehicleRocket(*veh, *pl);
                    else world.debugVehicleTouch(*veh, *pl);
                    touchReportAt = f * 0.05f + (rocket ? 3.0f : 0.0f);
                    std::printf("%s test at %.1f s on vehicle %d (%s, collisionDamage %g, collisionSpeed %g), player health %d\n", rocket ? "rocket" : "touch", f * 0.05f, veh->number, veh->vehicle->info->name.c_str(), veh->vehicle->info->collisionDamage, veh->vehicle->info->collisionSpeed, touchBefore);
                }
            }
            if (touchReportAt >= 0 && f * 0.05f >= touchReportAt) {
                touchReportAt = -1;
                std::printf("target health %d -> %d\n", touchBefore, touchTarget->obj->get("health").asInt());
            }
            if (fireVehiclesAt >= 0 && f * 0.05f >= fireVehiclesAt) { // IW2_FIRE_VEHICLES=<s>: "turret_fire" on every vehicle
                fireVehiclesAt = -1;
                int n = 0;
                for (const auto& ep : world.entities())
                    if (ep->vehicle && !ep->obj->removed) {
                        world.vm().notify(ep->obj, "turret_fire", {});
                        ++n;
                    }
                std::printf("turret_fire sent to %d vehicles at %.1f s (rockets so far %d, bullets %d)\n", n, f * 0.05f, world.stats.rockets, world.stats.shots);
                fireVehiclesReportAt = f * 0.05f + 3.0f;
            }
            if (fireVehiclesReportAt >= 0 && f * 0.05f >= fireVehiclesReportAt) {
                fireVehiclesReportAt = -1;
                std::printf("3 s after turret_fire: rockets %d, bullets %d, bullet hits %d\n", world.stats.rockets, world.stats.shots, world.stats.hits);
            }
            if (killReportAt >= 0 && f * 0.05f >= killReportAt) { // 5 s after IW2_KILL_VEHICLES: how many became corpses
                killReportAt = -1;
                int corpses = 0, alive = 0;
                for (const auto& ep : world.entities()) {
                    if (ep->obj->removed) continue;
                    if (ep->classname == "script_vehicle_corpse") ++corpses;
                    else if (ep->vehicle) { ++alive; std::printf("  survivor #%d model %s targetname %s health %s player vehicle %d\n", ep->number, ep->obj->get("model").toString().c_str(), ep->obj->get("targetname").toString().c_str(), ep->obj->get("health").toString().c_str(), int(world.vm().level()->get("playervehicle").isObject() && world.vm().level()->get("playervehicle").asObject() == ep->obj)); }
                }
                std::printf("vehicles: %d corpses, %d still script_vehicle\n", corpses, alive);
            }
            for (auto it = levelCalls.begin(); it != levelCalls.end();)
                if (f * 0.05f >= it->t) {
                    // "func=a,b": the comma-separated string arguments are passed to the thread (e.g. maps/_utility.gsc flag_set=move_out)
                    std::string fn = it->func;
                    std::vector<iw2::script::Value> callArgs;
                    if (const auto eq = fn.find('='); eq != std::string::npos) {
                        std::string rest = fn.substr(eq + 1);
                        fn.resize(eq);
                        for (size_t b = 0; b <= rest.size();) {
                            const size_t c = std::min(rest.find(',', b), rest.size());
                            const std::string arg = rest.substr(b, c - b);
                            // "@name": the level field of that name (e.g. maps/_artillery.gsc SetRadioMan=@macgregor)
                            if (!arg.empty() && arg[0] == '@') callArgs.push_back(world.vm().level()->get(arg.substr(1)));
                            else callArgs.emplace_back(arg);
                            b = c + 1;
                        }
                    }
                    world.vm().start(it->file, fn, callArgs, iw2::script::Value(world.vm().level()));
                    it = levelCalls.erase(it);
                } else {
                    ++it;
                }
            for (auto it = levelNotifies.begin(); it != levelNotifies.end();)
                if (f * 0.05f >= it->first) {
                    world.vm().notify(world.vm().level(), it->second, {});
                    it = levelNotifies.erase(it);
                } else {
                    ++it;
                }
            if (!playerPath.empty() && world.player()) {
                const float t = f * 0.05f;
                size_t k = 0;
                while (k + 1 < playerPath.size() && playerPath[k + 1].first <= t) ++k;
                if (t >= playerPath[k].first) {
                    iw2::game::Vec3 p = playerPath[k].second;
                    if (k + 1 < playerPath.size()) {
                        const float u = (t - playerPath[k].first) / (playerPath[k + 1].first - playerPath[k].first);
                        for (int c = 0; c < 3; ++c) p[c] += (playerPath[k + 1].second[c] - p[c]) * u;
                    }
                    world.setPlayerOrigin(p, world.player()->obj->get("angles").asVector());
                }
            }
            if (!playerLooks.empty() && world.player()) {
                // --player-look: the view angles (yaw,pitch) from T on; the use key and the commands read them.
                for (const auto& l : playerLooks)
                    if (f * 0.05f >= l.first) {
                        playerLookAngles = {l.second[1], l.second[0], 0};
                        world.player()->obj->set("angles", iw2::script::Value(iw2::script::Vec3{l.second[1], l.second[0], 0}));
                    }
                iw2::game::World::PlayerCommand pc;
                for (const auto& a : playerAds)
                    if (f * 0.05f >= a.first) pc.adsFrac = a.second;
                pc.viewAngles = playerLookAngles;
                world.setPlayerCommand(pc);
            }
            for (auto it = playerFires.begin(); it != playerFires.end();)
                if (world.player() && f * 0.05f >= it->first) {
                    // --player-fire: one bullet from the eye along yaw,pitch.
                    const float yaw = it->second[0] * 3.14159265f / 180.0f, pitch = it->second[1] * 3.14159265f / 180.0f;
                    const auto o = world.player()->obj->get("origin").asVector();
                    const iw2::script::Vec3 eye{o[0], o[1], o[2] + 60.0f};
                    const iw2::script::Vec3 dir{std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch)};
                    const int before = world.stats.hits;
                    world.playerFire(eye, dir);
                    std::printf("player fired at %.2f s yaw %.0f pitch %.0f: hits %d\n", f * 0.05f, it->second[0], it->second[1], world.stats.hits - before);
                    it = playerFires.erase(it);
                } else {
                    ++it;
                }
            for (auto it = playerWeapons.begin(); it != playerWeapons.end();)
                if (world.player() && f * 0.05f >= it->first) {
                    world.player()->obj->set("$weapon", iw2::script::Value(it->second));
                    it = playerWeapons.erase(it);
                } else {
                    ++it;
                }
            for (auto it = playerMelees.begin(); it != playerMelees.end();)
                if (world.player() && f * 0.05f >= it->first) {
                    const auto o = world.player()->obj->get("origin").asVector();
                    const iw2::script::Vec3 eye{o[0], o[1], o[2] + 60.0f};
                    const float dx = it->second[0] - eye[0], dy = it->second[1] - eye[1], dz = it->second[2] - eye[2];
                    const float yaw = std::atan2(dy, dx) * 180.0f / 3.14159265f;
                    const float pitch = -std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * 180.0f / 3.14159265f;
                    const int before = world.stats.hits;
                    world.playerMelee(eye, iw2::script::Vec3{pitch, yaw, 0});
                    std::printf("player meleed at %.2f s toward %.0f,%.0f,%.0f: hits %d\n", f * 0.05f, it->second[0], it->second[1], it->second[2], world.stats.hits - before);
                    it = playerMelees.erase(it);
                } else {
                    ++it;
                }
            for (auto it = playerThrows.begin(); it != playerThrows.end();)
                if (world.player() && f * 0.05f >= it->first) {
                    // autoplay throw: the offhand grenade from the eye along yaw,pitch (what PM_Weapon's OffhandThrow event calls)
                    const auto& inv = world.inventory(*world.player());
                    const auto o = world.player()->obj->get("origin").asVector();
                    const int before = world.stats.grenades;
                    if (!inv.offhand.empty()) world.playerThrowGrenade(inv.offhand, iw2::game::Vec3{o[0], o[1], o[2] + 60.0f}, iw2::game::Vec3{it->second[1], it->second[0], 0}, iw2::game::Vec3{0, 0, 0});
                    std::printf("player threw %s at %.2f s yaw %.0f pitch %.0f: grenades %d\n", inv.offhand.c_str(), f * 0.05f, it->second[0], it->second[1], world.stats.grenades - before);
                    it = playerThrows.erase(it);
                } else ++it;
            for (auto it = playerFireAts.begin(); it != playerFireAts.end();)
                if (world.player() && f * 0.05f >= it->first) {
                    const auto o = world.player()->obj->get("origin").asVector();
                    const iw2::script::Vec3 eye{o[0], o[1], o[2] + 60.0f};
                    iw2::script::Vec3 dir{it->second[0] - eye[0], it->second[1] - eye[1], it->second[2] - eye[2]};
                    const float l = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
                    for (auto& c : dir) c /= l;
                    const int before = world.stats.hits;
                    world.playerFire(eye, dir);
                    std::printf("player fired at %.2f s at %.0f,%.0f,%.0f: hits %d\n", f * 0.05f, it->second[0], it->second[1], it->second[2], world.stats.hits - before);
                    it = playerFireAts.erase(it);
                } else {
                    ++it;
                }
            if (!playerUses.empty() && world.player()) {
                // --player-use: the use key (buttons 0x28 pressed) for one frame, looking along yaw,pitch.
                iw2::game::World::PlayerCommand pc;
                for (const auto& a : playerAds)
                    if (f * 0.05f >= a.first) pc.adsFrac = a.second;
                pc.viewAngles = playerLookAngles;
                const float t = f * 0.05f;
                for (const auto& u : playerUses)
                    if (t >= u.first) {
                        pc.viewAngles = {u.second[1], u.second[0], 0};
                        pc.buttons = t < u.first + 0.05f ? 0x28u : 0u;
                    }
                world.setPlayerCommand(pc);
            }
            if (driving && world.player()) { // autoplay vehicle controller (overrides the look / use commands of this frame)
                const iw2::game::Entity* v = nullptr;
                for (const auto& e : world.entities())
                    if (e->number == world.player()->usingVehicle) v = e.get();
                const float t = f * 0.05f;
                if (!v || world.player()->usingVehicle < 0 || t > driveUntilT + 10.0f) {
                    driving = false;
                } else {
                    const auto o = v->obj->get("origin").asVector();
                    // Follow mode (after getting stuck twice on a straight drive): the target is the nearest allied vehicle that is moving;
                    // the squad's path knows the way through the canyon (88ridge "follow the tank squad", libya's formation).
                    iw2::game::Vec3 goal = driveTarget;
                    bool following = false;
                    if (driveFollow) {
                        float bd = 0;
                        for (const auto& e : world.entities()) {
                            if (!e->vehicle || e->obj->removed || e.get() == v) continue;
                            const auto tm = e->obj->get("script_team"), tm2 = e->obj->get("team");
                            if (!((tm.isString() && tm.asString() == "allies") || (tm2.isString() && tm2.asString() == "allies"))) continue;
                            const auto eo = e->obj->get("origin").asVector();
                            const auto it = vehicleLastPos.find(e->number);
                            const bool moving = it == vehicleLastPos.end() || std::fabs(it->second[0] - eo[0]) + std::fabs(it->second[1] - eo[1]) > 1.0f;
                            if (f % 20 == 0) vehicleLastPos[e->number] = eo;
                            if (!moving) continue;
                            const float d = std::sqrt((eo[0] - o[0]) * (eo[0] - o[0]) + (eo[1] - o[1]) * (eo[1] - o[1]));
                            if (!following || d < bd) { following = true; bd = d; goal = eo; }
                        }
                    }
                    const float dx = goal[0] - o[0], dy = goal[1] - o[1];
                    const float dist = std::sqrt(dx * dx + dy * dy);
                    iw2::game::World::PlayerCommand cmd;
                    cmd.viewAngles = {0, std::atan2(dy, dx) * 180.0f / 3.14159265f, 0};
                    if (std::getenv("IW2_AUTOPLAY_DEBUG") && f % 100 == 0) // debug: the driven vehicle every 5 s
                        std::printf("[autoplay %.2f]   vehicle #%d at %.0f,%.0f,%.0f dist %.0f to %.0f,%.0f\n", t, v->number, o[0], o[1], o[2], dist, driveTarget[0], driveTarget[1]);
                    if (following && dist < 400.0f) {
                        world.setPlayerCommand(cmd); // close behind the squad: wait for it to move on
                    } else if (dist < 150.0f) {
                        driving = false; // arrived: stop (the trigger test uses the player's box at tag_player)
                    } else if (t < unstickUntil) {
                        // Stuck against something: back up for 3 s with the hull turned 70 degrees to one side (alternating), then retry.
                        cmd.forward = -127;
                        cmd.viewAngles[1] += unstickSide * 70.0f;
                        cmd.buttons |= 0x400;
                    } else {
                        const float moved = std::sqrt((o[0] - lastDrivePos[0]) * (o[0] - lastDrivePos[0]) + (o[1] - lastDrivePos[1]) * (o[1] - lastDrivePos[1]));
                        if (f % 40 == 0) { // every 2 s: less than 40 units of progress at full throttle = stuck
                            if (moved < 40.0f && t > driveStartT + 3.0f) {
                                unstickUntil = t + 3.0f;
                                unstickSide = -unstickSide;
                                if (++stuckCount >= 2 && !driveFollow) {
                                    driveFollow = true;
                                    char hb[64];
                                    std::snprintf(hb, sizeof hb, "[autoplay %.2f] ", t);
                                    autoplayLog.push_back(hb + std::string("  stuck twice: following the allied vehicles from now on"));
                                    std::cout << autoplayLog.back() << "\n";
                                }
                                if (std::getenv("IW2_AUTOPLAY_DEBUG")) std::printf("[autoplay %.2f]   vehicle #%d stuck at %.0f,%.0f: backing up\n", t, v->number, o[0], o[1]);
                            }
                            lastDrivePos = o;
                        }
                        cmd.forward = 127;
                        cmd.buttons |= 0x400; // the hull turns toward the view
                    }
                    world.setPlayerCommand(cmd);
                }
            }
            if (pmove && world.player()) {
                if (!pmoveInit) {
                    const auto o = world.player()->obj->get("origin").asVector();
                    pmoveState.origin = {o[0], o[1], o[2] + 8.0f};
                    pmoveInit = true;
                }
                iw2::game::MoveParams mp;
                mp.passEntity = world.player()->number;
                iw2::game::PlayerInput in;
                in.yaw = world.player()->obj->get("angles").asVector()[1];
                if (std::getenv("IW2_PMOVE_FORWARD")) in.forward = 1; // walk ahead to make footstep noise
                // IW2_PMOVE_JUMP=1: hold jump for 0.1 s every 1.5 s (landing / footstep event sounds via applyPlayerEvent).
                if (std::getenv("IW2_PMOVE_JUMP")) in.jump = world.timeMs() % 1500 < 100;
                for (int k = 0; k < 3; ++k) iw2::game::playerMove(world.collision(), pmoveState, in, 1.0f / 60.0f, mp);
                for (; pmoveEventsDone < pmoveState.eventSeq; ++pmoveEventsDone) // as iw2view: the step's events, last 4 kept
                    if (pmoveState.eventSeq - pmoveEventsDone <= 4)
                        world.applyPlayerEvent(pmoveState.events[pmoveEventsDone & 3], pmoveState.eventParms[pmoveEventsDone & 3]);
                world.setPlayerOrigin({pmoveState.origin[0], pmoveState.origin[1], pmoveState.origin[2]}, world.player()->obj->get("angles").asVector());
                world.playerPmEvents(pmoveState.eventSeq, pmoveState.events, pmoveState.stance == iw2::game::Stance::Crouch);
            }
            std::map<const iw2::game::Entity*, iw2::script::Vec3> before;
            if (moveStats)
                for (const auto& e : world.entities())
                    if (e->isActor && !e->obj->removed && e->path.count > 0 && e->ai.animMode == 1 && e->ai.movemode >= 2)
                        before[e.get()] = e->obj->get("origin").asVector();
            for (auto it = saveAts.begin(); it != saveAts.end();)
                if (world.timeMs() >= int64_t(it->first * 1000.0f)) {
                    world.queueSave(it->second, "iw2game --save-at", "$default", 0, 6);
                    it = saveAts.erase(it);
                } else ++it;
            if (endLevelAt >= 0 && !endLevelDone && world.timeMs() >= int64_t(endLevelAt * 1000.0)) {
                endLevelDone = true;
                world.vm().start("maps/_endmission.gsc", "nextmission", {}, iw2::script::Value(world.vm().level()));
            }
            world.frame();
            // IW2_STATE_HASH=1: per frame, a hash of every entity's number, origin, angles and health and the live script thread count
            // (two runs with the same seed must print the same lines; the first differing line is the first divergent frame).
            if (static const bool stateHash = std::getenv("IW2_STATE_HASH") != nullptr; stateHash) {
                uint64_t h = 1469598103934665603ull;
                auto mix = [&](const void* p, size_t n) { for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const unsigned char*>(p)[i]) * 1099511628211ull; };
                for (const auto& ep : world.entities()) {
                    if (!ep || !ep->obj || ep->obj->removed) continue;
                    mix(&ep->number, sizeof ep->number);
                    for (const char* k : {"origin", "angles"})
                        if (const auto v = ep->obj->get(k); v.isVector()) { const auto a = v.asVector(); mix(&a, sizeof a); }
                    const std::string hp = ep->obj->get("health").toString();
                    mix(hp.data(), hp.size());
                }
                const size_t threads = world.vm().liveThreadCount();
                mix(&threads, sizeof threads);
                std::printf("statehash %lld %016llx threads %zu\n", (long long)world.timeMs(), (unsigned long long)h, threads);
            }
            // IW2_FACE_TRACE=1: per frame, every entity with a jaw bone whose face nodes are active or whose jaw moved since the frame before
            // (docs/spec/facial.md): the tree pose of the jaw against the head, the server pose, the lip gap and the talking nodes.
            if (static const bool faceTrace = std::getenv("IW2_FACE_TRACE") != nullptr; faceTrace) {
                static std::map<int, std::array<float, 4>> lastJaw;
                for (const auto& ep : world.entities()) {
                    if (!ep || !ep->obj || ep->obj->removed || !ep->anim) continue;
                    iw2::game::World::FaceSample fs;
                    if (!world.debugFaceSample(*ep, fs)) continue;
                    const std::array<float, 4> j{fs.jawTree.x, fs.jawTree.y, fs.jawTree.z, fs.jawTree.w};
                    const auto it = lastJaw.find(ep->number);
                    const bool moved = it != lastJaw.end() && (std::abs(it->second[0] - j[0]) + std::abs(it->second[1] - j[1]) + std::abs(it->second[2] - j[2]) + std::abs(it->second[3] - j[3])) > 1e-4f;
                    lastJaw[ep->number] = j;
                    if (!moved && fs.talk == 0 && fs.lookStraight == 0) continue;
                    std::printf("facetrace t=%lld ent=%d animname=%s talk=%.3f look=%.3f jawTree=%.4f,%.4f,%.4f,%.4f gap=%.4f jawServer=%.4f,%.4f,%.4f,%.4f gapServer=%.4f eyeRot=%.4f eyePos=%.4f nodes=[%s]\n",
                                static_cast<long long>(world.timeMs()), ep->number, ep->obj->get("animname").toString().c_str(), double(fs.talk), double(fs.lookStraight),
                                double(fs.jawTree.x), double(fs.jawTree.y), double(fs.jawTree.z), double(fs.jawTree.w), double(fs.mouthGap),
                                double(fs.jawServer.x), double(fs.jawServer.y), double(fs.jawServer.z), double(fs.jawServer.w), double(fs.mouthGapServer), double(fs.eyeRotDelta), double(fs.eyePosDelta), fs.nodes.c_str());
                }
            }
            if (mixer) { // advance the unheard mixer by one 50 ms frame so finished voices leave their slots
                if (const auto* pl = world.player()) {
                    const auto o = pl->obj->get("origin").asVector();
                    mixer->setListener({o[0], o[1], o[2]}, {1, 0, 0}, {0, -1, 0});
                }
                static std::vector<float> mixBuf(2205 * 2);
                mixer->mix(mixBuf.data(), 2205);
                if (soundLog && f % 20 == 0) std::cout << "[sound " << world.timeMs() << "ms] mixer voices " << mixer->active() << "\n";
                if (soundLog && f % 200 == 0) for (const auto& d : mixer->describeVoices()) std::cout << "    voice " << d << "\n";
            }
            if (auto ch = world.takeDueLevelChange()) { // 0x4d9f90: the change falls due (iw2game does not load the next map)
                lastChange = ch;
                if (!carryOut.empty() && !carryWritten && ch->persistent && world.player()) {
                    if (auto cp = world.carriedPlayerState()) {
                        std::ofstream cof(carryOut);
                        cof << iw2::game::serializeCarried(*cp);
                        carryWritten = true;
                    }
                }
                std::cout << "[" << world.timeMs() << " ms] level change to " << ch->map << (ch->persistent ? " (persistent)" : "")
                          << (ch->victoryScreen ? ": openvictoryscreen, nextlevel loads it" : ch->failed ? " (failed)" : "") << "\n";
            }
            writeSaves();
            if (carriedIn && !inventoryChecked && inventoryCheckSecs >= 0 && world.player() && world.timeMs() >= int64_t(inventoryCheckSecs * 1000)) {
                inventoryChecked = true;
                const auto& inv = world.inventory(*world.player());
                const auto d = iw2::game::diffInventory(carriedIn->inventory, carriedIn->weapon, inv, world.player()->obj->get("$weapon").toString());
                const auto v = iw2::game::judgeInventory(carriedIn->inventory, d, world.loadoutLog);
                inventoryLost = int(d.lost.size());
                inventoryUnexplained = int(v.unexplainedLost.size());
                inventoryLines = iw2::game::formatInventoryReport(d, v, world.loadoutLog);
                std::cout << "[inventory " << world.timeMs() << " ms] carried in vs now:\n";
                for (const auto& l : inventoryLines) std::cout << "    " << l << "\n";
            }
            for (int i = 0; i < 16; ++i) {
                if (world.objectives()[size_t(i)].state != objStates[size_t(i)]) {
                    objStates[size_t(i)] = world.objectives()[size_t(i)].state;
                    lastProgressT = f * 0.05f;
                }
                const int st = world.objectives()[size_t(i)].state;
                for (int n = 0; n < 8; ++n) {
                    const auto& p = world.objectives()[size_t(i)].positions[size_t(n)];
                    const auto q = objPositions[size_t(i)][size_t(n)]; // by value: printed after objPositions is updated
                    if (p == q) continue;
                    objPositions[size_t(i)][size_t(n)] = p;
                    if ((st == 1 || st == 4) && p[0] == 0 && p[1] == 0 && p[2] == 0) {
                        char buf[96];
                        std::snprintf(buf, sizeof buf, "%.2f objective %i position %i (%.0f, %.0f, %.0f) -> 0,0,0 while state %i",
                                      world.timeMs() / 1000.0f, i, n, double(q[0]), double(q[1]), double(q[2]), st);
                        zeroPositionLines.push_back(buf);
                    }
                }
            }
            if ((autoplay || endLevelAt >= 0) && lastChange) break; // the level ends (victory screen, load, mission failed): nothing more to follow
            if (lastProgressT != lastSeenProgressT) { lastSeenProgressT = lastProgressT; actionsSinceProgress = 0; }
            if (autoplay && world.player() && f % 40 == 0) // when each "death" wait first showed up (the kill gate takes the oldest wave first)
                for (const auto& w : world.vm().waiters())
                    if (w.event == "death") deathSeen.note(w.object, f * 0.05f);
            if (autoplay && world.player() && f * 0.05f - std::max(lastProgressT, lastActionT) >= stallSecs) {
                const float t = f * 0.05f;
                char head[64];
                std::snprintf(head, sizeof head, "[autoplay %.2f] ", t);
                const auto waiters = world.vm().waiters();
                const auto po = world.player()->obj->get("origin").asVector();
                // Walking distance over the AI path graph (nearest usable nodes, A*, leg lengths) so the chase follows the level's
                // route order rather than straight lines through walls; unreachable or node-less: straight-line distance x4.
                const auto& graph = world.paths();
                const auto nearestNode = [&](const iw2::game::Vec3& p) {
                    int best = -1;
                    float bd = 0;
                    for (size_t i = 0; i < graph.size() && i < world.nodes().size(); ++i) {
                        if (world.nodes()[i].typeNum == 0 || graph.links(i).empty()) continue;
                        const auto& q = graph.position(i);
                        const float d = (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]) + (q[2] - p[2]) * (q[2] - p[2]) * 4;
                        if (best < 0 || d < bd) { best = int(i); bd = d; }
                    }
                    return best;
                };
                int playerNode = nearestNode(po); // re-chosen below when lethal triggers are around (the leg to it must not cross one)
                // The current objective's marker (state 4, first position): a player follows it, so candidates near it come first.
                bool haveObj = false;
                iw2::game::Vec3 objPos{};
                for (const auto& ob : world.objectives())
                    if (ob.state == 4 && (ob.positions[0][0] != 0 || ob.positions[0][1] != 0 || ob.positions[0][2] != 0)) { objPos = ob.positions[0]; haveObj = true; break; }
                const auto objWeight = [&](const iw2::game::Vec3& c) {
                    if (!haveObj) return 0.0f;
                    return 0.5f * std::sqrt((c[0] - objPos[0]) * (c[0] - objPos[0]) + (c[1] - objPos[1]) * (c[1] - objPos[1]) + (c[2] - objPos[2]) * (c[2] - objPos[2]));
                };
                std::vector<int> bestRoute; // the node route to the chosen trigger (empty: straight line)
                std::vector<iw2::game::Entity*> forbidden; // kill / minefield triggers (skip list): never entered, routes through them are refused
                // Pre-pass: the lethal triggers (kill-player / minefield / desertion waiters), so that routes can avoid them.
                for (const auto& w : waiters) {
                    if (w.event != "trigger") continue;
                    for (const auto& e : world.entities()) {
                        if (e->obj != w.object || e->obj->removed || e->isSpawner) continue;
                        if (e->classname != "trigger_multiple" && e->classname != "trigger_once" && e->classname != "trigger_radius") continue;
                        std::string names = w.site.substr(w.site.find(' ') == std::string::npos ? 0 : w.site.find(' ') + 1);
                        const auto tn = e->obj->get("targetname");
                        if (tn.isString()) names += " " + tn.asString();
                        for (auto& ch : names) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                        if (names.find("warn") != std::string::npos) continue; // hill400_assault's minefield_warn* triggers only print the warning
                        for (const auto& sub : autoplaySkip)
                            if (sub != "wrongway" && names.find(sub) != std::string::npos && std::find(forbidden.begin(), forbidden.end(), e.get()) == forbidden.end()) { forbidden.push_back(e.get()); break; }
                    }
                }
                // Node route that avoids the lethal triggers: Dijkstra over the path graph with the nodes inside a forbidden trigger
                // blocked (hill400_assault's and rhine's minefields fence the direct A* route). Plain A* when there is none.
                std::vector<char> blockedNode;
                const auto routeAvoiding = [&](int from, int to) -> std::vector<int> {
                    if (forbidden.empty()) return graph.findPath(from, to);
                    if (blockedNode.empty()) {
                        blockedNode.assign(graph.size(), 0);
                        for (size_t i = 0; i < graph.size(); ++i) {
                            const auto& q = graph.position(i);
                            for (auto* fe : forbidden)
                                if (world.debugTriggerTouches(*fe, iw2::game::Vec3{q[0], q[1], q[2]})) { blockedNode[i] = 1; break; }
                        }
                    }
                    const size_t n = graph.size();
                    std::vector<float> dist(n, std::numeric_limits<float>::infinity());
                    std::vector<int> prev(n, -1);
                    std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<>> pq;
                    dist[size_t(from)] = 0;
                    pq.push({0.0f, from});
                    while (!pq.empty()) {
                        const auto [d, u] = pq.top();
                        pq.pop();
                        if (d > dist[size_t(u)]) continue;
                        if (u == to) break;
                        for (const auto& l : graph.links(size_t(u))) {
                            const int v = int(l.target);
                            if (blockedNode[size_t(v)] && v != to) continue;
                            const float nd = d + l.distance;
                            if (nd < dist[size_t(v)]) { dist[size_t(v)] = nd; prev[size_t(v)] = u; pq.push({nd, v}); }
                        }
                    }
                    std::vector<int> route;
                    if (!std::isfinite(dist[size_t(to)])) return route;
                    for (int v = to; v != -1; v = prev[size_t(v)]) route.push_back(v);
                    std::reverse(route.begin(), route.end());
                    return route;
                };
                // The player's start node when lethal triggers are around: among the 12 nearest usable nodes, the first one that is not
                // inside a lethal trigger and whose straight leg from the player does not cross one (hill400_assault: the player stands
                // beside a minefield and the nearest node is across it).
                if (!forbidden.empty() && playerNode >= 0) {
                    routeAvoiding(playerNode, playerNode); // computes blockedNode
                    std::vector<std::pair<float, int>> near;
                    for (size_t i = 0; i < graph.size() && i < world.nodes().size(); ++i) {
                        if (world.nodes()[i].typeNum == 0 || graph.links(i).empty() || blockedNode[i]) continue;
                        const auto& q = graph.position(i);
                        near.push_back({(q[0] - po[0]) * (q[0] - po[0]) + (q[1] - po[1]) * (q[1] - po[1]) + (q[2] - po[2]) * (q[2] - po[2]) * 4, int(i)});
                    }
                    std::sort(near.begin(), near.end());
                    for (size_t k = 0; k < near.size() && k < 12; ++k) {
                        const auto& q = graph.position(size_t(near[k].second));
                        const float len = std::sqrt((q[0] - po[0]) * (q[0] - po[0]) + (q[1] - po[1]) * (q[1] - po[1]) + (q[2] - po[2]) * (q[2] - po[2]));
                        bool crosses = false;
                        for (float s = 50.0f; s <= len && !crosses; s += 16.0f) {
                            const float u = s / len;
                            const iw2::game::Vec3 p{po[0] + (q[0] - po[0]) * u, po[1] + (q[1] - po[1]) * u, po[2] + (q[2] - po[2]) * u};
                            for (auto* fe : forbidden)
                                if (world.debugTriggerTouches(*fe, p)) { crosses = true; break; }
                        }
                        if (!crosses) { playerNode = near[k].second; break; }
                    }
                }
                const auto walkDistance = [&](const iw2::game::Vec3& c, std::vector<int>* routeOut = nullptr, bool* reachable = nullptr) {
                    const float straight = std::sqrt((c[0] - po[0]) * (c[0] - po[0]) + (c[1] - po[1]) * (c[1] - po[1]) + (c[2] - po[2]) * (c[2] - po[2]));
                    if (reachable) *reachable = false;
                    const int n = playerNode >= 0 ? nearestNode(c) : -1;
                    if (n < 0) return straight * 4;
                    if (std::fabs(graph.position(size_t(n))[2] - c[2]) > 500.0f) return straight * 4; // no node near it vertically (below / above the map)
                    const auto route = routeAvoiding(playerNode, n);
                    if (route.empty()) return straight * 4;
                    if (routeOut) *routeOut = route;
                    if (reachable) *reachable = true;
                    float d = 0;
                    for (size_t i = 1; i < route.size(); ++i) {
                        const auto& a = graph.position(size_t(route[i - 1]));
                        const auto& b = graph.position(size_t(route[i]));
                        d += std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
                    }
                    return d;
                };
                // 1. the nearest thing a script thread waits for that the player can satisfy: a trigger to walk into
                // ("trigger" on trigger_multiple/once/radius), a trigger_use / trigger_use_touch to press the use key at, a
                // trigger_lookat to look at, or a target to shoot (trigger_damage, or a non-actor entity whose "damage" a thread
                // waits for: bottles, bears, barrels). Reachable by the player (not AI-only, not disabled), ranked by the map's own
                // waiters first, then walking distance.
                enum Kind { Enter, Use, Lookat, Shoot, Throw };
                static const char* const kindName[] = {"enter", "use", "look at", "shoot", "throw a grenade into"};
                const bool haveGrenade = !world.inventory(*world.player()).offhand.empty();
                iw2::game::Entity* best = nullptr;
                Kind bestKind = Enter;
                float bestD = 0;
                int bestRank = 0; // triggers waited by the map's own scripts (maps/<map>*.gsc) come before library ones (_load autospawn, _vehicle, ...)
                std::string bestSite;
                iw2::game::Vec3 bestTarget{};
                const std::string mapPrefix = std::string("maps/") + argv[2];
                for (const auto& w : waiters) {
                    // "" = a thread sleeping in a poll loop on the entity (moscow's objective_nades polls the grenades touching the trigger)
                    if (w.event != "trigger" && w.event != "damage" && w.event != "") continue;
                    const int rank = w.site.rfind(mapPrefix, 0) == 0 ? 0 : 2;
                    const bool grenadePoll = w.event == "" && rank == 0 && (w.site.find("nade") != std::string::npos || w.site.find("grenade") != std::string::npos);
                    if (w.event == "" && !grenadePoll) continue;
                    // Library triggers that never gate the flow (sound / ambient / autosave / exploder hooks): entering them only costs time.
                    if (rank && (w.site.find("tank_rumble") != std::string::npos || w.site.find("ambient_thread") != std::string::npos ||
                                 w.site.rfind("maps/_autosave.gsc", 0) == 0 || w.site.find("exploder_load") != std::string::npos))
                        continue;
                    for (const auto& e : world.entities()) {
                        if (e->obj != w.object || e->obj->removed || e->isSpawner) continue;
                        Kind kind;
                        if (w.event == "damage") {
                            if (e->vehicle || e->classname.rfind("trigger_", 0) == 0 || e.get() == world.player()) continue;
                            if (rank != 0) continue; // only the map's own damage waits are gates (_interactable_objects decoration, _utility
                                                     // detectfriendlyfire on hill400_defend's allied drones are not)
                            if (e->isActor) { // a named actor the map's own script waits the damage of: shoot it only when the waiting function's name says
                                              // it is a target (sniper / shoot / kill / target); never allies, prisoners or scene actors (moscow's
                                              // melee_scene_damage on the prisoner ends the mission)
                                const auto tm = e->obj->get("team");
                                std::string fn = w.site.substr(w.site.find(' ') == std::string::npos ? 0 : w.site.find(' ') + 1);
                                for (auto& ch : fn) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                                const bool targetLike = fn.find("sniper") != std::string::npos || fn.find("shoot") != std::string::npos || fn.find("kill") != std::string::npos || fn.find("target") != std::string::npos;
                                if (rank != 0 || !targetLike || !world.isAlive(*e) || (tm.isString() && tm.asString() == "allies") ||
                                    e->classname.find("prisoner") != std::string::npos || e->classname.find("civilian") != std::string::npos) continue;
                                // one shot per actor and four per map: a shot that does not progress must give way to the kill gate
                                // (hill400_defend's mortar crew is a kill-gate stage, the shots only cost its waves)
                                if (actorShots >= 4 || enteredTriggers[e->number] >= 1) continue;
                            }
                            kind = Shoot;
                        } else if (e->classname == "trigger_multiple" || e->classname == "trigger_once" || e->classname == "trigger_radius") {
                            // Only a grenade-polled trigger gets grenades (moscow's potato training waits for a grenade entity to touch
                            // `nade_train_trig`): lobbing at any trigger entered twice killed friendlies on matmata (killfriends_missionfail).
                            if (grenadePoll && !haveGrenade) continue;
                            kind = grenadePoll ? Throw : Enter;
                        }
                        else if (e->classname == "trigger_use" || e->classname == "trigger_use_touch") kind = Use;
                        else if (e->classname == "trigger_lookat") kind = Lookat;
                        else if (e->classname == "trigger_damage") kind = Shoot;
                        else continue;
                        if (e->obj->get("$disabled").truthy()) continue;
                        const auto sf = e->obj->get("spawnflags");
                        if (kind == Enter && sf.isNumber() && (sf.asInt() & 8)) continue;
                        // a model whose "damage" wait survived the shot is meleed the second time; a grenade target gets up to three lobs (poll
                        // loops) or one after two fruitless entries
                        // an escort-chain trigger (the tank follows while the player stands in the next one) may be entered four times
                        const int cap = kind == Throw ? 5 : (kind == Enter && w.site.find("escort") != std::string::npos) ? 4 : 2;
                        if (enteredTriggers[e->number] >= cap) continue;
                        { // skip the triggers a player would never enter on purpose: kill / desertion / minefield triggers, by the waiting
                          // function's name and the targetname (--autoplay-skip adds substrings)
                            std::string names = w.site.substr(w.site.find(' ') == std::string::npos ? 0 : w.site.find(' ') + 1);
                            const auto tn = e->obj->get("targetname");
                            if (tn.isString()) names += " " + tn.asString();
                            for (auto& ch : names) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                            bool skip = false;
                            for (const auto& sub : autoplaySkip) skip = skip || names.find(sub) != std::string::npos;
                            if (skip) continue; // not targeted; the lethal ones are in `forbidden` (pre-pass) and routes avoid them
                        }
                        const auto ov = e->obj->get("origin");
                        if (!ov.isVector()) continue;
                        const auto o = ov.asVector();
                        iw2::game::Vec3 mn, mx, c = o;
                        const auto m = e->obj->get("model");
                        if (m.isString() && world.submodelBounds(m.asString(), mn, mx))
                            for (int k = 0; k < 3; ++k) c[k] = o[k] + (mn[k] + mx[k]) * 0.5f;
                        bool reachable = false;
                        const float d = walkDistance(c, nullptr, &reachable);
                        // off the node graph and far above / below: a vehicle-path or out-of-world trigger (a driven tank crosses ridges: 4000)
                        if (!reachable && std::fabs(c[2] - po[2]) > (world.player()->usingVehicle >= 0 ? 4000.0f : 1000.0f)) continue;
                        // Score: walking distance, plus the distance from the current objective marker (a player follows it), plus
                        // 2000 for library waiters (autospawn, vehicle paths: they fire on the way anyway).
                        // (the marker pull only for use / look / shoot targets: trigger entry follows the route order, which the walking
                        // distance already gives, and a far marker would make the bot skip the gates on the way)
                        const float score = d + (kind == Enter ? 0.0f : objWeight(c)) + (rank ? 2000.0f : 0.0f);
                        if (!best || score < bestD) { best = e.get(); bestKind = kind; bestD = score; bestRank = rank; bestSite = w.site; bestTarget = c; }
                    }
                }
                // Weapon items (weapon_* entities, use pickups) when no map-own waiter is reachable: a flow that waits for `hasweapon`
                // (moscow's rifle, basement goods) has no trigger to enter. Rank 1 (after the map's own triggers, before library
                // ones) until the first stall; from then on rank 0, competing with the map's triggers by distance.
                // Map-placed weapon items (the ones present at the first decision: the drops of dead AI are never a gate): score + 1000,
                // so only an item near the objective marker or with nothing else around is picked up.
                if (!placedItemsTaken) {
                    placedItemsTaken = true;
                    startVehicle = world.player()->usingVehicle;
                    for (const auto& e : world.entities())
                        if (!e->obj->removed && !e->isSpawner && e->classname.rfind("weapon_", 0) == 0) placedItems.insert(e->number);
                }
                for (const auto& e : world.entities()) {
                    if (e->obj->removed || e->isSpawner || e->classname.rfind("weapon_", 0) != 0 || !placedItems.count(e->number) || enteredTriggers[e->number] >= 1) continue;
                    const auto ov = e->obj->get("origin");
                    if (!ov.isVector()) continue;
                    if (pickupsDone >= 6) break; // at most six pickups per map (trainyard spent its budget on rifles instead of its triggers)
                    const float score = walkDistance(ov.asVector()) + objWeight(ov.asVector()) + 1500.0f;
                    if (!best || score < bestD) { best = e.get(); bestKind = Use; bestD = score; bestRank = 1; bestSite = "item pickup"; bestTarget = ov.asVector(); bestTarget[2] += 8.0f; }
                }
                iw2::game::Vec3 entry;
                if (actionsSinceProgress >= 3) best = nullptr; // three fruitless actions since the last progress: escalate to the kill gate, then force
                // Where to stand: inside the trigger for Enter / Use (the use test needs the player box touching a trigger_use_touch and
                // the eye within 72 units of a trigger_use), else `standOff` units away from the target toward the player.
                bool haveStand = false;
                if (best) {
                    if (bestKind == Enter || (bestKind == Use && best->classname == "trigger_use_touch")) haveStand = world.debugTriggerEntryPoint(*best, entry);
                    if (!haveStand && bestKind == Use) {
                        // A use target: try 8 directions x 2 distances around it, feet at the nearest node's height, and keep the first
                        // stand point from which the use scan (0x534490: distance, facing, eye -> target line) picks this entity.
                        for (int ring = 0; ring < 2 && !haveStand; ++ring)
                            for (int k = 0; k < 8 && !haveStand; ++k) {
                                const float ang = float(k) * 3.14159265f / 4.0f, off = ring == 0 ? 40.0f : 120.0f;
                                iw2::game::Vec3 feet{bestTarget[0] + std::cos(ang) * off, bestTarget[1] + std::sin(ang) * off, bestTarget[2] - 50.0f};
                                const int fn = nearestNode(feet);
                                if (fn >= 0) {
                                    const auto& q = graph.position(size_t(fn));
                                    if (std::fabs(q[0] - feet[0]) < 256.0f && std::fabs(q[1] - feet[1]) < 256.0f && std::fabs(q[2] - feet[2]) < 200.0f) feet[2] = q[2];
                                }
                                const iw2::game::Vec3 eye{feet[0], feet[1], feet[2] + 60.0f};
                                iw2::game::Vec3 fwd{bestTarget[0] - eye[0], bestTarget[1] - eye[1], bestTarget[2] - eye[2]};
                                const float l = std::sqrt(fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2]);
                                if (l > 0) for (auto& c : fwd) c /= l;
                                if (world.debugUseTarget(eye, fwd) == best) { entry = feet; haveStand = true; }
                            }
                        if (!haveStand) { // nowhere to use it from: drop the candidate
                            char buf[256];
                            std::snprintf(buf, sizeof buf, "%suse #%d %s: no stand point from which the use scan picks it", head, best->number, best->classname.c_str());
                            autoplayLog.push_back(buf);
                            std::cout << buf << "\n";
                            enteredTriggers[best->number] = 2;
                            best = nullptr;
                            lastActionT = t; ++actionsSinceProgress;
                        }
                    }
                    if (best && !haveStand && bestKind != Enter) {
                        // Shoot: 200 units for the first try, 40 for the second (a melee blow: MOD_MELEE gates such as moscow's mannequin).
                        const bool meleeTry = bestKind == Shoot && enteredTriggers[best->number] == 1 && best->classname != "trigger_damage";
                        // Throw: successive tries from 60 (dropped almost straight down), 120, 200, 300 and 90 units (pitches below)
                        static const float throwOffs[5] = {60.0f, 120.0f, 200.0f, 300.0f, 90.0f};
                        const float throwOff = throwOffs[std::min(enteredTriggers[best->number], 4)];
                        const float standOff = bestKind == Use ? 40.0f : bestKind == Lookat ? 120.0f : bestKind == Throw ? throwOff : meleeTry ? 40.0f : 200.0f;
                        float dx = po[0] - bestTarget[0], dy = po[1] - bestTarget[1];
                        const float len = std::sqrt(dx * dx + dy * dy);
                        if (len < 1.0f) { dx = 1; dy = 0; } else { dx /= len; dy /= len; }
                        entry = {bestTarget[0] + dx * standOff, bestTarget[1] + dy * standOff, bestTarget[2] - 50.0f};
                        // Feet on the floor: the nearest path node's height when one is within 256 units (items lie on tables, lookat
                        // and damage targets hang on walls); the player would otherwise stand inside the floor and the use trace fails.
                        const int fn = nearestNode(entry);
                        if (fn >= 0) {
                            const auto& q = graph.position(size_t(fn));
                            if (std::fabs(q[0] - entry[0]) < 256.0f && std::fabs(q[1] - entry[1]) < 256.0f && std::fabs(q[2] - entry[2]) < 200.0f) entry[2] = q[2];
                        }
                        // A shot needs a clear bullet line (static models such as barbed wire, furniture and sandbags stop bullets and
                        // sight): when the default stand point is blocked, take the first of 16 directions x 5 distances from which the
                        // eye -> target line reaches the target (moscow's bottle range sits behind a barbed-wire fence).
                        if (bestKind == Shoot && !meleeTry) {
                            const auto clearFrom = [&](const iw2::game::Vec3& feet) {
                                const iw2::game::Vec3 eye{feet[0], feet[1], feet[2] + 60.0f};
                                const auto tr = world.collision().trace(eye, bestTarget, {0, 0, 0}, {0, 0, 0}, iw2::game::Contents::BulletMask, world.player()->number);
                                return tr.fraction >= 0.98f || tr.entity == best->number;
                            };
                            if (!clearFrom(entry)) {
                                static const float rings[5] = {200.0f, 140.0f, 100.0f, 60.0f, 260.0f};
                                bool found = false;
                                for (int ring = 0; ring < 5 && !found; ++ring)
                                    for (int k = 0; k < 16 && !found; ++k) {
                                        const float ang = float(k) * 3.14159265f / 8.0f;
                                        iw2::game::Vec3 feet{bestTarget[0] + std::cos(ang) * rings[ring], bestTarget[1] + std::sin(ang) * rings[ring], bestTarget[2] - 50.0f};
                                        const int gn = nearestNode(feet);
                                        if (gn < 0) continue;
                                        const auto& q = graph.position(size_t(gn));
                                        if (std::fabs(q[0] - feet[0]) > 96.0f || std::fabs(q[1] - feet[1]) > 96.0f || std::fabs(q[2] - feet[2]) > 200.0f) continue;
                                        feet[2] = q[2];
                                        if (clearFrom(feet)) { entry = feet; found = true; }
                                    }
                            }
                        }
                        haveStand = true;
                    }
                }
                // Squad pacing: before a map-own trigger entry, when the map has allied actors and none is within 800 units of the
                // player, wait 15 s (up to four times in a row) so the squad catches up (duhoc_assault / decoytrenches assert on allies
                // alive at a stage, dialogue and spawns key off the squad). Riding a path vehicle: nothing to do but wait.
                bool paceWait = false;
                if (best && haveStand) {
                    // "outran the squad" = at least two allies alive and none within 1500 units (800 and unlimited waits cost tankhunt and
                    // toujane their missionsuccess in the budget and the hold-out maps their waves)
                    int allies = 0;
                    bool allyNear = false;
                    for (const auto& a : world.entities()) {
                        if (!a->isActor || !world.isAlive(*a)) continue;
                        const auto at2 = a->obj->get("team");
                        if (!(at2.isString() && at2.asString() == "allies")) continue;
                        ++allies;
                        const auto ao = a->obj->get("origin").asVector();
                        if (std::fabs(ao[0] - po[0]) < 1500.0f && std::fabs(ao[1] - po[1]) < 1500.0f) allyNear = true;
                    }
                    const bool anyAlly = allies >= 2;
                    bool ridingNow = false;
                    for (const auto& e : world.entities())
                        if (e->number == world.player()->usingVehicle && e->vehicle && e->vehicle->started) ridingNow = true;
                    if (ridingNow || (bestKind == Enter && bestRank == 0 && anyAlly && !allyNear && squadWaits < 3 && squadWaitsTotal < 3)) {
                        paceWait = true;
                        squadWaits = ridingNow ? squadWaits : squadWaits + 1;
                        if (!ridingNow) ++squadWaitsTotal; // at most 6 waits (1 min) per map: a squad that never comes (trainyard) must not eat the budget
                        char buf[200];
                        std::snprintf(buf, sizeof buf, "%s%s", head, ridingNow ? "riding a path vehicle: waiting" : "waiting 10 s for the squad before the next trigger");
                        autoplayLog.push_back(buf);
                        std::cout << buf << "\n";
                        lastActionT = t + 10.0f - stallSecs;
                    } else if (!(bestKind == Enter && bestRank == 0)) {
                        squadWaits = 0;
                    }
                }
                if (best && haveStand && !paceWait) {
                    if (bestKind == Enter && bestRank == 0) squadWaits = 0;
                    ++enteredTriggers[best->number];
                    const auto tn = best->obj->get("targetname");
                    char buf[512];
                    std::snprintf(buf, sizeof buf, "%s%s #%d %s %s at %.0f,%.0f,%.0f (dist %.0f) waited by %s", head, kindName[bestKind], best->number, best->classname.c_str(),
                                  tn.isString() ? tn.asString().c_str() : "-", entry[0], entry[1], entry[2], bestD, bestSite.c_str());
                    autoplayLog.push_back(buf);
                    std::cout << buf << "\n";
                    // Walk there at 250 u/s along the AI node route (through --player-at's interpolation) instead of teleporting, so
                    // the triggers on the way fire, minefields / walls are avoided like the AI does and distance / time based checks
                    // (desertion, friendly chain) see a moving player. Without a route: a straight line.
                    // Drive only a vehicle that is not on a script path (beltot's truck follows its own path with the player riding;
                    // driving it off the path raised the truck_pause assert): otherwise just ride.
                    const iw2::game::Entity* playerVeh = nullptr;
                    for (const auto& e : world.entities())
                        if (e->number == world.player()->usingVehicle) playerVeh = e.get();
                    const bool riding = playerVeh && playerVeh->vehicle && playerVeh->vehicle->started;
                    const bool inVehicle = world.player()->usingVehicle >= 0 && !riding && world.player()->usingVehicle == startVehicle;
                    walkDistance(entry, &bestRoute);
                    if (inVehicle) bestRoute.clear(); // a vehicle drives straight at it (the desert maps have no path nodes out there)
                    playerPath = {{t, po}};
                    float at = t;
                    iw2::game::Vec3 prev = po;
                    const auto leg = [&](const iw2::game::Vec3& q) {
                        at += std::max(std::sqrt((q[0] - prev[0]) * (q[0] - prev[0]) + (q[1] - prev[1]) * (q[1] - prev[1]) + (q[2] - prev[2]) * (q[2] - prev[2])) / 250.0f, 0.05f);
                        playerPath.push_back({at, q});
                        prev = q;
                    };
                    for (const int n : bestRoute) leg(graph.position(size_t(n)));
                    leg(entry);
                    // Refuse a route that crosses a kill / minefield trigger (a player would see the signs): sample it every 32 units.
                    iw2::game::Entity* crossed = nullptr;
                    float walked = 0;
                    for (size_t i = 1; i < playerPath.size() && !crossed; ++i) {
                        const auto& a = playerPath[i - 1].second;
                        const auto& b = playerPath[i].second;
                        const float len = std::sqrt((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
                        if (i > 1) walked += std::sqrt((a[0] - playerPath[i - 2].second[0]) * (a[0] - playerPath[i - 2].second[0]) + (a[1] - playerPath[i - 2].second[1]) * (a[1] - playerPath[i - 2].second[1]) + (a[2] - playerPath[i - 2].second[2]) * (a[2] - playerPath[i - 2].second[2]));
                        for (float s = 0; s <= len && !crossed; s += 16.0f) {
                            if (walked + s < 50.0f) continue; // the first 50 units: the player may already stand next to / inside the hazard
                            const float u = len > 0 ? s / len : 0;
                            const iw2::game::Vec3 p{a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u, a[2] + (b[2] - a[2]) * u};
                            for (auto* fe : forbidden)
                                if (world.debugTriggerTouches(*fe, p)) {
                                    crossed = fe;
                                    if (std::getenv("IW2_AUTOPLAY_DEBUG"))
                                        std::printf("%s  crossing at leg %zu of %zu, point %.0f,%.0f,%.0f (%.0f units along), route nodes %zu\n", head, i, playerPath.size() - 1, p[0], p[1], p[2], walked + s, bestRoute.size());
                                    break;
                                }
                        }
                    }
                    if (crossed) {
                        // Detour around the field: its bounds expanded by 96 units give four corners; the first corner whose two straight
                        // legs (player -> corner -> target) cross no lethal trigger replaces the route (rhine's and hill400_assault's minefields).
                        const auto crossesLeg = [&](const iw2::game::Vec3& a, const iw2::game::Vec3& b) {
                            const float len = std::sqrt((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
                            for (float s = 0; s <= len; s += 16.0f) {
                                const float u = len > 0 ? s / len : 0;
                                const iw2::game::Vec3 p{a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u, a[2] + (b[2] - a[2]) * u};
                                for (auto* fe : forbidden)
                                    if (world.debugTriggerTouches(*fe, p)) return true;
                            }
                            return false;
                        };
                        iw2::game::Vec3 fmn, fmx;
                        const auto fm = crossed->obj->get("model");
                        const auto fov = crossed->obj->get("origin");
                        // Only minefields are worth a detour: a desertion / exit trigger marks the area the player must not leave, and a
                        // way around it leads outside (hill400_defend's exitTrig sent the bot on long walks away from the bunkers).
                        std::string ctnLower = crossed->obj->get("targetname").toString();
                        for (auto& ch : ctnLower) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                        if (ctnLower.find("mine") != std::string::npos && fm.isString() && world.submodelBounds(fm.asString(), fmn, fmx)) {
                            const auto fo = fov.isVector() ? fov.asVector() : iw2::game::Vec3{0, 0, 0};
                            for (int k = 0; k < 3; ++k) { fmn[k] += fo[k]; fmx[k] += fo[k]; }
                            const iw2::game::Vec3 corners[4] = {{fmn[0] - 96, fmn[1] - 96, po[2]}, {fmx[0] + 96, fmn[1] - 96, po[2]}, {fmn[0] - 96, fmx[1] + 96, po[2]}, {fmx[0] + 96, fmx[1] + 96, po[2]}};
                            for (const auto& c0 : corners) {
                                iw2::game::Vec3 c = c0;
                                const int cn = nearestNode(c);
                                if (cn >= 0) { const auto& q = graph.position(size_t(cn)); if (std::fabs(q[0] - c[0]) < 300.0f && std::fabs(q[1] - c[1]) < 300.0f) c[2] = q[2]; }
                                if (crossesLeg(po, c) || crossesLeg(c, entry)) continue;
                                playerPath = {{t, po}};
                                at = t;
                                prev = po;
                                leg(c);
                                leg(entry);
                                std::snprintf(buf, sizeof buf, "%s  detour around #%d %s via %.0f,%.0f,%.0f", head, crossed->number, crossed->obj->get("targetname").toString().c_str(), c[0], c[1], c[2]);
                                autoplayLog.push_back(buf);
                                std::cout << buf << "\n";
                                crossed = nullptr;
                                break;
                            }
                            // Two corners (along one side of the field): the straight legs to a single corner often cross the field or its
                            // warning triggers (hill400_assault from the start area).
                            auto cornerAt = [&](const iw2::game::Vec3& c0) {
                                iw2::game::Vec3 c = c0;
                                const int cn = nearestNode(c);
                                if (cn >= 0) { const auto& q = graph.position(size_t(cn)); if (std::fabs(q[0] - c[0]) < 300.0f && std::fabs(q[1] - c[1]) < 300.0f) c[2] = q[2]; }
                                return c;
                            };
                            for (int i = 0; i < 4 && crossed; ++i)
                                for (int j = 0; j < 4 && crossed; ++j) {
                                    if (i == j) continue;
                                    const iw2::game::Vec3 ca = cornerAt(corners[i]), cb = cornerAt(corners[j]);
                                    if (crossesLeg(po, ca) || crossesLeg(ca, cb) || crossesLeg(cb, entry)) continue;
                                    playerPath = {{t, po}};
                                    at = t;
                                    prev = po;
                                    leg(ca);
                                    leg(cb);
                                    leg(entry);
                                    std::snprintf(buf, sizeof buf, "%s  detour around #%d %s via %.0f,%.0f,%.0f and %.0f,%.0f,%.0f", head, crossed->number, crossed->obj->get("targetname").toString().c_str(), ca[0], ca[1], ca[2], cb[0], cb[1], cb[2]);
                                    autoplayLog.push_back(buf);
                                    std::cout << buf << "\n";
                                    crossed = nullptr;
                                }
                        }
                    }
                    if (crossed) {
                        const auto ctn = crossed->obj->get("targetname");
                        std::snprintf(buf, sizeof buf, "%s  route to #%d refused: it crosses kill/minefield trigger #%d %s", head, best->number, crossed->number, ctn.isString() ? ctn.asString().c_str() : "-");
                        autoplayLog.push_back(buf);
                        std::cout << buf << "\n";
                        playerPath.clear();
                        enteredTriggers[best->number] = 2;
                        lastActionT = t;
                    } else {
                        at = std::min(at, t + 60.0f);
                        if (inVehicle) { // drive instead of walking: the controller below moves the vehicle until it is at the target
                            playerPath.clear();
                            driving = true;
                            driveTarget = entry;
                            driveStartT = t; lastDrivePos = po; unstickUntil = 0;
                            autoplayLog.push_back(head + std::string("  driving vehicle #") + std::to_string(world.player()->usingVehicle) + " there");
                            std::cout << autoplayLog.back() << "\n";
                            const float straight = std::sqrt((entry[0] - po[0]) * (entry[0] - po[0]) + (entry[1] - po[1]) * (entry[1] - po[1]));
                            at = t + std::min(straight / 300.0f + 2.0f, 120.0f); // a tank at ~300-500 u/s
                            driveUntilT = at;
                        }
                        if (bestKind != Enter) { // the action on arrival: the existing --player-use / --player-look / --player-fire-at paths
                            const iw2::game::Vec3 eye{entry[0], entry[1], entry[2] + 60.0f};
                            const float dx = bestTarget[0] - eye[0], dy = bestTarget[1] - eye[1], dz = bestTarget[2] - eye[2];
                            const float yaw = std::atan2(dy, dx) * 180.0f / 3.14159265f, pitch = -std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * 180.0f / 3.14159265f;
                            if (bestKind == Use) playerUses.push_back({at + 0.3f, {yaw, pitch}});
                            if (bestKind == Lookat || bestKind == Shoot) playerLooks.push_back({at + 0.3f, {yaw, pitch}});
                            const bool melee = bestKind == Shoot && enteredTriggers[best->number] >= 2 && best->classname != "trigger_damage"; // second try
                            if (bestKind == Throw) { // yaw at the trigger; pitch per try (down 45 from 60 units, then lobs of 35 / 25 / 15 up, then down 60 from 90)
                                static const float throwPitch[5] = {45.0f, -35.0f, -25.0f, -15.0f, 60.0f};
                                playerThrows.push_back({at + 0.5f, {yaw, throwPitch[std::min(enteredTriggers[best->number] - 1, 4)]}});
                            } else if (melee) { // the blow aims at chest height of a model standing on its origin (the mannequin)
                                playerMelees.push_back({at + 0.5f, iw2::game::Vec3{bestTarget[0], bestTarget[1], bestTarget[2] + 40.0f}});
                            } else if (bestKind == Shoot) { // aimed (ADS) shots: training scripts count only `playerads` shots (moscow bottles 2)
                                playerAds.push_back({at + 0.3f, 1.0f});
                                playerFireAts.push_back({at + 0.8f, bestTarget});
                                playerFireAts.push_back({at + 1.3f, bestTarget});
                                playerAds.push_back({at + 2.0f, 0.0f});
                            }
                            at += 2.0f;
                            at -= std::max(stallSecs - 8.0f, 0.0f); // the effect of a use / look / shot is immediate: decide again 8 s later
                        }
                        // An escort trigger: stay in it for 40 s so the escorted vehicle catches up (demolition's escort chain).
                        if (bestKind == Enter && bestSite.find("escort") != std::string::npos) at += 40.0f;
                        lastActionT = at;
                    }
                    if (bestKind == Use && bestSite == "item pickup") ++pickupsDone;
                    if (bestKind == Shoot && best->isActor) ++actorShots;
                    ++actionsSinceProgress;
                } else if (best && !paceWait) {
                    char buf[256];
                    std::snprintf(buf, sizeof buf, "%strigger #%d %s has no entry point for the player box", head, best->number, best->classname.c_str());
                    autoplayLog.push_back(buf);
                    std::cout << buf << "\n";
                    enteredTriggers[best->number] = 2;
                    lastActionT = t; ++actionsSinceProgress;
                } else if (!paceWait) {
                    // In a vehicle with nothing to enter: drive toward the current objective marker (libya / 88ridge: follow the
                    // formation, reach the flak positions), once per no-progress cycle.
                    const float objDist = haveObj ? std::sqrt((objPos[0] - po[0]) * (objPos[0] - po[0]) + (objPos[1] - po[1]) * (objPos[1] - po[1])) : 0.0f;
                    // Without a marker: follow the allied vehicles for a minute (they drive the level's route).
                    bool ridingPath = false; // the player's vehicle follows a script path: never drive it
                    for (const auto& e : world.entities())
                        if (e->number == world.player()->usingVehicle && e->vehicle && e->vehicle->started) ridingPath = true;
                    const bool markerDrive = world.player()->usingVehicle >= 0 && world.player()->usingVehicle == startVehicle && !ridingPath && !driving && actionsSinceProgress < 3 && (!haveObj || objDist > 400.0f);
                    if (markerDrive) {
                        driving = true;
                        driveTarget = haveObj ? objPos : po;
                        if (!haveObj) driveFollow = true;
                        driveStartT = t; lastDrivePos = po; unstickUntil = 0;
                        driveUntilT = t + (haveObj ? std::min(objDist / 300.0f + 2.0f, 120.0f) : 60.0f);
                        char buf[256];
                        if (haveObj) std::snprintf(buf, sizeof buf, "%sdrive vehicle #%d to the objective marker %.0f,%.0f,%.0f (dist %.0f)", head, world.player()->usingVehicle, objPos[0], objPos[1], objPos[2], objDist);
                        else std::snprintf(buf, sizeof buf, "%sdrive vehicle #%d after the allied vehicles (no objective marker)", head, world.player()->usingVehicle);
                        autoplayLog.push_back(buf);
                        std::cout << buf << "\n";
                        lastActionT = driveUntilT; ++actionsSinceProgress;
                    } else {
                    // 2. kill gate: the entities whose "death" a script waits for, else every living axis actor
                    int killed = 0;
                    std::vector<std::pair<iw2::game::Entity*, float>> gateCands;
                    bool laterWaves = false; // the gate left the waits of a later wave alone
                    const bool killGate = actionsSinceProgress <= 3; // once per no-progress cycle, then force / stall (which restarts the chase)
                    // An entity some thread waits on from a function whose name says "missionfail" (beltot.gsc missionfailedondamage on the
                    // prisoner): killing it ends the mission, so the kill gate leaves it alone.
                    // A map-own wait site whose function fails the mission (its name says so, or its body calls missionfailed*: moscow's
                    // melee_scene_damage fails the mission when the player hurts the prisoner) guards that entity. Read from the map's
                    // own source: from the wait's line to the next function header (a line starting with an identifier and "(").
                    static std::map<std::string, bool> guardSite;
                    const auto siteFailsMission = [&](const std::string& site) {
                        if (site.find("missionfail") != std::string::npos) return true;
                        if (auto it = guardSite.find(site); it != guardSite.end()) return it->second;
                        bool fails = false;
                        const size_t colon = site.find(':'), sp = site.find(' ');
                        if (colon != std::string::npos && sp != std::string::npos && sp > colon) {
                            const std::string file = site.substr(0, colon);
                            const int line = std::atoi(site.substr(colon + 1, sp - colon - 1).c_str());
                            if (const auto data = vfs.read(file)) {
                                std::istringstream in(std::string(data->begin(), data->end()));
                                std::string l;
                                for (int n = 1; std::getline(in, l); ++n) {
                                    if (n < line) continue;
                                    if (n > line && !l.empty() && (std::isalpha(static_cast<unsigned char>(l[0])) || l[0] == '_') && l.find('(') != std::string::npos) break;
                                    std::string low = l;
                                    for (char& ch : low) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                                    if (low.find("missionfailed") != std::string::npos) { fails = true; break; }
                                }
                            }
                        }
                        return guardSite[site] = fails;
                    };
                    const auto protectedEntity = [&](const iw2::script::ObjectPtr& o) {
                        for (const auto& w2 : waiters) // map-own sites only: the library's killfriends_missionfail_think guards every ally anyway
                            if (w2.object == o && w2.site.rfind(mapPrefix, 0) == 0 && siteFailsMission(w2.site)) return true;
                        return false;
                    };
                    // hill400_defend: a mortar team that dies before the bunker is sealed is not counted (the script counts eliminations
                    // only after the `bunkersealed` flag) but its spawn is, and no team is spawned beyond the required number, so a
                    // team killed too early makes the stage unwinnable. The kill gates spare the team members until the flag is set.
                    const auto unsealedMortarTeam = [&](const iw2::game::Entity& e) {
                        const auto sq = e.obj->get("script_squadname");
                        if (!sq.isString() || sq.asString().rfind("mortarteam", 0) != 0) return false;
                        const auto flags = world.vm().level()->get("flag");
                        const iw2::script::Value* sealed = flags.isArray() ? std::get<iw2::script::ArrayPtr>(flags.v)->get(iw2::script::ArrayKey{true, 0, "bunkersealed"}) : nullptr;
                        return !(sealed && sealed->truthy());
                    };
                    // A vehicle with a map-own trigger_use gate within 200 units (sticky bombs, explosives) is planted, never shot.
                    const auto plantable = [&](const iw2::game::Entity& v) {
                        const auto vo = v.obj->get("origin").asVector();
                        for (const auto& w2 : waiters) {
                            if (w2.event != "trigger" || w2.site.rfind(mapPrefix, 0) != 0) continue;
                            for (const auto& te : world.entities()) {
                                if (te->obj != w2.object || te->obj->removed || (te->classname != "trigger_use" && te->classname != "trigger_use_touch")) continue;
                                // the trigger's bounds centre (a brush entity's origin is often 0,0,0 with the brush offset baked in)
                                const auto tov = te->obj->get("origin");
                                iw2::game::Vec3 to = tov.isVector() ? tov.asVector() : iw2::game::Vec3{0, 0, 0}, tmn, tmx;
                                const auto tmv = te->obj->get("model");
                                if (tmv.isString() && world.submodelBounds(tmv.asString(), tmn, tmx))
                                    for (int k = 0; k < 3; ++k) to[k] += (tmn[k] + tmx[k]) * 0.5f;
                                if (std::fabs(to[0] - vo[0]) < 300.0f && std::fabs(to[1] - vo[1]) < 300.0f && std::fabs(to[2] - vo[2]) < 300.0f) return true;
                            }
                        }
                        return false;
                    };
                    // A vehicle without a team field is an enemy only when an axis actor stands within 200 units and no ally does (the
                    // flak88 guns have axis crews on them; downtown_assault's intro tank has the allied squad around it).
                    const auto enemyVehicle = [&](const iw2::game::Entity& v, const std::string& site) {
                        const auto st = v.obj->get("script_team"), tm = v.obj->get("team");
                        if ((st.isString() && st.asString() == "axis") || (tm.isString() && tm.asString() == "axis")) return true;
                        if ((st.isString() && st.asString() == "allies") || (tm.isString() && tm.asString() == "allies")) return false;
                        const bool mapOwnWait = site.rfind(mapPrefix, 0) == 0; // the map's own script waits for its death (rhine's five tanks)
                        if (site.find("_flak88.gsc") != std::string::npos) return true; // flak88 guns are always the enemy's (newvillers, 88ridge)
                        const auto vo = v.obj->get("origin").asVector();
                        bool axisNear = false, alliesNear = false;
                        for (const auto& a : world.entities()) {
                            if (!a->isActor || !world.isAlive(*a)) continue;
                            const auto ao = a->obj->get("origin").asVector();
                            if (std::fabs(ao[0] - vo[0]) > 200.0f || std::fabs(ao[1] - vo[1]) > 200.0f || std::fabs(ao[2] - vo[2]) > 200.0f) continue;
                            const auto at = a->obj->get("team");
                            if (at.isString() && at.asString() == "axis") axisNear = true;
                            if (at.isString() && at.asString() == "allies") alliesNear = true;
                        }
                        return (axisNear || mapOwnWait) && !alliesNear;
                    };
                    if (killGate && std::getenv("IW2_AUTOPLAY_DEBUG")) { // debug: hill400_defend's mortar-stage counters
                        const auto lv = world.vm().level();
                        std::printf("%s  level counters: mortarTeamsDeployed %s eliminated %s required %s slots %s\n", head, lv->get("mortarteamsdeployed").toString().c_str(),
                                    lv->get("mortarteamseliminated").toString().c_str(), lv->get("mortarteamsrequired").toString().c_str(), lv->get("mortarteamslots").toString().c_str());
                    }
                    if (killGate && std::getenv("IW2_AUTOPLAY_DEBUG")) // debug: what the "death" waits are on
                        for (const auto& w : waiters)
                            if (w.event == "death")
                                for (const auto& e : world.entities())
                                    if (e->obj == w.object)
                                        std::printf("%s  death wait on #%d %s health %s team %s removed %d protected %d (%s)\n", head, e->number, e->classname.c_str(), e->obj->get("health").toString().c_str(), e->obj->get("team").toString().c_str(), int(e->obj->removed), int(protectedEntity(e->obj)), w.site.c_str());
                    // Up to 20 per gate, actors first (a hold-out wave's mortar teams must die in one gate: hill400_defend's "snipe the
                    // mortar" stage ends only when every team is gone), then vehicles and other health-bearing entities.
                    for (int pass = 0; pass < 2 && killGate; ++pass)
                    for (const auto& w : waiters) {
                        if (w.event != "death" || killed >= 20) continue;
                        for (const auto& e : world.entities())
                            if (e->obj == w.object && (pass == 0) == e->isActor && !e->obj->removed && e.get() != world.player() && e->number != world.player()->usingVehicle && killed < 20 &&
                                (e->isActor ? world.isAlive(*e) : (e->obj->get("health").isNumber() && e->obj->get("health").asInt() > 0)) && // vehicles, flak guns, turrets, models with health
                                !(e->obj->get("team").isString() && e->obj->get("team").asString() == "allies") && // never friendlies (missionfailed)
                                (!e->vehicle || (!plantable(*e) && enemyVehicle(*e, w.site))) && // vehicles only when they are the enemy's and carry no planting trigger (downtown_assault's / tankhunt's tanks are planted, not shot)
                                !unsealedMortarTeam(*e) && !protectedEntity(e->obj)) { // an entity another thread guards with a missionfailed handler (beltot's prisoner)
                                bool dup = false;
                                for (const auto& gc : gateCands) dup = dup || gc.first == e.get();
                                if (dup) continue;
                                gateCands.push_back({e.get(), deathSeen.first(w.object).value_or(t)});
                                ++killed; // counts candidates here; the kills below
                            }
                    }
                    // Oldest wave first: waits that appeared more than 120 s after the oldest candidate's belong to a later stage (bergstein's
                    // final-house guys spawn when the player is inside; killing them together with the MG42 gunner completes the house before
                    // the script has added its objective, and the objective waits for a notify that has already gone). The next gate takes them.
                    static const float killWave = std::getenv("IW2_AUTOPLAY_WAVE") ? float(std::atof(std::getenv("IW2_AUTOPLAY_WAVE"))) : 120.0f;
                    if (!gateCands.empty()) {
                        float oldest = gateCands[0].second;
                        for (const auto& gc : gateCands) oldest = std::min(oldest, gc.second);
                        killed = 0;
                        for (const auto& gc : gateCands)
                            if (gc.second <= oldest + killWave) { world.debugDamage(*gc.first, 100000); ++killed; }
                        laterWaves = size_t(killed) < gateCands.size();
                    }
                    const char* what = "death-waited entities";
                    if (killed == 0 && killGate) {
                        what = "axis actors";
                        for (const auto& e : world.entities()) {
                            const auto team = e->obj->get("team");
                            if (e->isActor && !e->obj->removed && world.isAlive(*e) && team.isString() && team.asString() == "axis" && !unsealedMortarTeam(*e) && !protectedEntity(e->obj)) {
                                world.debugDamage(*e, 100000);
                                ++killed;
                            }
                        }
                    }
                    if (killed > 0) {
                        char buf[256];
                        std::snprintf(buf, sizeof buf, "%skilled %d %s", head, killed, what);
                        autoplayLog.push_back(buf);
                        std::cout << buf << "\n";
                        lastActionT = t; ++actionsSinceProgress;
                        // A later wave is still waiting: when this kill brings no progress, the next gate takes it after the stall time instead
                        // of after two more trigger chases (breakout's start-of-level stragglers cost four gates, 140 s each, and the
                        // objective that needed the last wave started 240 s before the run ended).
                        if (laterWaves) actionsSinceProgress = 3;
                    } else {
                        // 3. --autoplay-force: notify the level event a level-script thread waits for (masks bugs; listed in the report)
                        std::string forced;
                        if (autoplayForce) // the map's own scripts' level waits first (maps/<map>*.gsc), then the library's (maps/_*.gsc)
                            for (const std::string& prefix : {mapPrefix, std::string("maps/")}) {
                                for (const auto& w : waiters)
                                    if (w.object == world.vm().level() && w.site.rfind(prefix, 0) == 0 && std::find(forcedEvents.begin(), forcedEvents.end(), w.event) == forcedEvents.end()) { forced = w.event; break; }
                                if (!forced.empty()) break;
                            }
                        if (!forced.empty()) {
                            forcedEvents.push_back(forced);
                            autoplayLog.push_back(head + std::string("forced level notify ") + forced);
                            std::cout << autoplayLog.back() << "\n";
                            world.vm().notify(world.vm().level(), forced, {});
                            lastActionT = t; ++actionsSinceProgress;
                        } else {
                            // 4. a real stall: record the level-script wait sites (maps/*.gsc, not the animscripts)
                            ++stallCount;
                            std::map<std::string, int> sites;
                            for (const auto& d : world.vm().describeThreads())
                                if (d.rfind("maps/", 0) == 0) ++sites[d];
                            size_t reached = 0;
                            for (const auto& n : targets) reached += seenNotifies.count(n);
                            autoplayLog.push_back(head + std::string("stall: no progress for ") + std::to_string(int(stallSecs)) + " s, " + std::to_string(sites.size()) + " level-script wait sites" +
                                                  (targets.empty() ? std::string() : ", reached " + std::to_string(reached) + " of " + std::to_string(targets.size()) + " stages"));
                            std::cout << autoplayLog.back() << "\n";
                            for (const auto& [k, n] : sites) autoplayLog.push_back("    x" + std::to_string(n) + " " + k);
                            { // soft-lock analysis at the stall: the AI-group waits and the flood spawners that stopped short
                                const auto sl = iw2::game::analyzeSoftlocks(world);
                                for (const auto& l : iw2::game::formatSoftlockReport(sl, false)) autoplayLog.push_back("    " + l);
                            }
                            lastActionT = t; actionsSinceProgress = 0;
                        }
                    }
                    } // markerDrive
                }
            }
            if (!menuAnswers.empty())
                for (const auto& cmd : world.takeClientCommands())
                    if (cmd.name == "popupopen") {
                        const int idx = std::atoi(cmd.arg.c_str());
                        std::cout << "menu opened: " << (size_t(idx) < world.menuNames().size() ? world.menuNames()[size_t(idx)] : "?") << "\n";
                        if (menuAnswered < menuAnswers.size()) {
                            std::cout << "menu response: " << menuAnswers[menuAnswered] << "\n";
                            world.menuResponse(idx, menuAnswers[menuAnswered++]);
                        }
                    }
            for (const auto& [e, o0] : before) {
                if (e->obj->removed) continue;
                const auto o = e->obj->get("origin").asVector();
                const float v = std::sqrt((o[0] - o0[0]) * (o[0] - o0[0]) + (o[1] - o0[1]) * (o[1] - o0[1])) * 20.0f;
                auto& st = moveStatsBy[e->ai.movemode];
                st.frames++;
                st.sum += v;
                st.stalls += v < 1.0f;
                st.max = std::max(st.max, v);
            }
        }
        for (const auto& [mode, st] : moveStatsBy)
            std::printf("move stats movemode %d: %d actor frames, mean %.1f u/s, max %.1f, stalled frames %d\n", mode,
                        st.frames, st.frames ? st.sum / st.frames : 0.0, st.max, st.stalls);
        if (playerShoots) std::cout << "player hits " << playerHits << "\n";
        if (shootBarrels) {
            int whole = 0, broken = 0;
            for (const auto& e : world.entities()) {
                if (e->obj->removed || e->classname != "script_model" || e->obj->get("targetname").toString() != "explodable_barrel") continue;
                const std::string m = e->obj->get("model").toString();
                if (m.find("prop_barrel_piece") != std::string::npos) ++broken;
                else if (m.find("prop_barrel_benzin") != std::string::npos) ++whole;
            }
            std::cout << "barrels: " << broken << " exploded, " << whole << " whole\n";
        }
        if (binocStrikeAt >= 0)
            std::printf("binoc-strike: target #%d %s, %d shells landed\n", strikeTarget ? strikeTarget->number : -1,
                        strikeTargetDead ? ("destroyed by shell " + std::to_string(strikeKillShell)).c_str() : "survived", strikeImpacts);
        if (controls) {
            std::cout << "controls: weapon " << pweapon.name() << ", events";
            for (const auto& [k, n] : weaponEvents) std::cout << " " << k << "x" << n;
            std::cout << "\n";
        }
        for (int i = 0; i < 16; ++i) {
            const auto& o = world.objectives()[size_t(i)];
            if (o.state) std::cout << "objective " << i << " state " << o.state << " " << o.text << "\n";
        }
        if (auto ch = lastChange ? lastChange : world.dueLevelChange())
            std::cout << "level change to " << ch->map << (ch->failed ? " (failed)" : "") << (ch->victoryScreen ? " (victory screen)" : "") << "\n";
        if (world.player()) { // the player's weapons at the end of the run
            const auto& inv = world.inventory(*world.player());
            std::cout << "player weapons:";
            for (const auto& w : inv.owned) std::cout << " " << w;
            std::cout << "; current " << world.player()->obj->get("$weapon").toString() << ", offhand " << inv.offhand << ", slots [" << inv.slot[1] << ", " << inv.slot[2] << "]\n";
        }
        {
            int played = 0;
            for (const auto& [k, n] : soundsPlayed) played += n;
            std::cout << "sound aliases " << aliases.size() << "; sounds started " << played << " (" << soundsPlayed.size()
                      << " aliases)";
            if (std::getenv("IW2_SOUND_LIST"))
                for (const auto& [k, n] : soundsPlayed) std::cout << "; " << k << " x" << n;
            for (const auto& [k, n] : soundsUnknown) std::cout << "; unknown " << k << " x" << n;
            std::cout << "\n";
        }
        const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

        std::cout << "simulated " << seconds << " s in " << wall << " s; entities " << world.entities().size() << ", nodes "
                  << world.nodes().size() << ", live threads " << world.vm().liveThreadCount() << ", runtime errors "
                  << world.vm().errors().size() << "\n";
        {
            std::map<std::string, int> states;
            const iw2::game::Entity* mover = nullptr;
            for (const auto& e : world.entities())
                if (e->isActor && !e->obj->removed) {
                    ++states[e->animScript];
                    if (!mover && e->animScript == "move") mover = e.get();
                }
            int alive = 0, dead = 0;
            for (const auto& e : world.entities())
                if (e->isActor) (world.isAlive(*e) ? alive : dead)++;
            std::cout << "actors alive " << alive << ", dead " << dead << "; player health " << world.player()->obj->get("health").toString() << (world.playerOnTurret() ? "; player on turret " + world.playerTurretWeapon() : std::string()) << "\n";
            std::cout << "shots " << world.stats.shots << ", hits " << world.stats.hits << ", kills " << world.stats.kills << "; grenades "
                      << world.stats.grenades << ", exploded " << world.stats.grenadeExplosions << "; bullet impacts " << world.stats.bulletImpacts << ", penetrations " << world.stats.bulletPenetrations << ", player noise events " << world.stats.playerNoise << ", actor noise events " << world.stats.actorNoise << ", actor foliage sounds " << world.stats.actorFoliage << ", floating actor reports " << world.stats.floatingActors << ", ground trace hit/miss " << world.stats.groundHit << "/" << world.stats.groundMiss << ", follow links/releases " << world.stats.followLinks << "/" << world.stats.followReleases << ", grenade away-flee/cower/plane-retry " << world.stats.grenadeFlee << "/" << world.stats.grenadeCower << "/" << world.stats.grenadeFleeRetry << "\n";
            std::cout << "actor animscripts:";
            for (const auto& [k, v] : states) std::cout << " " << k << "=" << v;
            std::cout << "\n";
            for (const auto& e : world.entities())
                if (e->isActor && e->animScript == "combat" && e->anim) {
                    std::cout << "combat actor anim state:\n" << e->anim->debugString();
                    break;
                }
            for (const auto& e : world.entities())
                if (e->isActor && e->animScript == "death" && e->anim) {
                    std::cout << "death actor anim state:\n" << e->anim->debugString();
                    break;
                }
            {
                // Weapon drop on death (death.gsc → DropAIWeapon → dropweapon): corpses still holding a gun, items spawned.
                int corpses = 0, armed = 0, items = 0;
                for (const auto& e : world.entities()) {
                    if (e->obj->removed) continue;
                    if (e->classname.rfind("weapon_", 0) == 0) ++items;
                    if (!e->isActor || !e->ai.corpse) continue;
                    ++corpses;
                    for (const auto& a : e->attachments)
                        if (a.tag == "tag_weapon_right" || a.tag == "tag_weapon_left") { ++armed; break; }
                }
                std::cout << "corpses " << corpses << ", still holding a gun " << armed << ", weapon items " << items << "\n";
            }
            if (mover) std::cout << "a moving actor is at " << mover->obj->get("origin").toString() << "\n";
        }
        if (const char* tp = std::getenv("IW2_TRIGGER_DUMP"); tp) { // debug: bounds of the brush entities whose targetname starts with tp
            for (const auto& e : world.entities()) {
                const auto tn = e->obj->get("targetname"), tg = e->obj->get("target");
                iw2::game::Vec3 mn{}, mx{};
                const auto has = [&](const iw2::script::Value& v) { return v.isString() && v.asString().rfind(tp, 0) == 0; };
                if (e->obj->removed || !(has(tn) || has(tg))) continue; // triggers are often found by `target` (getent(name, "target"))
                const auto m = e->obj->get("model");
                if (m.isString() && world.submodelBounds(m.asString(), mn, mx)) {
                    const auto o = e->obj->get("origin");
                    const iw2::game::Vec3 ov = o.isVector() ? o.asVector() : iw2::game::Vec3{0, 0, 0};
                    std::printf("trigger %s %s -> %s mins %.0f,%.0f,%.0f maxs %.0f,%.0f,%.0f\n", e->classname.c_str(), tn.isString() ? tn.asString().c_str() : "-",
                                tg.isString() ? tg.asString().c_str() : "-", mn[0] + ov[0],
                                mn[1] + ov[1], mn[2] + ov[2], mx[0] + ov[0], mx[1] + ov[1], mx[2] + ov[2]);
                }
            }
        }
        if (const char* team = std::getenv("IW2_ACTOR_DUMP")) { // debug: every living actor of the team (or "all") with origin and script_noteworthy
            for (const auto& e : world.entities()) {
                if (!e->isActor || e->obj->removed) continue;
                const auto t = e->obj->get("team");
                if (std::string(team) != "all" && !(t.isString() && t.asString() == team)) continue;
                const auto o = e->obj->get("origin"), nw = e->obj->get("script_noteworthy");
                std::printf("actor #%d %s %s %s health %s\n", e->number, e->classname.c_str(), o.toString().c_str(), nw.isString() ? nw.asString().c_str() : "-", e->obj->get("health").toString().c_str());
            }
        }
        if (const char* en = std::getenv("IW2_ENT_DUMP")) { // debug: classname, targetname, target, origin of one entity (by number)
            for (const auto& e : world.entities())
                if (e->number == std::atoi(en)) {
                    const auto o = e->obj->get("origin"), tn = e->obj->get("targetname"), tg = e->obj->get("target");
                    std::printf("entity #%d %s targetname %s target %s origin %s removed %d\n", e->number, e->classname.c_str(), tn.isString() ? tn.asString().c_str() : "-", tg.isString() ? tg.asString().c_str() : "-", o.toString().c_str(), int(e->obj->removed));
                }
        }
        if (const char* pre = std::getenv("IW2_THREADS_PREFIX")) { // debug: every live thread whose wait site starts with the prefix
            for (const auto& d : world.vm().describeThreads())
                if (d.rfind(pre, 0) == 0) std::cout << "thread " << d << "\n";
        }
        {
            std::map<std::string, int> waits;
            for (const auto& d : world.vm().describeThreads())
                if (d.rfind("animscripts/", 0) == 0 && d.find("battlechatter") == std::string::npos && d.find("init.gsc") == std::string::npos && d.find("squadmanager") == std::string::npos) ++waits[d];
            std::vector<std::pair<int, std::string>> top;
            for (const auto& [k, v] : waits) top.push_back({v, k});
            std::sort(top.rbegin(), top.rend());
            std::cout << "top animscript waits:\n";
            for (size_t i = 0; i < top.size() && i < 15; ++i) std::cout << "  " << top[i].first << " " << top[i].second << "\n";
            for (const auto& [n, k] : top)
                if (k.find("death") != std::string::npos) std::cout << "  death wait: " << n << " " << k << "\n";
        }
        std::map<std::string, int> errs;
        for (const auto& e : world.vm().errors()) ++errs[e];
        int shown = 0;
        for (const auto& [e, n] : errs)
            if (shown++ < 25) std::cout << "  error x" << n << ": " << e << "\n";
        std::vector<std::pair<int, std::string>> top;
        for (const auto& [f, n] : world.missingBuiltins()) top.push_back({n, f});
        std::sort(top.rbegin(), top.rend());
        for (const char* n : {"mis_01", "mis_02", "mis_03", "mis_04", "ui_nextMission", "mis_difficulty"}) std::cout << "cvar " << n << " = " << world.cvars[n] << "\n";
        std::cout << "unimplemented built-ins called: " << top.size() << "\n";
        for (size_t i = 0; i < top.size() && i < 60; ++i) std::cout << "  " << top[i].second << " x" << top[i].first << "\n";
        if (autoplay) std::cout << "autoplay: " << autoplayLog.size() << " log lines, " << stallCount << " stalls, " << forcedEvents.size() << " forced notifies\n";
        if (!reportFile.empty()) { // --report FILE: uncapped, deterministic (no wall time) summary for tools/script_sweep.sh
            std::ofstream r(reportFile);
            r << "map " << argv[2] << "\n";
            r << "seed " << (std::getenv("IW2_SCRIPT_SEED") ? std::getenv("IW2_SCRIPT_SEED") : "1") << "\n";
            r << "seconds " << seconds << "\n";
            r << "sim_ms " << world.timeMs() << "\n";
            int loopKills = 0;
            for (const auto& e : world.vm().errors())
                if (e.find("potential infinite loop") != std::string::npos) ++loopKills;
            r << "runtime_errors " << world.vm().errors().size() << "\n";
            r << "loop_guard_kills " << loopKills << "\n";
            r << "unimplemented_builtins " << top.size() << "\n";
            r << "live_threads " << world.vm().liveThreadCount() << "\n";
            r << "notifies " << seenNotifies.size() << "\n";
            r << "saves " << savesSeen << "\n";
            r << "stalls " << stallCount << "\n";
            r << "forced " << forcedEvents.size() << "\n";
            const auto softlock = iw2::game::analyzeSoftlocks(world);
            world.fireMon.endRun();
            for (const char* team : {"axis", "allies"}) {
                const auto it = world.fireMon.teams().find(team);
                const iw2::game::FireMonitor::TeamTotals t = it == world.fireMon.teams().end() ? iw2::game::FireMonitor::TeamTotals{} : it->second;
                char fb[160];
                std::snprintf(fb, sizeof fb, "ai_shots_%s %d\nai_combat_secs_%s %.1f\nai_sight_secs_%s %.1f\nai_shots_per_min_%s %.1f\n", team, t.shots, team, t.combatSecs, team, t.sightSecs, team, t.shotsPerMinute());
                r << fb;
            }
            r << "silent_shooters " << world.fireMon.silent().size() << "\n";
            r << "silent_unexplained " << world.fireMon.unexplainedSilent() << "\n";
            r << "inventory_checked " << (inventoryChecked ? 1 : 0) << "\n";
            r << "inventory_lost " << inventoryLost << "\n";
            r << "inventory_unexplained " << inventoryUnexplained << "\n";
            r << "softlock_groups " << softlock.softlockGroups() << "\n";
            r << "softlock_groups_unwaited " << softlock.unwaitedSoftlockGroups() << "\n";
            r << "short_spawners " << softlock.shortSpawners.size() << "\n";
            r << "dead_spawn_waits " << softlock.deadSpawnWaitCount() << "\n";
            r << "short_spawners_antispawn " << softlock.shortAntispawn << "\n";
            r << "short_spawners_live " << softlock.shortLive << "\n";
            {
                size_t reached = 0;
                for (const auto& n : targets) reached += seenNotifies.count(n);
                r << "targets_total " << targets.size() << "\n";
                r << "targets_reached " << reached << "\n";
            }
            if (auto ch = lastChange ? lastChange : world.dueLevelChange())
                r << "level_change " << ch->map << (ch->failed ? " failed" : ch->victoryScreen ? " victory" : ch->persistent ? " persistent" : " load") << "\n";
            else
                r << "level_change none\n";
            if (world.player()) r << "player_health " << world.player()->obj->get("health").toString() << "\n";
            r << "[errors]\n";
            for (const auto& [e, n] : errs) r << n << " " << e << "\n";
            r << "[builtins]\n";
            for (const auto& [n, f2] : top) r << n << " " << f2 << "\n";
            r << "[objectives]\n";
            for (int i = 0; i < 16; ++i)
                if (world.objectives()[size_t(i)].state) r << i << " " << world.objectives()[size_t(i)].state << " " << world.objectives()[size_t(i)].text << "\n";
            r << "[objective_positions]\n";
            for (int i = 0; i < 16; ++i)
                for (int n = 0; n < 8; ++n) {
                    const auto& p = world.objectives()[size_t(i)].positions[size_t(n)];
                    if (p[0] == 0 && p[1] == 0 && p[2] == 0) continue;
                    r << i << " " << n << " " << p[0] << " " << p[1] << " " << p[2] << "\n";
                }
            // A visible objective at (0, 0, 0) shows no star (the compass skips a zero position): every such change during the run.
            for (const auto& l : zeroPositionLines) r << "zero " << l << "\n";
            r << "[brush_calls]\n";
            for (const auto& [k, n] : brushCalls) r << k << " x" << n << "\n";
            r << "[objective_zero_calls]\n";
            for (const auto& [k, n] : objectiveZeroCalls) r << k << " x" << n << "\n";
            r << "[notifies]\n";
            for (const auto& l : notifyTimeline) r << l << "\n";
            r << "[autoplay]\n";
            for (const auto& l : autoplayLog) r << l << "\n";
            r << "[targets_missed]\n";
            for (const auto& n : targets)
                if (!seenNotifies.count(n)) r << n << "\n";
            r << "[level_waits]\n";
            std::map<std::string, int> sites;
            for (const auto& d : world.vm().describeThreads())
                if (d.rfind("maps/", 0) == 0) ++sites[d];
            for (const auto& [k, n] : sites) r << n << " " << k << "\n";
            r << "[firerate]\n"; // docs/debug-flags.md "Fire rate": silent shooters (enemy in sight, firing animation, no shot)
            for (const auto& [team, t] : world.fireMon.teams()) {
                char fb[160];
                std::snprintf(fb, sizeof fb, "team %s shots %d combat_secs %.1f sight_secs %.1f shots_per_min %.1f fire_anim_starts %d", team.c_str(), t.shots, t.combatSecs, t.sightSecs, t.shotsPerMinute(), t.animStarts);
                r << fb << "\n";
            }
            for (const auto& ss : world.fireMon.silent()) {
                char fb[384];
                std::snprintf(fb, sizeof fb, "SILENT-SHOOTER #%d %s %s at %.0f,%.0f,%.0f from %.1f s: enemy in sight %.1f s, %d firing animation starts, no shot, suppressed %.1f s (told %.1f s), moving %.1f s, melee %.1f s, mostly in %s, reason %s", ss.number, ss.classname.c_str(),
                              ss.team.c_str(), ss.pos[0], ss.pos[1], ss.pos[2], ss.startSecs, ss.visibleSecs, ss.animStarts, ss.suppressedSecs, ss.hidingSecs, ss.movingSecs, ss.meleeSecs, ss.mainScript.empty() ? "-" : ss.mainScript.c_str(), ss.reason().empty() ? "unexplained" : ss.reason().c_str());
                r << fb << "\n";
            }
            r << "[inventory]\n"; // docs/debug-flags.md "Inventory across level changes"
            for (const auto& l : inventoryLines) r << l << "\n";
            r << "[softlock]\n"; // docs/debug-flags.md: AI-group waits, spawner statistics, level waits that no thread names
            r << "untouched_spawners " << softlock.untouchedSpawners << "\n";
            for (const auto& l : iw2::game::formatSoftlockReport(softlock, true)) r << l << "\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
