// OpenIW2 extension (docs/spec/grenades.md "Dropping a cooked grenade on death"): a player who dies while cooking a grenade drops it
// live with the fuse that is left; it explodes normally and is credited to its owner. Options iw2_grenadeCook and iw2_grenadeDropOnDeath.
// Single-player world with the shipped data (IW2_MAIN). The weapon drivers publish the cooked grenade with World::noteCooking.

#include "fs/vfs.h"
#include "game/world.h"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

using iw2::game::Entity;
using iw2::game::Vec3;
using iw2::script::Value;

const Entity* liveGrenade(iw2::game::World& w) {
    for (const auto& e : w.entities())
        if (e->grenade && !e->obj->removed) return e.get();
    return nullptr;
}

enum class Mode { Cooking, DropOff, CookOff, NotCooking, Disarmed };
} // namespace

int main() {
    const char* mainDir = std::getenv("IW2_MAIN");
    if (!mainDir) {
        std::cout << "cook drop test skipped (IW2_MAIN not set)\n";
        return 0;
    }
    for (const Mode mode : {Mode::Cooking, Mode::DropOff, Mode::CookOff, Mode::NotCooking, Mode::Disarmed}) {
        iw2::fs::Vfs vfs;
        vfs.mountDirectory(mainDir);
        iw2::game::World w(vfs, "toujane");
        w.start();
        for (int i = 0; i < 5; ++i) w.frame();
        Entity* p = w.player();
        if (!p) return 1;
        if (mode == Mode::DropOff) w.cvars["iw2_grenadeDropOnDeath"] = "0";
        if (mode == Mode::CookOff) w.cvars["iw2_grenadeCook"] = "0";
        auto& clip = w.inventory(*p).clip["usgrenade"];
        clip = 3;
        const int grenadesBefore = w.stats.grenades;
        if (mode != Mode::NotCooking) w.noteCooking(*p, "fraggrenade", 1200);
        if (mode == Mode::Disarmed) w.noteCooking(*p, std::string(), 0); // thrown / put away before the death
        w.debugDamage(*p, nullptr, 100000, "MOD_UNKNOWN");
        CHECK(!w.isAlive(*p));
        if (mode == Mode::Cooking) {
            const Entity* g = liveGrenade(w);
            CHECK(g != nullptr);
            CHECK(w.stats.grenades == grenadesBefore + 1);
            CHECK(clip == 2); // the round it used up: dropOffhand must not pick the same grenade up again
            if (g) {
                CHECK(g->grenade->parent == p);           // credited to the dead player
                CHECK(g->grenade->weapon == "fraggrenade");
                const int64_t left = g->grenade->explodeMs - w.timeMs();
                CHECK(left > 1100 && left <= 1200);        // the remaining fuse, not the weapon's fuseTime
            }
            // It explodes by itself after the fuse and hurts what is near it, with the owner as the attacker.
            const int explodedBefore = w.stats.grenadeExplosions;
            for (int i = 0; i < 40 && w.stats.grenadeExplosions == explodedBefore; ++i) w.frame();
            CHECK(w.stats.grenadeExplosions == explodedBefore + 1);
            CHECK(liveGrenade(w) == nullptr);
        } else {
            CHECK(liveGrenade(w) == nullptr);
            CHECK(w.stats.grenades == grenadesBefore);
            CHECK(clip == 3);
        }
    }
    if (failures) return 1;
    std::cout << "cook drop tests passed\n";
    return 0;
}
