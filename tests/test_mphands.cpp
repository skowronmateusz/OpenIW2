// Multiplayer first-person hands (docs/spec/weapons.md "Multiplayer hands model"): the character script's setviewmodel
// model replaces the weapon's handModel in an MP game; single player keeps the weapon's handModel. Needs the game files
// (IW2_MAIN) for the world part.

#include "game/viewweapon.h"
#include "game/world.h"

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

} // namespace

int main() {
    using iw2::game::viewHandsModel;
    // SP never changes: always the weapon's handModel.
    CHECK(viewHandsModel(false, "xmodel/viewmodel_hands_german", "xmodel/viewmodel_hands_cloth") == "xmodel/viewmodel_hands_cloth");
    // MP: the script model when set, else the weapon's.
    CHECK(viewHandsModel(true, "xmodel/viewmodel_hands_german", "xmodel/viewmodel_hands_cloth") == "xmodel/viewmodel_hands_german");
    CHECK(viewHandsModel(true, "", "xmodel/viewmodel_hands_cloth") == "xmodel/viewmodel_hands_cloth");

    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "IW2_MAIN not set, world part skipped\n";
        return failures ? 1 : 0;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    // mp_carentan: allies are Americans (cloth hands), axis Germans; the character script runs at spawn (dm.gsc spawnPlayer).
    for (const char* team : {"allies", "axis"}) {
        iw2::game::World w(vfs, "mp_carentan", true);
        w.mpStart("dm");
        const int c0 = w.mpConnect("local");
        w.mpBegin(c0);
        for (int i = 0; i < 20; ++i) w.frame();
        w.mpAutoJoin(c0, "", team);
        for (int i = 0; i < 20; ++i) w.frame();
        iw2::game::Entity* e = w.mpClientEntity(c0);
        CHECK(e != nullptr);
        if (!e) continue;
        const iw2::script::Value vm = e->obj->get("$viewmodel");
        CHECK(vm.isString());
        const std::string name = vm.isString() ? vm.asString() : std::string();
        std::cout << team << " hands " << name << "\n";
        CHECK(name.rfind("xmodel/viewmodel_hands", 0) == 0);
        CHECK(vfs.read(name).has_value());
        if (std::string(team) == "axis") CHECK(name.find("german") != std::string::npos);
    }
    // The nation's hands on every spawn, not only the first: the gametype saves the model with getviewmodel
    // (maps/mp/_utility.gsc saveModel) and sets it again from pers["savedmodel"] on later spawns (loadModel). A team
    // switch drops the saved model (tdm.gsc menu handler), a round restart starts the join again.
    struct Case {
        const char* map;
        const char* gametype;
        const char* alliesHands; // the allied nation of the map (game["allies"] in maps/mp/<map>.gsc)
        const char* axisHands;
    };
    const Case cases[] = {
        {"mp_carentan", "tdm", "xmodel/viewmodel_hands_cloth", "xmodel/viewmodel_hands_german"},   // american / normandy
        {"mp_toujane", "tdm", "xmodel/viewmodel_hands_british_bare", "xmodel/viewmodel_hands_british_bare"}, // british / africa (character/mp_german_africa.gsc:8)
    };
    for (const Case& k : cases) {
        iw2::game::World w(vfs, k.map, true);
        w.mpSetDedicated(); // no local player: the usercmd buttons of every client go through mpSetButtons
        w.mpStart(k.gametype);
        const int c = w.mpConnect("p");
        w.mpBegin(c);
        for (int i = 0; i < 20; ++i) w.frame();
        auto hands = [&]() {
            iw2::game::Entity* e = w.mpClientEntity(c);
            const iw2::script::Value vm = e ? e->obj->get("$viewmodel") : iw2::script::Value();
            return vm.isString() ? vm.asString() : std::string();
        };
        auto respawn = [&]() {
            w.mpDebugDamage(c, -1, 1000, "MOD_SUICIDE");
            for (int i = 0; i < 600 && w.mpClientEntity(c) && w.mpClientEntity(c)->obj->get("sessionstate").toString() != "playing"; ++i) {
                w.mpSetButtons(c, (i & 1) ? 0x8u : 0u); // the respawn press after the killcam
                w.frame();
            }
            w.mpSetButtons(c, 0);
            for (int i = 0; i < 5; ++i) w.frame();
        };
        auto expect = [&](const char* what, const char* want) {
            const std::string got = hands();
            std::cout << k.map << " " << what << " hands " << got << "\n";
            CHECK(got == want);
        };
        w.mpAutoJoin(c, "", "allies");
        for (int i = 0; i < 20; ++i) w.frame();
        expect("allies first spawn", k.alliesHands);
        respawn();
        expect("allies respawn", k.alliesHands);
        respawn();
        expect("allies second respawn", k.alliesHands);
        w.mpAutoJoin(c, "", "axis"); // team switch
        for (int i = 0; i < 20; ++i) w.frame();
        respawn();
        expect("axis after switch", k.axisHands);
        respawn();
        expect("axis respawn", k.axisHands);
        CHECK(w.mpQueueFastRestart()); // round restart
        w.frame();
        for (int i = 0; i < 20; ++i) w.frame();
        w.mpAutoJoin(c, "", "allies");
        for (int i = 0; i < 20; ++i) w.frame();
        if (w.mpClientEntity(c) && w.mpClientEntity(c)->obj->get("sessionstate").toString() != "playing") respawn();
        expect("allies after restart", k.alliesHands);
        respawn();
        expect("allies respawn after restart", k.alliesHands);
    }
    if (failures) std::cerr << failures << " failure(s)\n";
    else std::cout << "mphands ok\n";
    return failures ? 1 : 0;
}
