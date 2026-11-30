// info_player_start drops to the floor at level time 100 (think 0x4e82b0, docs/spec/entities.md "info_player_start"): duhoc_assault's start
// point stands about 49.6 above the floor, rhine's more than 128 (the sweep ends at z - 128), cityhall's is on the floor already. Needs IW2_MAIN.
#include "fs/vfs.h"
#include "game/world.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>
#include <vector>
#include <utility>

using namespace iw2::game;

static int failures = 0;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                                \
        }                                                                              \
    } while (0)

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "startdrop test skipped (IW2_MAIN not set)\n";
        return 0;
    }
    namespace fs = std::filesystem;
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    auto startZ = [](World& w) {
        for (const auto& e : w.entities())
            if (e->classname == "info_player_deathmatch" && e->obj->get("origin").isVector()) return e->obj->get("origin").asVector()[2];
        return -99999.0f;
    };
    for (const auto& c : {std::pair<const char*, float>{"duhoc_assault", 1145.41f}, {"rhine", 89.0f}, {"cityhall", 32.0f}}) {
        World w(vfs, c.first);
        w.start();
        const float z0 = startZ(w);
        CHECK(w.timeMs() < 100);
        CHECK(std::fabs(startZ(w) - z0) < 1e-3f); // the level starts at time 50: the think is not due
        w.frame();                                 // time 100
        CHECK(std::fabs(startZ(w) - c.second) < 0.05f);
        const float z1 = startZ(w);
        for (int i = 0; i < 10; ++i) w.frame();
        CHECK(startZ(w) == z1); // thinks once
    }
    // MP: the MP executable's spawn table has no entry for info_player_start or the mp_*_spawn classes (checked at 0x1d9b30..0x1d9bd0 of
    // its table), so the point stays a plain entity: not renamed, not dropped at 100 ms; the floor placement of MP spawns is the script
    // method placespawnpoint (test mpdm). A world with such a point runs well past 100 ms without a crash.
    for (const char* map : {"mp_toujane", "mp_breakout"}) {
        World w(vfs, map, true);
        w.mpStart("dm");
        std::vector<std::pair<Entity*, Vec3>> starts;
        for (const auto& e : w.entities())
            if (e->obj->get("classname").toString() == "info_player_start" && e->obj->get("origin").isVector())
                starts.push_back({e.get(), e->obj->get("origin").asVector()});
        CHECK(!starts.empty());
        for (int i = 0; i < 40; ++i) w.frame();
        CHECK(w.timeMs() > 100);
        for (const auto& [e, o] : starts) {
            CHECK(e->classname == "info_player_start");
            CHECK(e->obj->get("origin").asVector() == o);
        }
    }
    if (failures) return 1;
    std::cout << "startdrop test passed\n";
    return 0;
}
