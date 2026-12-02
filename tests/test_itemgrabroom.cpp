// Using a weapon item the player does not own needs room for its rounds (BG_CanItemBeGrabbed 0x4fad50 by use, 0x4dcc00 > 0;
// docs/spec/grenades.md "Using a weapon item"): with the item's ammunition pool already full nothing is taken, the client gets
// GAME_CANT_GET_PRIMARY_WEAP_MESSAGE (0x521bc9) and the held weapons stay; with one round of room the swap happens. Needs IW2_MAIN.
#include "fs/vfs.h"
#include "game/world.h"
#include "script/vm.h"

#include <cstdlib>
#include <iostream>

using namespace iw2::game;

static int failures = 0;
#define CHECK(c)                                                                     \
    do {                                                                             \
        if (!(c)) {                                                                  \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #c "\n"; \
            ++failures;                                                              \
        }                                                                            \
    } while (0)

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "item grab room test skipped (IW2_MAIN not set)\n";
        return 0;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    World w(vfs, "toujane");
    w.start();
    for (int i = 0; i < 5; ++i) w.frame();
    Inventory& inv = w.inventory(*w.player());
    inv = Inventory{};
    w.debugUseWeaponItem("mp40", 0, 0);
    w.debugUseWeaponItem("springfield", 0, 0);
    w.player()->obj->set("$weapon", iw2::script::Value("mp40"));
    CHECK(inv.owned.count("mp40") && inv.owned.count("springfield"));
    const auto* def = w.weapon("kar98k");
    CHECK(def && def->count("ammoname") && def->count("maxammo"));
    if (!def || !def->count("ammoname") || !def->count("maxammo")) return 1;
    const std::string ammo = def->at("ammoname");
    const int maxAmmo = std::atoi(def->at("maxammo").c_str());
    CHECK(!ammo.empty() && maxAmmo > 0);

    // The kar98k pool is full: refused.
    inv.ammo[ammo] = maxAmmo;
    w.takeClientCommands();
    Entity* dropped = w.debugUseWeaponItem("kar98k", 0, 0);
    bool message = false;
    for (const auto& c : w.takeClientCommands())
        if (c.name == "gm" && c.arg == "GAME_CANT_GET_PRIMARY_WEAP_MESSAGE") message = true;
    CHECK(message);
    CHECK(!dropped || dropped->classname != "weapon_mp40");
    CHECK(!inv.owned.count("kar98k") && inv.owned.count("mp40") && inv.owned.count("springfield"));

    // One round of room: the held MP40 is swapped for it.
    inv.ammo[ammo] = maxAmmo - 1;
    w.debugUseWeaponItem("kar98k", 0, 0);
    CHECK(inv.owned.count("kar98k") && !inv.owned.count("mp40"));
    std::cout << (failures ? "FAILED\n" : "item grab room test OK\n");
    return failures ? 1 : 0;
}
