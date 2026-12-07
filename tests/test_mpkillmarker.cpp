// The multiplayer hit marker's kill information (src/game/hitmarker.h): the death inside finishPlayerDamage stamps the killer's
// damage feedback element, the script's updateDamageFeedback that follows restarts its fade at the same game time, so the hit is
// a kill; a hit that does not kill (and a later one after a kill) is not. Needs IW2_MAIN.
#include <cstdlib>
#include <iostream>
#include <span>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/hitmarker.h"
#include "game/world.h"

namespace {

int failures = 0;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                                \
        }                                                                              \
    } while (0)

using namespace iw2;
using game::Entity;
using game::World;
using script::Value;

// What dm.gsc's damage callback does for a hit: finishPlayerDamage on the victim, then the attacker's updateDamageFeedback.
void hit(World& w, Entity& victim, Entity& attacker, int damage) {
    script::Thread th;
    std::vector<Value> args = {Value(attacker.obj), Value(attacker.obj), Value(int32_t(damage)), Value(int32_t(0)), Value(std::string("MOD_RIFLE_BULLET")),
                               Value(std::string("none")), Value(script::Vec3{0, 0, 0}), Value(script::Vec3{0, 0, 0}), Value(std::string("none")),
                               Value(int32_t(0))};
    script::CallContext cc{w.vm(), th, Value(victim.obj), std::span<Value>(args)};
    w.vm().builtin("finishplayerdamage")(cc);
    w.vm().start("maps/mp/gametypes/_damagefeedback.gsc", "updateDamageFeedback", {}, Value(attacker.obj));
}

void run(fs::Vfs& vfs) {
    World w(vfs, "mp_toujane", true);
    w.cvars["mapname"] = "mp_toujane";
    w.mpStart("dm");
    const int local = w.mpConnect("host");
    w.mpBegin(local);
    w.mpAutoJoin(0);
    const int bot = w.mpAddBot("bot1");
    for (int i = 0; i < 40; ++i) w.frame();
    w.mpBotSetCombat(bot, false);
    for (int i = 0; i < 40; ++i) w.frame();
    Entity* me = w.mpClientEntity(local);
    Entity* b = w.mpClientEntity(bot);
    CHECK(me && b && b->obj->get("sessionstate").toString() == "playing");
    if (!me || !b) return;
    const Value hud = me->obj->get("hud_damagefeedback");
    CHECK(hud.isObject());
    if (!hud.isObject()) return;
    const script::Object& el = *hud.asObject();
    const int health = b->obj->get("health").asInt();
    CHECK(health > 20);

    hit(w, *b, *me, 10); // a hit that leaves the bot alive
    CHECK(b->obj->get("health").asInt() == health - 10);
    CHECK(el.get("$fadestart").isNumber() && float(w.timeMs()) == el.get("$fadestart").asFloat());
    CHECK(!game::hitMarkerHudKill(el));
    CHECK(!el.get("$killms").isNumber());

    w.frame();
    hit(w, *b, *me, 100000); // the killing hit
    CHECK(b->obj->get("health").asInt() <= 0);
    CHECK(el.get("$killms").isNumber() && el.get("$fadestart").asFloat() == el.get("$killms").asFloat());
    CHECK(game::hitMarkerHudKill(el));

    // The next hit of that player (a later frame) is not a kill any more: the fade restarts at a time the stamp does not carry.
    for (int i = 0; i < 200 && b->obj->get("sessionstate").toString() != "playing"; ++i) w.frame();
    w.frame();
    if (b->obj->get("sessionstate").toString() == "playing") {
        hit(w, *b, *me, 5);
        CHECK(!game::hitMarkerHudKill(el));
    }

    // A suicide or a death by the world stamps nothing.
    Entity* me2 = me;
    script::Thread th;
    std::vector<Value> none;
    const float before = el.get("$killms").asFloat();
    if (me2->obj->get("sessionstate").toString() == "playing") {
        script::CallContext cc{w.vm(), th, Value(me2->obj), std::span<Value>(none)};
        w.vm().builtin("suicide")(cc);
        CHECK(el.get("$killms").asFloat() == before);
    }
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    run(vfs);
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "mpkillmarker: ok\n";
    return failures ? 1 : 0;
}
