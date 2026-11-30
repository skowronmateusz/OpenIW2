// A weapon item whose weapon the player already owns (Pickup_Weapon 0x521170, the owned branch 0x521656): by use or by touch only its
// rounds are taken: stock + clip of the item go through the ammo add (capped at maxAmmo, the excess is lost), the item is used up and
// sends "trigger" with the player and undefined; no room for rounds: by use the message GAME_PICKUP_CANTCARRYMOREAMMO and the item
// stays. Also: switchtoweapon returns whether the weapon is owned, giveweapon replaces an offhand without rounds, takeweapon removes
// the owned altWeapon chain. Needs IW2_MAIN=<game main dir>.
#include "fs/vfs.h"
#include "game/world.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>

using namespace iw2::game;
using iw2::script::Value;

static int failures = 0;
#define CHECK(c)                                                                        \
    do {                                                                                \
        if (!(c)) { std::cout << "FAIL line " << __LINE__ << ": " #c "\n"; ++failures; } \
    } while (0)

static bool hasCommand(const std::vector<ClientCommand>& cmds, const std::string& name, const std::string& argStart) {
    for (const auto& c : cmds)
        if (c.name == name && c.arg.rfind(argStart, 0) == 0) return true;
    return false;
}

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "owned item test skipped (IW2_MAIN not set)\n";
        return 0;
    }
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("iw2_test_itemowned_" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir / "maps");
    fs::create_directories(dir / "weapons/sp");
    // Two synthetic weapons: an alternate chain (no shipped single-player weapon has an altWeapon) and a second offhand of a class.
    std::ofstream(dir / "weapons/sp/zz_alta") << "WEAPONFILE\\weaponType\\bullet\\weaponClass\\rifle\\weaponSlot\\primary\\altWeapon\\zz_altb\\clipSize\\5\\maxAmmo\\20\\ammoName\\zz_ammo\\clipName\\zz_clip\\";
    std::ofstream(dir / "weapons/sp/zz_altb") << "WEAPONFILE\\weaponType\\bullet\\weaponClass\\rifle\\clipSize\\5\\maxAmmo\\20\\ammoName\\zz_ammo\\clipName\\zz_clip\\";
    std::ofstream(dir / "maps/itemowned.gsc")
        << "spawnitem(x)\n{\n\tlevel.fired = 0;\n\tlevel.old = 1;\n\tlevel.item = spawn(\"weapon_mp40\", (x, 0, 0), 1);\n"
           "\tlevel.item waittill(\"trigger\", who, old);\n\tlevel.fired = level.fired + 1;\n\tlevel.old = old;\n}\n"
           "spawnhere()\n{\n\tlevel.fired = 0;\n\tlevel.item = spawn(\"weapon_mp40\", self.origin, 1);\n"
           "\tlevel.item waittill(\"trigger\", who, old);\n\tlevel.fired = level.fired + 1;\n}\n"
           "sw(name)\n{\n\tlevel.r = self switchtoweapon(name);\n}\n"
           "give(name)\n{\n\tself giveweapon(name);\n}\n"
           "take(name)\n{\n\tself takeweapon(name);\n}\n"
           "offhand(name)\n{\n\tself switchtooffhand(name);\n}\n";
    for (int i = 1; i <= 4; ++i) {
        std::ofstream(dir / ("weapons/sp/zz_oh" + std::to_string(i)))
            << "WEAPONFILE\\weaponType\\grenade\\offhandClass\\frag\\clipSize\\1\\maxAmmo\\4\\ammoName\\zz_oha" << i << "\\clipName\\zz_ohc" << i << "\\";
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    vfs.mountDirectory(dir.string());
    World w(vfs, "toujane");
    w.start();
    for (int i = 0; i < 5; ++i) w.frame();
    Entity& p = *w.player();
    auto run = [&](const char* fn, std::vector<Value> args = {}) {
        w.vm().start("maps/itemowned", fn, std::move(args), Value(p.obj));
        for (int i = 0; i < 2; ++i) w.frame();
    };
    auto field = [&](const char* wp, const char* key) {
        const auto* d = w.weapon(wp);
        const auto it = d ? d->find(key) : decltype(d->end())();
        return d && it != d->end() ? it->second : std::string();
    };
    const std::string ammoName = field("mp40", "ammoname"), clipName = field("mp40", "clipname");
    const int maxAmmo = std::atoi(field("mp40", "maxammo").c_str());
    CHECK(maxAmmo > 40 && !ammoName.empty());

    Inventory& inv = w.inventory(p);
    inv = Inventory{};
    w.debugUseWeaponItem("mp40", 0, 0); // owns the MP40 now
    CHECK(inv.owned.count("mp40"));
    auto find = [&](double x) -> Entity* {
        for (const auto& e : w.entities())
            if (!e->obj->removed && e->classname == "weapon_mp40" && std::fabs(e->obj->get("origin").asVector()[0] - float(x)) < 1.0f) return e.get();
        return nullptr;
    };

    // Use with room for part of the item's rounds: the excess is lost and the item is used up (g_weaponAmmoPools is off).
    inv.ammo[ammoName] = maxAmmo - 10;
    run("spawnitem", {Value(700.0f)});
    Entity* item = find(700);
    CHECK(item != nullptr);
    if (!item) return 1;
    item->obj->set("$ammoStock", Value(int32_t(30)));
    item->obj->set("$ammoClip", Value(int32_t(8)));
    w.takeClientCommands();
    w.debugUseItem(*item);
    for (int i = 0; i < 3; ++i) w.frame();
    CHECK(inv.ammo[ammoName] == maxAmmo);
    CHECK(item->obj->removed);
    CHECK(w.vm().level()->get("fired").asInt() == 1);
    CHECK(!w.vm().level()->get("old").isObject());
    CHECK(hasCommand(w.takeClientCommands(), "gm", "GAME_PICKUP_AMMO"));

    // Use with no room: the refusal message, the item stays, nothing is notified.
    run("spawnitem", {Value(710.0f)});
    item = find(710);
    CHECK(item != nullptr);
    if (!item) return 1;
    w.takeClientCommands();
    w.debugUseItem(*item);
    for (int i = 0; i < 3; ++i) w.frame();
    CHECK(!item->obj->removed);
    CHECK(w.vm().level()->get("fired").asInt() == 0);
    CHECK(inv.ammo[ammoName] == maxAmmo);
    CHECK(hasCommand(w.takeClientCommands(), "gm", "GAME_PICKUP_CANTCARRYMOREAMMO"));
    item->obj->set("origin", Value(iw2::script::Vec3{9000, 9000, 9000})); // out of the way

    // Touch: the same rounds rule; with no room nothing happens and no message is printed.
    run("spawnhere");
    item = nullptr;
    if (w.vm().level()->get("item").isObject())
        for (const auto& e : w.entities())
            if (e->obj == w.vm().level()->get("item").asObject()) item = e.get();
    CHECK(item != nullptr);
    for (int i = 0; i < 3; ++i) w.frame();
    CHECK(item && !item->obj->removed);
    inv.ammo[ammoName] = maxAmmo - 5;
    w.takeClientCommands();
    for (int i = 0; i < 3; ++i) w.frame();
    CHECK(inv.ammo[ammoName] == maxAmmo);
    CHECK(item && item->obj->removed);
    CHECK(w.vm().level()->get("fired").asInt() == 1);

    // switchtoweapon: true for an owned weapon (which becomes the scripted selection), false for a weapon the player does not own.
    run("give", {Value("colt")});
    run("sw", {Value("colt")});
    CHECK(w.vm().level()->get("r").truthy());
    CHECK(p.obj->get("$weapon").toString() == "colt");
    run("take", {Value("colt")});
    p.obj->set("$weapon", Value("mp40"));
    run("sw", {Value("colt")});
    CHECK(!w.vm().level()->get("r").truthy());
    CHECK(p.obj->get("$weapon").toString() == "mp40");

    // takeweapon removes the owned part of the altWeapon chain with the weapon (0x4dc99c).
    CHECK(w.weapon("zz_alta") && w.weapon("zz_altb"));
    run("give", {Value("zz_alta")});
    CHECK(inv.owned.count("zz_alta") && inv.owned.count("zz_altb"));
    run("take", {Value("zz_alta")});
    CHECK(!inv.owned.count("zz_alta") && !inv.owned.count("zz_altb"));

    // giveweapon of an offhand weapon (0x531e30): the first one is selected; a later one replaces the selection only when the selected one
    // has no rounds, then by the first owned weapon of the class that has rounds, else by itself.
    inv.offhand.clear();
    run("give", {Value("zz_oh1")});
    CHECK(inv.offhand == "zz_oh1");
    inv.clip["zz_ohc1"] = 1;
    run("give", {Value("zz_oh2")});
    CHECK(inv.offhand == "zz_oh1"); // the selected one still has a round
    inv.clip["zz_ohc1"] = 0;
    run("give", {Value("zz_oh3")});
    CHECK(inv.offhand == "zz_oh3"); // no owned weapon of the class has rounds: the new one
    inv.clip["zz_ohc2"] = 1;
    run("give", {Value("zz_oh4")});
    CHECK(inv.offhand == "zz_oh2"); // the owned one with rounds

    // An unknown weapon name (and "none") is a script error: the thread stops before it can store the result.
    w.vm().level()->set("r", Value(int32_t(5)));
    for (const char* bad : {"zz_nosuch", "none"}) {
        try {
            run("sw", {Value(bad)});
        } catch (const std::exception&) {
        }
        CHECK(w.vm().level()->get("r").isNumber() && w.vm().level()->get("r").asInt() == 5);
    }

    fs::remove_all(dir);
    std::cout << (failures ? "FAILED\n" : "owned item test OK\n");
    return failures ? 1 : 0;
}
