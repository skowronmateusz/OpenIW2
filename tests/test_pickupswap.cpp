// Swapping a carried weapon for one from the ground with the use key (Pickup_Weapon 0x521170, slot choice 0x521394..0x52150c; docs/spec/grenades.md
// "Using a weapon item"): a pistol for a sniper rifle, with the pistol in either slot and held or not, and with a full inventory.
// A key tapped and released between two server frames still counts as a press (the client think runs per user command).
// Needs IW2_MAIN=<game main dir>.
#include "fs/vfs.h"
#include "game/world.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unistd.h>
#include <iostream>

using namespace iw2::game;

static int failures = 0;
#define CHECK(c)                                                                        \
    do {                                                                                \
        if (!(c)) { std::cout << "FAIL line " << __LINE__ << ": " #c "\n"; ++failures; } \
    } while (0)

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "pickup swap test skipped (IW2_MAIN not set)\n";
        return 0;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    World w(vfs, "toujane");
    w.start();
    for (int i = 0; i < 5; ++i) w.frame();
    Inventory& inv = w.inventory(*w.player());
    auto setup = [&](const char* a, const char* b, const char* held) {
        inv = Inventory{};
        w.debugUseWeaponItem(a, 0, 0);
        w.debugUseWeaponItem(b, 0, 0);
        w.player()->obj->set("$weapon", iw2::script::Value(held));
    };
    auto grab = [&](const char* weapon) {
        Entity& item = w.debugSpawnWeaponItem(weapon, w.player()->obj->get("origin").asVector(), {0, 0, 0});
        Entity* d = w.debugUseItem(item);
        for (int i = 0; i < 3; ++i) w.frame();
        return d;
    };
    struct Case { const char* a; const char* b; const char* held; const char* gone; };
    const Case cases[] = {
        {"colt", "thompson", "colt", "colt"},     // pistol in slot 1, held
        {"thompson", "colt", "colt", "colt"},     // pistol in slot 2, held
        {"colt", "thompson", "thompson", "thompson"}, // pistol in slot 1, the other weapon held: that one goes
        {"thompson", "colt", "thompson", "thompson"},
        {"colt", "kar98k", "colt", "colt"},
        {"kar98k", "colt", "colt", "colt"},
        {"colt", "m1garand", "colt", "colt"},
        {"mp40", "colt", "fraggrenade", "mp40"}, // nothing of the slot class held: the slot 1 weapon goes
        {"colt", "mp40", "kar98k_sniper", "colt"},
    };
    for (const Case& c : cases) {
        setup(c.a, c.b, c.held);
        const bool had = inv.owned.count(c.gone) != 0;
        Entity* d = grab("kar98k_sniper");
        std::cout << c.a << "+" << c.b << " held " << c.held << ": sniper=" << inv.owned.count("kar98k_sniper") << " gone=" << !inv.owned.count(c.gone)
                  << " dropped=" << (d ? d->classname : "-") << " slots " << inv.slot[1] << "," << inv.slot[2] << "\n";
        CHECK(had);
        CHECK(inv.owned.count("kar98k_sniper"));
        CHECK(!inv.owned.count(c.gone));
        CHECK(d && d->classname == std::string("weapon_") + c.gone);
    }
    // The use key tapped between two server frames: pressed and released before the next frame runs.
    {
        iw2::fs::Vfs v2;
        v2.mountDirectory(main);
        World s(v2, "toujane");
        s.start();
        for (int i = 0; i < 60; ++i) s.frame();
        Inventory& si = s.inventory(*s.player());
        si = Inventory{};
        s.debugUseWeaponItem("thompson", 0, 0);
        s.debugUseWeaponItem("colt", 0, 0);
        s.player()->obj->set("$weapon", iw2::script::Value("colt"));
        World::PlayerCommand cmd;
        s.setPlayerCommand(cmd);
        Entity& item = s.debugSpawnWeaponItem("kar98k_sniper", {0, 0, 0}, {0, 0, 0});
        auto place = [&] {
            const auto po = s.player()->obj->get("origin").asVector();
            item.obj->set("origin", iw2::script::Value(iw2::script::Vec3{po[0] + 20, po[1], po[2] + 30}));
        };
        place();
        s.frame();
        place();
        s.frame();
        CHECK(s.playerUseHint().weapon == "kar98k_sniper");
        cmd.buttons = 8;
        s.setPlayerCommand(cmd);
        cmd.buttons = 0;
        s.setPlayerCommand(cmd);
        place();
        s.frame();
        for (int i = 0; i < 3; ++i) s.frame();
        CHECK(!si.owned.count("colt"));
        CHECK(si.owned.count("kar98k_sniper"));
    }
    std::cout << (failures ? "FAILED\n" : "pickup swap test OK\n");
    return failures ? 1 : 0;
}
