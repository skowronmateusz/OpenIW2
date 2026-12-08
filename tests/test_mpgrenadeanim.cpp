// Another player's grenade throw as the others see it (docs/spec/mp-players.md "Grenade throws"): while the client holds an
// offhand grenade the conditions read the grenade (its weaponclass grenade: the hold animations), and the throw event plays
// the grenade's fireweapon item (the throw animations of mp/playeranim.script). The puppet of a network client's world
// does the same from the entity events. Needs the game files (IW2_MAIN).
#include "fs/vfs.h"
#include "game/mpkillcam.h"
#include "game/mpplayers.h"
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

using namespace iw2;
using game::World;

constexpr const char* kGrenade = "frag_grenade_american_mp";

void inputTests() {
    game::MpPlayerInput in;
    game::mpNoteOffhandEvent(in, game::mpev::kPrepOffhand, kGrenade);
    CHECK(in.offhand == kGrenade && in.thrown.empty());
    game::mpNoteOffhandEvent(in, game::mpev::kUseOffhand, "");
    CHECK(in.offhand.empty() && in.thrown == kGrenade); // a throw without a weapon name throws the held one
    game::mpNoteOffhandEvent(in, game::mpev::kReload, kGrenade);
    CHECK(in.offhand.empty() && in.thrown == kGrenade);
}

void worldTests(const fs::Vfs& vfs) {
    World host(vfs, "mp_toujane", true);
    host.vm().setLoopGuardIterations(200000u);
    host.cvars["mapname"] = "mp_toujane";
    host.cvars["scr_dm_timelimit"] = "0";
    host.mpStart("dm");
    const int local = host.mpConnect("host");
    host.mpBegin(local);
    host.frame();
    host.mpAutoJoin(local);
    const int c = host.mpConnect("thrower");
    host.frame();
    host.mpBegin(c);
    host.frame();
    host.mpAutoJoin(c);
    for (int i = 0; i < 20; ++i) host.frame();
    const game::MpClient& cl = host.mpState().clients[size_t(c)];
    CHECK(cl.ent && cl.ent->obj->get("sessionstate").toString() == "playing" && cl.ent->anim);
    if (!cl.ent || !cl.ent->anim) return;
    const game::AnimTree& tree = cl.ent->anim->tree();
    auto name = [&](int n) { return n > 0 && size_t(n) < tree.nodes().size() ? tree.nodes()[size_t(n)].name : std::string(); };
    auto setView = [&](const game::MpViewState& v, int frames) {
        for (int i = 0; i < frames; ++i) {
            host.mpSetViewState(c, v);
            host.frame();
        }
    };
    game::MpViewState vs;
    vs.onGround = true;
    vs.weapon = cl.ent->obj->get("$weapon").toString();
    setView(vs, 4);
    const std::string idle = name(cl.anim.legsNode);
    std::cout << "idle with " << vs.weapon << ": " << idle << "\n";
    CHECK(idle.find("grenade") == std::string::npos);
    // The pull-back: the prepare event and the offhand states; standing still the hold of a pineapple grenade.
    vs.weaponState = 13;
    vs.viewWeapon = kGrenade;
    host.mpPushClientEvent(c, game::mpev::kPrepOffhand, kGrenade);
    setView(vs, 3);
    const std::string hold = name(cl.anim.legsNode);
    std::cout << "holding the grenade: " << hold << "\n";
    CHECK(hold.find("grenade") != std::string::npos);
    // The throw: the fireweapon item of the grenade (standing still: both, pb_stand_grenade_throw).
    vs.weaponState = 15;
    host.mpPushClientEvent(c, game::mpev::kUseOffhand, kGrenade);
    setView(vs, 1);
    const std::string thrown = name(cl.anim.legsNode);
    std::cout << "the throw: " << thrown << "\n";
    CHECK(thrown.find("grenade_throw") != std::string::npos);
    // Back in hand: the weapon's idle again once the throw's hold ran out.
    vs.weaponState = 0;
    vs.viewWeapon = vs.weapon;
    setView(vs, 40);
    std::cout << "after the throw: " << name(cl.anim.legsNode) << "\n";
    CHECK(name(cl.anim.legsNode) == idle);
    // A pull-back left without a throw (the weapon state machine leaves the offhand states): the hold ends.
    vs.weaponState = 13;
    host.mpPushClientEvent(c, game::mpev::kPrepOffhand, kGrenade);
    setView(vs, 3);
    CHECK(name(cl.anim.legsNode).find("grenade") != std::string::npos);
    vs.weaponState = 0;
    setView(vs, 3);
    CHECK(cl.animInput.offhand.empty() && name(cl.anim.legsNode) == idle);
}

} // namespace

int main() {
    inputTests();
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    worldTests(vfs);
    std::cout << (failures ? "mpgrenadeanim: FAILED\n" : "mpgrenadeanim: ok\n");
    return failures ? 1 : 0;
}
