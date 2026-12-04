// Multiplayer mounted machine guns, the life of a mount (docs/spec/turrets.md "Multiplayer"): the host's own gun flashes
// with the weapon's viewFlashEffect and another client's with worldFlashEffect; getting off levels the view and keeps its
// yaw; of two clients that press use in one frame one gets the gun; a gunner that is killed, put into another session
// state or leaves the server frees the gun, and so does a fast restart; a gun given the duck or the prone turret weapon
// sets the matching turret bit and stance. Needs IW2_MAIN.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/world.h"

using iw2::game::Entity;
using iw2::game::World;
using iw2::script::Value;
using V3 = iw2::script::Vec3;

static int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

namespace {

void run(World& w, int frames) {
    for (int i = 0; i < frames; ++i) w.frame();
}

std::vector<Entity*> turretsOf(World& w) {
    std::vector<Entity*> out;
    for (const auto& e : w.entities())
        if (e->turret && !e->obj->removed) out.push_back(e.get());
    return out;
}

V3 behind(Entity& t, V3& look) {
    const V3 o = t.obj->get("origin").asVector(), a = t.obj->get("angles").asVector();
    const float yaw = a[1] * float(M_PI) / 180.0f;
    look = {0, a[1], 0};
    return V3{o[0] - std::cos(yaw) * 34.0f, o[1] - std::sin(yaw) * 34.0f, o[2] - 20.0f};
}

std::string field(World& w, const std::string& weapon, const char* key) {
    const auto* d = w.weapon(weapon);
    if (!d) return {};
    const auto it = d->find(key);
    return it == d->end() ? std::string() : it->second;
}

// Flashes at the turret's tag_flash since the last call: {viewFlashEffect, worldFlashEffect}.
std::pair<int, int> flashes(World& w, Entity& t) {
    const std::string view = field(w, t.turret->weapon, "viewflasheffect"), world = field(w, t.turret->weapon, "worldflasheffect");
    CHECK(!view.empty() && !world.empty() && view != world);
    std::pair<int, int> n{0, 0};
    for (const auto& fx : w.takeFxEvents())
        if (fx.entity == t.number && fx.tag == "tag_flash") n.first += fx.path == view, n.second += fx.path == world;
    return n;
}

struct Scene {
    World w;
    int c0 = -1, c1 = -1, c2 = -1;
    Entity *p0 = nullptr, *p1 = nullptr, *p2 = nullptr;
    Scene(iw2::fs::Vfs& vfs, bool dedicated) : w(vfs, "mp_carentan", true) {
        w.vm().setLoopGuardIterations(200000u);
        w.cvars["mapname"] = "mp_carentan";
        w.cvars["scr_dm_timelimit"] = "0";
        if (dedicated) w.mpSetDedicated();
        w.mpStart("dm");
        for (int* c : {&c0, &c1, &c2}) {
            *c = w.mpConnect(c == &c0 ? "first" : c == &c1 ? "second" : "third");
            w.mpBegin(*c);
            run(w, 1);
            w.mpAutoJoin(*c);
        }
        run(w, 10);
        refresh();
    }
    void refresh() {
        p0 = w.mpClientEntity(c0);
        p1 = w.mpClientEntity(c1);
        p2 = w.mpClientEntity(c2);
    }
    // Client c gets on gun t (a use press from behind it).
    bool mount(int c, Entity* p, Entity& t) {
        V3 look;
        p->obj->set("origin", Value(behind(t, look)));
        w.mpSetView(c, look, 60.0f);
        for (uint32_t b : {0u, 8u, 0u}) {
            w.mpSetButtons(c, b);
            w.frame();
        }
        return w.mpClientOnTurret(c);
    }
    bool freeGun(Entity& t) const { return !t.turret->inUse && !t.turret->owner && !(t.turret->flags & 0x800u); }
};

// The host's own gun and another client's: which flash, and the view after getting off.
void ownGun(iw2::fs::Vfs& vfs) {
    Scene s(vfs, false);
    World& w = s.w;
    CHECK(s.p0 && s.p1 && s.p0 == w.player());
    auto guns = turretsOf(w);
    CHECK(guns.size() >= 2);
    if (!s.p0 || !s.p1 || guns.size() < 2) return;
    Entity& t = *guns[0];
    V3 look;
    s.p0->obj->set("origin", Value(behind(t, look)));
    World::PlayerCommand c;
    c.viewAngles = look;
    for (uint32_t b : {0u, 8u, 0u}) {
        c.buttons = b;
        w.setPlayerCommand(c);
        w.frame();
    }
    CHECK(w.playerOnTurret());
    // Aimed up and to the side, firing.
    c.viewAngles = {look[0] - 9.0f, look[1] + 17.0f, 0};
    c.buttons = 1;
    w.setPlayerCommand(c);
    w.takeFxEvents();
    const int shots0 = t.turret->fireCount;
    run(w, 10);
    const auto own = flashes(w, t);
    std::cout << "own gun: " << own.first << " view flashes, " << own.second << " world flashes for " << t.turret->fireCount - shots0 << " shots\n";
    CHECK(t.turret->fireCount > shots0 && own.first == t.turret->fireCount - shots0 && own.second == 0);
    CHECK(std::fabs(t.turret->pitch + 9.0f) < 0.01f && std::fabs(t.turret->yaw - 17.0f) < 0.01f);
    // Off: the view comes back level with the yaw it had (0x810b9a4 -> 0x810a708 -> SetClientViewAngle with the entity's angles).
    c.buttons = 0;
    w.setPlayerCommand(c);
    w.frame();
    (void)w.takePlayerViewAngles();
    c.buttons = 8;
    w.setPlayerCommand(c);
    w.frame();
    c.buttons = 0;
    w.setPlayerCommand(c);
    w.frame();
    CHECK(!w.playerOnTurret());
    const auto va = w.takePlayerViewAngles();
    CHECK(va.has_value());
    if (va) {
        std::cout << "own gun: view after getting off " << (*va)[0] << " " << (*va)[1] << " " << (*va)[2] << "\n";
        CHECK(std::fabs((*va)[0]) < 0.001f && std::fabs(std::remainder((*va)[1] - (look[1] + 17.0f), 360.0f)) < 0.01f && std::fabs((*va)[2]) < 0.001f);
    }
    CHECK(w.takeTurretRelease().has_value());
    // Another client on the same gun: the host sees the world flash.
    c.viewAngles = look;
    s.p0->obj->set("origin", Value(V3{look[0], look[1], 0})); // anywhere away
    {
        const V3 o = t.obj->get("origin").asVector();
        s.p0->obj->set("origin", Value(V3{o[0] - 400.0f, o[1] - 400.0f, o[2] + 300.0f}));
    }
    w.setPlayerCommand(c);
    CHECK(s.mount(s.c1, s.p1, t));
    w.mpSetButtons(s.c1, 1);
    w.takeFxEvents();
    const int shots1 = t.turret->fireCount;
    run(w, 10);
    const auto other = flashes(w, t);
    std::cout << "another client's gun: " << other.first << " view flashes, " << other.second << " world flashes for " << t.turret->fireCount - shots1 << " shots\n";
    CHECK(t.turret->fireCount > shots1 && other.second == t.turret->fireCount - shots1 && other.first == 0);
    CHECK(w.vm().errors().empty());
}

// Two clients behind one gun press use in the same frame: one gets it, the other stays on foot and can take it later.
void twoOnOne(iw2::fs::Vfs& vfs) {
    Scene s(vfs, true);
    World& w = s.w;
    auto guns = turretsOf(w);
    CHECK(s.p0 && s.p1 && !guns.empty());
    if (!s.p0 || !s.p1 || guns.empty()) return;
    Entity& t = *guns[0];
    V3 look;
    const V3 at = behind(t, look);
    const float yaw = look[1] * float(M_PI) / 180.0f;
    const V3 side{-std::sin(yaw) * 9.0f, std::cos(yaw) * 9.0f, 0};
    s.p0->obj->set("origin", Value(V3{at[0] + side[0], at[1] + side[1], at[2]}));
    s.p1->obj->set("origin", Value(V3{at[0] - side[0], at[1] - side[1], at[2]}));
    for (uint32_t b : {0u, 8u, 0u}) {
        for (int c : {s.c0, s.c1}) {
            w.mpSetView(c, look, 60.0f);
            w.mpSetButtons(c, b);
        }
        w.frame();
    }
    const bool on0 = w.mpClientOnTurret(s.c0), on1 = w.mpClientOnTurret(s.c1);
    std::cout << "two clients, one gun: first " << on0 << " second " << on1 << "\n";
    CHECK(on0 != on1);
    Entity* user = on0 ? s.p0 : s.p1;
    Entity* other = on0 ? s.p1 : s.p0;
    const int cu = on0 ? s.c0 : s.c1, co = on0 ? s.c1 : s.c0;
    CHECK(t.turret->inUse && t.turret->owner == user->obj);
    // The gun in use is not offered to the other; he keeps pressing and stays off.
    for (int i = 0; i < 6; ++i) {
        w.mpSetButtons(co, i & 1 ? 8u : 0u);
        w.frame();
        CHECK(!w.mpClientOnTurret(co) && w.mpClientOnTurret(cu));
    }
    CHECK(w.mpState().clients[size_t(co)].turretUse.turret == nullptr);
    // The user gets off; the other can take it.
    w.mpSetButtons(co, 0);
    for (uint32_t b : {8u, 0u}) {
        w.mpSetButtons(cu, b);
        w.frame();
    }
    CHECK(!w.mpClientOnTurret(cu) && s.freeGun(t));
    CHECK(s.mount(co, other, t));
    CHECK(t.turret->owner == other->obj);
    CHECK(w.vm().errors().empty());
}

// A gunner that dies, becomes a spectator or leaves the server frees the gun; so does a fast restart.
void endings(iw2::fs::Vfs& vfs) {
    Scene s(vfs, true);
    World& w = s.w;
    auto guns = turretsOf(w);
    CHECK(s.p0 && s.p1 && s.p2 && guns.size() >= 2);
    if (!s.p0 || !s.p1 || !s.p2 || guns.size() < 2) return;
    Entity& t = *guns[0];
    uint32_t bits = 0;
    int lock = 0;
    auto offClean = [&](int c, const char* what) {
        const bool off = !w.mpClientOnTurret(c) && w.mpClientTurretUse(c, bits, lock) == nullptr && bits == 0 && lock == 0;
        const auto& u = w.mpState().clients[size_t(c)].turretUse;
        std::cout << what << ": client off " << off << ", gun free " << s.freeGun(t) << ", fire countdown " << t.turret->fireCountdownMs << "\n";
        CHECK(off);
        CHECK(u.turret == nullptr && !(u.eFlags & 0x300u) && u.viewLocked == 0);
        CHECK(s.freeGun(t));
    };
    // Killed while firing.
    CHECK(s.mount(s.c0, s.p0, t));
    w.mpSetButtons(s.c0, 1);
    run(w, 6);
    CHECK(t.turret->fireCountdownMs > 0);
    w.mpDebugDamage(s.c0, s.c1, 500, "MOD_RIFLE_BULLET");
    run(w, 3);
    CHECK(s.p0->obj->get("sessionstate").toString() != "playing");
    offClean(s.c0, "killed on the gun");
    const int shots = t.turret->fireCount;
    run(w, 30);
    CHECK(t.turret->fireCount == shots);               // attack still held by the dead client: nothing fires
    CHECK(t.turret->fireCountdownMs == 0);             // the fire loop ended
    CHECK(std::fabs(t.turret->yaw) < 0.01f && std::fabs(t.turret->pitch - t.turret->dropPitch) < 0.01f); // back at rest
    w.mpSetButtons(s.c0, 0);
    // Put into the spectators while on the gun.
    CHECK(s.mount(s.c1, s.p1, t));
    s.p1->obj->set("sessionstate", Value(std::string("spectator")));
    run(w, 2);
    offClean(s.c1, "spectator on the gun");
    // Leaves the server while on the gun.
    CHECK(s.mount(s.c2, s.p2, t));
    w.mpSetButtons(s.c2, 1);
    run(w, 4);
    w.mpDisconnect(s.c2);
    run(w, 2);
    std::cout << "left the server on the gun: gun free " << s.freeGun(t) << "\n";
    CHECK(s.freeGun(t));
    const int shots2 = t.turret->fireCount;
    run(w, 20);
    CHECK(t.turret->fireCount == shots2);
    CHECK(w.vm().errors().empty());
}

void restart(iw2::fs::Vfs& vfs) {
    Scene s(vfs, true);
    World& w = s.w;
    auto guns = turretsOf(w);
    CHECK(s.p0 && !guns.empty());
    if (!s.p0 || guns.empty()) return;
    const int number = guns[0]->number;
    CHECK(s.mount(s.c0, s.p0, *guns[0]));
    w.mpSetButtons(s.c0, 1);
    run(w, 5);
    const int restarts = w.mpRestarts();
    CHECK(w.mpQueueFastRestart());
    run(w, 3);
    CHECK(w.mpRestarts() == restarts + 1);
    w.mpSetButtons(s.c0, 0);
    run(w, 40);
    s.refresh();
    Entity* t = nullptr;
    for (Entity* g : turretsOf(w))
        if (g->number == number) t = g;
    CHECK(t != nullptr);
    if (!t || !s.p0) return;
    uint32_t bits = 0;
    int lock = 0;
    std::cout << "fast restart on the gun: client on " << w.mpClientOnTurret(s.c0) << ", gun in use " << t->turret->inUse << ", shots " << t->turret->fireCount << "\n";
    CHECK(!w.mpClientOnTurret(s.c0) && w.mpClientTurretUse(s.c0, bits, lock) == nullptr && bits == 0);
    CHECK(s.freeGun(*t) && t->turret->fireCount == 0 && t->turret->fireCountdownMs == 0);
    if (s.p0->obj->get("sessionstate").toString() != "playing") w.mpAutoJoin(s.c0);
    run(w, 10);
    s.refresh();
    CHECK(s.p0 && s.p0->obj->get("sessionstate").toString() == "playing");
    if (s.p0) CHECK(s.mount(s.c0, s.p0, *t)); // and it can be used again
    CHECK(w.vm().errors().empty());
}

// The duck and prone turret weapons (no stock map places them): the turret bit and the stance follow the weapon's stance
// (0x810c3de: prone 0x100, duck 0x200, stand both), the fire rate its fireTime, and getting off gives the stance back.
void variants(iw2::fs::Vfs& vfs) {
    struct Variant { const char* weapon; uint32_t bits; int stance; };
    for (const Variant& v : {Variant{"mg42_bipod_stand_mp", 0x300u, 0}, Variant{"mg42_bipod_duck_mp", 0x200u, 1}, Variant{"mg42_bipod_prone_mp", 0x100u, 2},
                             Variant{"30cal_stand_mp", 0x300u, 0}, Variant{"30cal_prone_mp", 0x100u, 2}}) {
        Scene s(vfs, true);
        World& w = s.w;
        auto guns = turretsOf(w);
        CHECK(s.p0 && !guns.empty() && w.weapon(v.weapon));
        if (!s.p0 || guns.empty() || !w.weapon(v.weapon)) continue;
        Entity& t = *guns[0];
        w.debugSetTurretWeapon(t, v.weapon);
        run(w, 2);
        CHECK(t.turret->weapon == v.weapon && t.turret->stance == v.stance);
        CHECK(s.mount(s.c0, s.p0, t));
        uint32_t bits = 0;
        int lock = 0;
        CHECK(w.mpClientTurretUse(s.c0, bits, lock) == &t);
        const float fireTime = float(std::atof(field(w, v.weapon, "firetime").c_str()));
        const float spread = float(std::atof(field(w, v.weapon, "playerspread").c_str()));
        CHECK(fireTime > 0 && t.turret->playerSpread == spread);
        w.mpSetButtons(s.c0, 1);
        const int shots0 = t.turret->fireCount;
        run(w, 40);
        const int shots = t.turret->fireCount - shots0;
        const int want = int(std::lround(2.0f / std::max(fireTime, 0.05f)));
        std::cout << v.weapon << ": turret bits " << std::hex << bits << std::dec << ", " << shots << " shots in 2 s (fireTime " << fireTime << "), spread " << spread << "\n";
        CHECK(bits == v.bits);
        CHECK(std::abs(shots - want) <= 1);
        w.mpSetButtons(s.c0, 0);
        run(w, 1);
        for (uint32_t b : {8u, 0u}) {
            w.mpSetButtons(s.c0, b);
            w.frame();
        }
        CHECK(!w.mpClientOnTurret(s.c0) && s.freeGun(t));
        CHECK(w.vm().errors().empty());
    }
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    ownGun(vfs);
    twoOnOne(vfs);
    endings(vfs);
    restart(vfs);
    variants(vfs);
    std::cout << (failures ? "mpturretlife: FAILED\n" : "mpturretlife: ok\n");
    return failures ? 1 : 0;
}
