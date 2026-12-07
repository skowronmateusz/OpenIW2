// OpenIW2 extension iw2_dropAllGrenades (docs/spec/mp.md "Dropped weapons"): a killed MP player drops every offhand grenade with
// rounds left, each as its own pickup carrying its rounds; the shipped scripts drop only the current offhand (the frag grenade).
// Option 0 restores that. Needs the game files (IW2_MAIN).

#include "game/world.h"

#include <cmath>
#include <cstdlib>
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

using iw2::game::Entity;
using iw2::game::World;
using iw2::script::Value;

void run(World& w, int frames) {
    for (int i = 0; i < frames; ++i) w.frame();
}

std::string def(World& w, const std::string& weapon, const char* key) {
    const auto* d = w.weapon(weapon);
    if (!d) return {};
    const auto it = d->find(key);
    return it == d->end() ? std::string() : it->second;
}

std::vector<Entity*> items(World& w, const std::string& cls) {
    std::vector<Entity*> out;
    for (const auto& e : w.entities())
        if (!e->obj->removed && e->classname == cls) out.push_back(e.get());
    return out;
}

void scenario(iw2::fs::Vfs& vfs, bool all) {
    const std::string frag = "frag_grenade_american_mp", smoke = "smoke_grenade_american_mp";
    World w(vfs, "mp_toujane", true);
    if (!all) w.cvars["iw2_dropAllGrenades"] = "0";
    w.mpStart("dm");
    const int c0 = w.mpConnect("a");
    w.mpBegin(c0);
    run(w, 1);
    w.mpAutoJoin(c0);
    const int cv = w.mpConnect("b");
    w.mpBegin(cv);
    run(w, 1);
    w.mpAutoJoin(cv);
    run(w, 2);
    Entity* victim = w.mpClientEntity(c0); // the local client; the other one picks up
    Entity* taker = w.mpClientEntity(cv);
    CHECK(taker && victim && victim->obj->get("sessionstate").toString() == "playing");
    if (!taker || !victim) return;
    // The victim holds frag and smoke grenades (clip-only weapons: the clip is the count) and the frag is the current offhand.
    auto& inv = w.inventory(*victim);
    for (const std::string& g : {frag, smoke}) {
        inv.owned.insert(g);
        inv.clip[def(w, g, "clipname")] = g == frag ? 2 : 1;
        inv.ammo[def(w, g, "ammoname")] = 0;
    }
    inv.offhand = frag;
    // Nothing else holds these classes.
    const auto fragBefore = items(w, "weapon_" + frag).size(), smokeBefore = items(w, "weapon_" + smoke).size();
    w.debugDamage(*victim, 1000);
    run(w, 1);
    CHECK(victim->obj->get("sessionstate").toString() == "dead");
    const auto fr = items(w, "weapon_" + frag), sm = items(w, "weapon_" + smoke);
    CHECK(fr.size() == fragBefore + 1); // the script's dropOffhand: always
    CHECK(sm.size() == smokeBefore + (all ? 1u : 0u));
    if (!all || sm.empty() || fr.empty()) return;
    Entity* f = fr.back();
    Entity* s = sm.back();
    // Their rounds are on them and they do not start on the same spot with the same motion.
    CHECK(s->obj->get("$ammoClip").asInt() == 1 && f->obj->get("$ammoClip").asInt() == 2);
    const auto fo = f->obj->get("origin").asVector(), so = s->obj->get("origin").asVector();
    const auto fv = f->obj->get("$trdelta").asVector(), sv = s->obj->get("$trdelta").asVector();
    CHECK(std::fabs(fv[0] - sv[0]) + std::fabs(fv[1] - sv[1]) > 10.0f);
    (void)fo; (void)so;
    run(w, 40);
    const auto fo2 = f->obj->get("origin").asVector(), so2 = s->obj->get("origin").asVector();
    CHECK(std::hypot(fo2[0] - so2[0], fo2[1] - so2[1]) > 8.0f);
    // Another player picks up the smoke grenades: it gets the rounds.
    { // the taker starts without smoke grenades (the gametype may have given it some)
        auto& ti = w.inventory(*taker);
        for (const char* n : {"smoke_grenade_american_mp", "smoke_grenade_british_mp", "smoke_grenade_russian_mp", "smoke_grenade_german_mp"}) {
            ti.owned.erase(n);
            ti.clip[def(w, n, "clipname")] = 0;
        }
    }
    s->obj->set("origin", taker->obj->get("origin"));
    s->obj->set("$trtype", Value(int32_t(0)));
    s->obj->set("$trbase", taker->obj->get("origin"));
    run(w, 2);
    CHECK(s->obj->removed);
    CHECK(w.inventory(*taker).owned.count(smoke) == 1);
    CHECK(w.inventory(*taker).clip[def(w, smoke, "clipname")] + w.inventory(*taker).ammo[def(w, smoke, "ammoname")] == 1);
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "IW2_MAIN not set, skipped\n";
        return 0;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    scenario(vfs, true);
    scenario(vfs, false);
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "grenadedropall ok\n";
    return 0;
}
