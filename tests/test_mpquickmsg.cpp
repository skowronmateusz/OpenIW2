// The in-game menu entries a player opens with keys (docs/spec/mp-chat.md "Quick messages", docs/spec/mp-ui.md): the
// ingame menu response "changeweapon" opens the player's team weapon menu, the quick message menus' responses reach
// _quickmessages.gsc in a team game. Needs IW2_MAIN.
#include "fs/vfs.h"
#include "game/world.h"

#include <algorithm>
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
using iw2::game::World;
void run(World& w, int n) { for (int i = 0; i < n; ++i) w.frame(); }
} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) { std::cout << "IW2_MAIN not set, skipped\n"; return 0; }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    World w(vfs, "mp_toujane", true);
    w.mpStart("tdm");
    const int c0 = w.mpConnect("Local");
    w.mpBegin(c0);
    run(w, 2);
    w.mpMenuResponse(c0, w.vm().game()->get("menu_team").toString(), "axis");
    run(w, 1);
    CHECK(w.mpState().clients[0].openMenu == "weapon_german");
    w.mpMenuResponse(c0, "weapon_german", "mp40_mp");
    run(w, 2);
    CHECK(w.mpState().clients[0].openMenu.empty());
    w.takeClientCommands();
    w.mpState();

    // changeweapon (the "openscriptmenu ingame changeweapon" binding): the ingame menu closes, the weapon menu of the team opens.
    w.mpOpenScriptMenu("ingame", "changeweapon");
    run(w, 1);
    CHECK(w.mpState().clients[0].openMenu == "weapon_german");
    // The same pair as a network client's "mr" names it (any case of the menu name).
    w.mpMenuResponse(c0, "weapon_german", "back");
    run(w, 1);
    w.mpMenuResponse(c0, "ingame", "changeweapon");
    run(w, 1);
    CHECK(w.mpState().clients[0].openMenu == "weapon_german");

    // The voice of a quick message (docs/spec/mp-chat.md "Quick messages", docs/spec/net.md section 13 "Script sound events"):
    // doQuickMessage calls playSound on the speaker, which the scripts' builtin queues as a script sound event of the entity (the
    // network server sends it to every client) and plays on this process's own client. Axis speaks as the nation of game["axis"].
    struct Played { std::string alias; bool positional; };
    std::vector<Played> played;
    w.playSound = [&](const std::string& played_, const iw2::game::Vec3* at, float*, int) {
        const std::string alias = played_.substr(0, played_.find('#')); // without the variant stamp (audio::soundVariantName)
        played.push_back({alias, at != nullptr});
        return 0;
    };
    const std::string axisNation = w.vm().game()->get("axis").toString();
    const std::string axisTag = axisNation == "german" ? "GE" : axisNation == "russian" ? "RU" : axisNation == "british" ? "UK" : "US";
    w.mpTakeEntitySounds();
    w.mpMenuResponse(c0, "quickcommands", "1");
    run(w, 2);
    const auto sounds = w.mpTakeEntitySounds();
    CHECK(sounds.size() == 1);
    if (sounds.size() == 1) {
        CHECK(sounds[0].alias == axisTag + "_mp_cmd_followme");
        CHECK(!sounds[0].master);
        const auto o = w.mpClientEntity(c0)->obj->get("origin").asVector();
        CHECK(sounds[0].at[0] == std::trunc(o[0]) && sounds[0].at[1] == std::trunc(o[1]) && sounds[0].at[2] == std::trunc(o[2]));
    }
    // The host hears its own voice (a non-positional play of the local client's entity), and the alias is registered as a sound.
    // (The alias carries the event's variant stamp, "alias#stamp": docs/spec/mp-hud.md "Script sounds in the killcam".)
    CHECK(played.size() == 1 && played[0].alias.substr(0, played[0].alias.find('#')) == axisTag + "_mp_cmd_followme" && !played[0].positional);
    {
        const auto& reg = w.precached("sound");
        CHECK(std::find(reg.begin(), reg.end(), axisTag + "_mp_cmd_followme") != reg.end());
    }
    // A second message inside the 2 s spam delay is ignored (_quickmessages.gsc:15-18)...
    w.mpMenuResponse(c0, "quickstatements", "1");
    run(w, 2);
    CHECK(w.mpTakeEntitySounds().empty());
    // ...and one after it is spoken (a statement of the same nation).
    run(w, 60);
    w.mpMenuResponse(c0, "quickstatements", "1");
    run(w, 2);
    {
        const auto again = w.mpTakeEntitySounds();
        CHECK(again.size() == 1);
        if (again.size() == 1) CHECK(again[0].alias.rfind(axisTag + "_mp_stm_", 0) == 0);
    }

    // A second client on the other team: its voice is the other nation's, and the host hears it at the speaker's position.
    const int c1 = w.mpConnect("Other");
    w.mpBegin(c1);
    run(w, 2);
    w.mpMenuResponse(c1, w.vm().game()->get("menu_team").toString(), "allies");
    run(w, 1);
    const std::string alliesWeaponMenu = w.mpState().clients[size_t(c1)].openMenu;
    CHECK(!alliesWeaponMenu.empty());
    w.mpMenuResponse(c1, alliesWeaponMenu, alliesWeaponMenu == "weapon_american" ? "m1garand_mp" : alliesWeaponMenu == "weapon_russian" ? "mosin_nagant_mp" : "enfield_mp");
    run(w, 4);
    played.clear();
    w.mpTakeEntitySounds();
    w.mpMenuResponse(c1, "quickresponses", "1");
    run(w, 2);
    {
        const std::string alliesNation = w.vm().game()->get("allies").toString();
        const std::string tag = alliesNation == "german" ? "GE" : alliesNation == "russian" ? "RU" : alliesNation == "british" ? "UK" : "US";
        const auto other = w.mpTakeEntitySounds();
        CHECK(other.size() == 1);
        if (other.size() == 1) {
            CHECK(other[0].alias.rfind(tag + "_mp_rsp_", 0) == 0);
            const auto o = w.mpClientEntity(c1)->obj->get("origin").asVector();
            CHECK(other[0].at[0] == std::trunc(o[0]) && other[0].at[1] == std::trunc(o[1]));
        }
        CHECK(played.size() == 1 && played[0].alias.rfind(tag + "_mp_rsp_", 0) == 0 && played[0].positional);
    }

    // The voice files of the aliases are in the archives (the localized sound archive): the alias loader finds them by the alias file column.
    CHECK(vfs.read("sound/voiceovers/mp/us/us_1_mp_commands_01.wav").has_value());

    for (const auto& e : w.vm().errors()) std::cerr << "script error: " << e << "\n";
    CHECK(w.vm().errors().empty());
    return failures ? 1 : 0;
}
