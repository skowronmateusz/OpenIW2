// Turret shots and turret use in a level (docs/spec/turrets.md "Turret shot" and "Player use"). Needs the game files (IW2_MAIN).
// - An engaged entity without contents (a script_origin) is shot along the barrel even with the aim flag (0x51acf0).
// - An actor the barrel meets: after convergence the shot goes to the aim point (offset 0x5501e0), while converging it is the near
//   miss (0x550740, about sqrt(1350) to the side), and at close range the near miss leaves the 0.95 cone and the barrel stays.
// - useby on a turret the player is on gets him on again (0x51db50), and deleting the turret then releases him where useby
//   found him (G_FreeEntity -> 0x51da40 -> 0x51b3d0), with his stance back.
#include "fs/vfs.h"
#include "game/world.h"
#include "script/vm.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>

using namespace iw2::game;
using iw2::script::Value;
using iw2::script::Vec3;

static int failures = 0;
#define CHECK(c)                                                                     \
    do {                                                                             \
        if (!(c)) {                                                                  \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #c "\n"; \
            ++failures;                                                              \
        }                                                                            \
    } while (0)

static Vec3 sub(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
static float dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static Vec3 unit(Vec3 v) {
    const float l = std::sqrt(dot(v, v));
    return {v[0] / l, v[1] / l, v[2] / l};
}
static float angleDeg(const Vec3& a, const Vec3& b) { return std::acos(std::fmin(1.0f, dot(unit(a), unit(b)))) * 57.29578f; }

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "turret shot world test skipped (IW2_MAIN not set)\n";
        return 0;
    }
    const auto dir = std::filesystem::temp_directory_path() / ("iw2_test_turretshotworld_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "maps");
    std::ofstream(dir / "maps/turretshotworld.gsc") << "shoot()\n{\n\tself shootturret();\n}\n"
                                                       "useanddelete(p)\n{\n\tself useby(p);\n\tself delete();\n}\n"
                                                       "mkorg(o)\n{\n\tlevel.org = spawn(\"script_origin\", o);\n}\n";
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    vfs.mountDirectory(dir.string());
    World w(vfs, "decoytrenches");
    w.start();
    for (int i = 0; i < 5; ++i) w.frame();
    Entity* turret = nullptr;
    Entity* actor = nullptr;
    for (const auto& e : w.entities()) {
        if (e->turret && !e->obj->removed && !e->turret->inUse && !turret) turret = e.get();
        if (e->isActor && !e->isSpawner && !e->obj->removed && !actor) actor = e.get();
    }
    CHECK(turret && actor);
    if (!turret || !actor) return 1;
    TurretState& ts = *turret->turret;
    auto shoot = [&](Vec3& from, Vec3& forward) {
        w.takeFxEvents();
        w.vm().start("maps/turretshotworld", "shoot", {}, Value(turret->obj));
        for (const auto& f : w.takeFxEvents())
            if (f.entity == turret->number && f.tag == "tag_flash") {
                from = f.origin;
                forward = f.forward;
                return true;
            }
        return false;
    };

    // The barrel, levelled: a shot with nothing engaged (no frame runs between the shots, so the angles stay).
    ts.pitch = 0;
    ts.yaw = 0;
    ts.engaged.reset();
    ts.flags &= ~0x40u;
    Vec3 muzzle{}, barrel{};
    CHECK(shoot(muzzle, barrel));

    // A script_origin straight ahead, engaged, aim point 20 units beside the barrel line: along the barrel all the same.
    const Vec3 ahead{muzzle[0] + barrel[0] * 300.0f, muzzle[1] + barrel[1] * 300.0f, muzzle[2] + barrel[2] * 300.0f};
    w.vm().start("maps/turretshotworld", "mkorg", {Value(ahead)}, Value(w.player()->obj));
    Entity* orgp = nullptr;
    for (const auto& e : w.entities())
        if (!e->obj->removed && e->obj == w.vm().level()->get("org").asObject()) orgp = e.get();
    CHECK(orgp != nullptr);
    if (!orgp) return 1;
    Entity& org = *orgp;
    const Vec3 side = unit(Vec3{-barrel[1], barrel[0], 0});
    const Vec3 aim{ahead[0] + side[0] * 20.0f, ahead[1] + side[1] * 20.0f, ahead[2]};
    ts.engaged = org.obj;
    ts.flags |= 0x40u;
    ts.aimPoint = aim;
    ts.engageStartMs = -1000000;
    Vec3 m{}, d{};
    CHECK(shoot(m, d));
    CHECK(angleDeg(d, barrel) < 0.01f);

    // An actor the barrel meets (box from its origin up 72): converged -> towards the aim point, within the 8-unit offset.
    actor->obj->set("origin", Value(Vec3{ahead[0], ahead[1], ahead[2] - 36.0f}));
    ts.engaged = actor->obj;
    ts.flags |= 0x40u;
    ts.aimPoint = aim;
    ts.engageStartMs = -1000000;
    int toAim = 0;
    for (int i = 0; i < 20; ++i) {
        CHECK(shoot(m, d));
        if (angleDeg(d, sub(aim, m)) < 2.5f && angleDeg(d, barrel) > 1.0f) ++toAim;
    }
    CHECK(toAim == 20);
    // Converging (the engagement just started): the near miss, about sqrt(1350) = 36.7 units off the aim point at 300 units.
    int missed = 0;
    for (int i = 0; i < 20; ++i) {
        ts.engageStartMs = 1LL << 40; // far in the future: the convergence time is left
        CHECK(shoot(m, d));
        const float a = angleDeg(d, sub(aim, m));
        if (a > 5.0f && a < 9.0f) ++missed;
    }
    CHECK(missed == 20);
    // Close range: the actor 30 units ahead; the near miss is outside the 0.95 cone, so the barrel direction stays.
    const Vec3 close{muzzle[0] + barrel[0] * 30.0f, muzzle[1] + barrel[1] * 30.0f, muzzle[2] + barrel[2] * 30.0f};
    actor->obj->set("origin", Value(Vec3{close[0], close[1], close[2] - 36.0f}));
    ts.aimPoint = close;
    for (int i = 0; i < 5; ++i) {
        CHECK(shoot(m, d));
        CHECK(angleDeg(d, barrel) < 0.01f);
    }
    ts.engaged.reset();
    ts.flags &= ~0x40u;

    // useby + delete with the player on the gun.
    Entity* p = w.player();
    const Vec3 start = p->obj->get("origin").asVector();
    w.debugUseItem(*turret);
    for (int i = 0; i < 3; ++i) w.frame();
    CHECK(w.playerOnTurret());
    const Vec3 onGun = p->obj->get("origin").asVector();
    CHECK(std::fabs(onGun[0] - start[0]) + std::fabs(onGun[1] - start[1]) > 1.0f);
    w.vm().start("maps/turretshotworld", "useanddelete", {Value(p->obj)}, Value(turret->obj));
    for (int i = 0; i < 3; ++i) w.frame();
    CHECK(!w.playerOnTurret());
    const Vec3 after = p->obj->get("origin").asVector();
    // Released where useby found him (+1 up), not where he first got on.
    CHECK(std::fabs(after[0] - onGun[0]) < 0.5f && std::fabs(after[1] - onGun[1]) < 0.5f);
    std::filesystem::remove_all(dir);
    std::cout << (failures ? "FAILED\n" : "turret shot world test OK\n");
    return failures ? 1 : 0;
}
