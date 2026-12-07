// Multiplayer location scaling of a client's damage (docs/spec/mp-pmove.md "Location scaling"): the inflictor's weapon table,
// no helmet-piercing rule, the MP default table for weapons that are not bullets. Needs the game files (IW2_MAIN).

#include "game/bulletdamage.h"
#include "game/world.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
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

float num(iw2::game::World& w, const std::string& weapon, const char* key) {
    const auto* d = w.weapon(weapon);
    if (!d) return -1;
    const auto it = d->find(key);
    return it == d->end() ? 1.0f : float(std::atof(it->second.c_str()));
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) return 1;
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    iw2::game::World w(vfs, "mp_carentan", true);
    w.mpStart("dm");
    const int c0 = w.mpConnect("shooter");
    w.mpBegin(c0);
    w.frame();
    w.mpAutoJoin(c0);
    for (int i = 0; i < 5; ++i) w.frame();
    CHECK(w.player() != nullptr);
    // A bolt-action rifle's helmet value stays the helmet value (no piercing in multiplayer).
    CHECK(std::fabs(w.debugLocMultiplier("kar98k_mp", "helmet") - num(w, "kar98k_mp", "lochelmet")) < 1e-5f);
    CHECK(std::fabs(w.debugLocMultiplier("thompson_mp", "torso_lower") - num(w, "thompson_mp", "loctorsolower")) < 1e-5f);
    // A few complete bullet results (distance damage 0x811fb7c x the weapon's location value, truncated): the original's MP
    // values. An MP40 round in the helmet or the head at close range does 45 x 3 = 135 and kills a full-health player.
    {
        struct Row { const char* weapon; const char* loc; float dist; int expect; };
        const Row rows[] = {{"mp40_mp", "helmet", 200, 135}, {"mp40_mp", "head", 200, 135}, {"mp40_mp", "neck", 200, 67},
                            {"mp40_mp", "torso_upper", 200, 45}, {"mp40_mp", "left_foot", 200, 45}, {"mp40_mp", "helmet", 2500, 30},
                            {"thompson_mp", "helmet", 200, -1}, {"kar98k_mp", "helmet", 500, -1}, {"kar98k_mp", "torso_upper", 500, -1},
                            {"colt_mp", "head", 200, -1}};
        for (const Row& r : rows) {
            const auto* def = w.weapon(r.weapon);
            CHECK(def != nullptr);
            if (!def) continue;
            const int base = iw2::game::bulletDamageAtDistance(*def, true, r.dist);
            const int dmg = int(float(base) * w.debugLocMultiplier(r.weapon, r.loc));
            std::cout << r.weapon << " " << r.loc << " at " << r.dist << ": " << base << " x " << w.debugLocMultiplier(r.weapon, r.loc)
                      << " = " << dmg << "\n";
            if (r.expect >= 0) CHECK(dmg == r.expect);
        }
    }
    // No weapon: the MP default table (torso_lower 0.8 there, 1.0 is the initial value of the table).
    CHECK(std::fabs(w.debugHitLocationMultiplier("torso_lower") - 0.8f) < 1e-5f);
    // The teleport bit follows the spawn count.
    CHECK(iw2::game::mpTeleportBit(1) == 2 && iw2::game::mpTeleportBit(2) == 0);
    CHECK(iw2::game::mpTeleportBit(w.mpState().clients[size_t(c0)].spawnCount) == (w.mpState().clients[size_t(c0)].spawnCount % 2) * 2);
    // Radius damage (docs/spec/mp-pmove.md): an explosion in the open beside the player sees all five points.
    iw2::game::Entity* p = w.player();
    if (p) {
        const auto o = p->obj->get("origin").asVector();
        CHECK(w.debugMpRadiusVisibility(*p, {o[0] + 30, o[1], o[2] + 40}) > 0.3f);
        // Far below the map, solid ground stands between: nothing is seen.
        CHECK(w.debugMpRadiusVisibility(*p, {o[0], o[1], o[2] - 4000}) == 0.0f);
        // finishPlayerDamage takes health, keeps the hit for the host's movement.
        const int h = p->obj->get("health").asInt();
        (void)w.takePlayerKnockbacks();
        w.debugDamageAt(*p, p, 10, {1, 0, 0}, "torso_upper");
        for (int i = 0; i < 2; ++i) w.frame();
        CHECK(p->obj->get("health").asInt() < h);
        const auto knocks = w.takePlayerKnockbacks();
        CHECK(knocks.size() == 1 && knocks[0].mp);
    }
    // A helmet kill is a head shot (docs/spec/mp-players.md "Hit locations"): the obituary carries the head shot means of death
    // (event byte 8, killiconheadshot), as a head kill does; a torso kill with the same means of death does not.
    if (p) {
        const char* locs[] = {"helmet", "head", "torso_upper"};
        for (const char* loc : locs) {
            const int c1 = w.mpConnect(std::string("victim_") + loc); // a fresh victim per hit: a dead client stays dead here
            w.mpBegin(c1);
            w.frame();
            w.mpAutoJoin(c1);
            for (int i = 0; i < 5; ++i) w.frame();
            iw2::game::Entity* v = w.mpState().clients[size_t(c1)].ent;
            CHECK(v != nullptr);
            if (!v) continue;
            (void)w.takeMpObituaries();
            w.debugDamageAt(*v, p, 1000, {1, 0, 0}, loc, p, "MOD_RIFLE_BULLET");
            for (int i = 0; i < 3; ++i) w.frame();
            const auto obits = w.takeMpObituaries();
            CHECK(obits.size() == 1);
            if (obits.size() != 1) continue;
            const bool headShot = obits[0].modByte && obits[0].mod == 8;
            CHECK(headShot == (std::string(loc) != "torso_upper"));
            if (headShot) CHECK(w.mpObituaryLine(obits[0]).icon == "killiconheadshot");
        }
    }
    std::cout << (failures ? "FAILED\n" : "ok\n");
    return failures ? 1 : 0;
}
