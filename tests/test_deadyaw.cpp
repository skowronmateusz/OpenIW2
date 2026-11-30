// The dead view's yaw (docs/spec/campaign.md "Death screen"): when the player dies, LookAtKiller (0x527cd0) stores the
// yaw towards the attacker, truncated to an integer, in the player state; the dead view turns to it. Needs the game data
// (IW2_MAIN=<game main dir>); skipped without it.
#include "fs/vfs.h"
#include "game/world.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

using namespace iw2::game;
using iw2::script::Value;
using iw2::script::Vec3;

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
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "dead yaw test skipped (IW2_MAIN not set)\n";
        return 0;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    World w(vfs, "decoytrenches");
    w.start();
    w.spawnAllActors();
    for (int i = 0; i < 20; ++i) w.frame();
    Entity* killer = nullptr;
    for (const auto& e : w.entities())
        if (e->isActor && !e->obj->removed && e->obj->get("health").isNumber() && e->obj->get("health").asInt() > 0) killer = e.get();
    CHECK(killer && w.player());
    if (!killer || !w.player()) return 1;
    CHECK(!w.playerDeadYaw()); // alive: no dead yaw
    const Vec3 p = w.player()->obj->get("origin").asVector();
    killer->obj->set("origin", Value(Vec3{p[0] - 100.0f, p[1] + 100.0f, p[2]})); // north-west of the player: 135 degrees
    w.debugDamageAt(*w.player(), killer, 100000, {1, -1, 0}, "");
    CHECK(w.player()->obj->get("health").asInt() <= 0);
    CHECK(w.playerDeadYaw().has_value());
    if (w.playerDeadYaw()) {
        const float yaw = *w.playerDeadYaw();
        std::cout << "dead yaw " << yaw << "\n";
        CHECK(yaw == std::trunc(yaw));
        CHECK(std::fabs(yaw - 135.0f) <= 1.0f);
    }
    // A kill by oneself with another inflictor (the player's own grenade) faces that inflictor (0x527cd0 tests the attacker against the
    // player and falls back to the inflictor). A second world: the first player is dead.
    World w2(vfs, "decoytrenches");
    w2.start();
    w2.spawnAllActors();
    for (int i = 0; i < 20; ++i) w2.frame();
    Entity* grenade = nullptr;
    for (const auto& e : w2.entities())
        if (e->isActor && !e->obj->removed && e->obj->get("health").isNumber() && e->obj->get("health").asInt() > 0) grenade = e.get();
    CHECK(grenade && w2.player());
    if (!grenade || !w2.player()) return 1;
    const Vec3 q = w2.player()->obj->get("origin").asVector();
    grenade->obj->set("origin", Value(Vec3{q[0] + 50.0f, q[1] - 50.0f, q[2]})); // south-east: 315 degrees
    w2.debugDamageAt(*w2.player(), w2.player(), 100000, {-1, 1, 0}, "", grenade);
    CHECK(w2.playerDeadYaw().has_value() && std::fabs(*w2.playerDeadYaw() - 315.0f) <= 1.0f);
    std::cout << (failures ? "FAIL\n" : "dead yaw test passed\n");
    return failures ? 1 : 0;
}
