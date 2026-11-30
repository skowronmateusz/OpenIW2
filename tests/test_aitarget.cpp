// AI target choice and aim: the accuracy term of the threat score (0x54dea0 / 0x550da0), the distance it and the proximity term use
// (the actor's last known position of the target, record +0x18), the turret-owner predicate 0x54afd0, and the aimatpos weights
// (0x53cf00). The pure formulas run without game data; the world part needs IW2_MAIN.

#include <unistd.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>

#include "game/bulletdamage.h"
#include "game/world.h"

namespace {

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

} // namespace

int main() {
    using namespace iw2::game;
    // The player's accuracy: 5 times the near accuracy up to the near range, the far one from the far range, linear between.
    CHECK(near(playerThreatAccuracy(0.0f, 0.5f, 800.0f, 0.1f, 2000.0f), 2.5f));
    CHECK(near(playerThreatAccuracy(800.0f, 0.5f, 800.0f, 0.1f, 2000.0f), 2.5f));
    CHECK(near(playerThreatAccuracy(1400.0f, 0.5f, 800.0f, 0.1f, 2000.0f), 5.0f * 0.3f));
    CHECK(near(playerThreatAccuracy(2000.0f, 0.5f, 800.0f, 0.1f, 2000.0f), 0.5f));
    CHECK(near(playerThreatAccuracy(9000.0f, 0.5f, 800.0f, 0.1f, 2000.0f), 0.5f));
    CHECK(near(playerThreatAccuracy(1400.0f, 0.3f, 800.0f, 0.3f, 2000.0f), 1.5f));
    // The accuracy term: -100 times the difference, truncated toward zero, clamped to -500..1000.
    CHECK(threatAccuracyTerm(0.0f) == 0);
    CHECK(threatAccuracyTerm(0.019f) == -1);   // -1.9 truncates to -1, not -2
    CHECK(threatAccuracyTerm(-0.019f) == 1);
    CHECK(threatAccuracyTerm(2.5f) == -250);
    CHECK(threatAccuracyTerm(100.0f) == -500);
    CHECK(threatAccuracyTerm(-100.0f) == 1000);
    // aimatpos weights: the vertical sine of the look direction, not the pitch angle.
    {
        const AimWeights level = aimWeightsForDirectionZ(0.0f);
        CHECK(near(level.down, 0.0f) && near(level.straight, 1.0f) && near(level.up, 0.0f));
        const AimWeights up = aimWeightsForDirectionZ(0.5f); // 30 degrees up
        CHECK(near(up.down, 0.0f) && near(up.straight, 0.5f) && near(up.up, 0.5f));
        const AimWeights down = aimWeightsForDirectionZ(-0.25f);
        CHECK(near(down.down, 0.25f) && near(down.straight, 0.75f) && near(down.up, 0.0f));
        const AimWeights straightUp = aimWeightsForDirectionZ(1.0f);
        CHECK(near(straightUp.straight, 0.0f) && near(straightUp.up, 1.0f));
    }

    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "aitarget: IW2_MAIN not set, world part skipped\n";
        return failures ? 1 : 0;
    }
    namespace fsys = std::filesystem;
    const fsys::path dir = fsys::temp_directory_path() / ("iw2_test_aitarget_" + std::to_string(::getpid()));
    fsys::remove_all(dir);
    fsys::create_directories(dir / "maps");
    std::ofstream(dir / "maps" / "iw2test_aitarget.gsc") << R"(
aim()
{
	level.t_aimtime = self aimatpos(self.origin + (300, 0, 40));
}
)";
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    vfs.mountDirectory(dir);
    World world(vfs, "toujane");
    world.start();
    for (int i = 0; i < 5; ++i) world.frame();

    Entity* player = world.player();
    Entity* actor = nullptr;
    for (const auto& e : world.entities())
        if (e->isActor && e->obj->get("health").isNumber() && e->obj->get("health").asInt() > 0 && e->obj->get("weapon").isString() &&
            world.debugAccuracyGraph(e->obj->get("weapon").asString(), false)) {
            actor = e.get();
            break;
        }
    CHECK(player && actor);
    if (player && actor) {
        const std::string pteam = player->obj->get("team").toString();
        actor->obj->set("team", iw2::script::Value(std::string(pteam == "allies" ? "axis" : "allies")));
        actor->obj->set("pacifist", iw2::script::Value(0));
        player->obj->set("threatbias", iw2::script::Value(0));
        actor->usingTurret.reset();
        const Vec3 ao = actor->obj->get("origin").asVector();
        const int64_t now = world.timeMs();
        auto prepare = [&](bool visible, int64_t known, float knownDist) {
            SentientInfo& in = actor->sentientInfo[player->obj.get()];
            in = SentientInfo{};
            in.visible = visible;
            in.lastKnownMs = known;
            in.lastSeenMs = known;
            in.lastKnownPos = {ao[0] + knownDist, ao[1], ao[2]};
            return &in;
        };
        auto setPlayerCvars = [&](float nearAcc) {
            world.cvars["ai_playerNearAccuracy"] = std::to_string(nearAcc);
            world.cvars["ai_playerNearRange"] = "100000";
        };
        const AccuracyGraph* graph = world.debugAccuracyGraph(actor->obj->get("weapon").asString(), false);
        CHECK(graph != nullptr);
        const float dist = 500.0f;
        const float actorAcc = graph ? evalAccuracyGraph(*graph, dist) : 0.0f;

        // A seen target: the term follows the player's accuracy dvars (the dvars default to 0.5 near, range 800: accuracy 2.5 here).
        prepare(true, now, dist);
        setPlayerCvars(0.5f);
        const int s05 = world.debugThreat(*actor, *player);
        setPlayerCvars(0.9f);
        const int s09 = world.debugThreat(*actor, *player);
        CHECK(s05 - s09 == threatAccuracyTerm(actorAcc - 2.5f) - threatAccuracyTerm(actorAcc - 4.5f));
        CHECK(s05 != s09);
        // The term also exists for a target the actor only knows from the last 5 s (aware), and is cut at the clamps.
        prepare(false, now - 1000, dist);
        setPlayerCvars(0.5f);
        const int a05 = world.debugThreat(*actor, *player);
        setPlayerCvars(0.9f);
        CHECK(a05 - world.debugThreat(*actor, *player) == s05 - s09);
        // A target that is neither seen, aware nor recent (known 20 s ago): the difference is forced to 0, the dvars do not matter.
        prepare(false, now - 20000, dist);
        setPlayerCvars(0.5f);
        const int u05 = world.debugThreat(*actor, *player);
        setPlayerCvars(0.9f);
        CHECK(u05 == world.debugThreat(*actor, *player));

        // The distance is to the last known position (record +0x18): moving the live origin changes nothing, moving the record does.
        prepare(true, now, 300.0f);
        setPlayerCvars(0.5f);
        const int nearKnown = world.debugThreat(*actor, *player);
        const Vec3 live = player->obj->get("origin").asVector();
        player->obj->set("origin", iw2::script::Value(Vec3{live[0] + 1500.0f, live[1], live[2]}));
        CHECK(world.debugThreat(*actor, *player) == nearKnown);
        player->obj->set("origin", iw2::script::Value(live));
        prepare(true, now, 1900.0f);
        CHECK(nearKnown - world.debugThreat(*actor, *player) > 2500); // the proximity term of 300 units is ~ 3600, of 1900 about 12

        // 0x54afd0: a turret recorded for the actor counts only when the turret's owner is the actor.
        Entity* turret = nullptr;
        for (const auto& e : world.entities())
            if (e->turret) { turret = e.get(); break; }
        CHECK(turret != nullptr);
        if (turret) {
            const iw2::script::ObjectPtr oldOwner = turret->turret->owner;
            actor->usingTurret = turret->obj;
            turret->turret->owner.reset();
            CHECK(!world.debugActorOwnsTurret(*actor));
            turret->turret->owner = player->obj;
            CHECK(!world.debugActorOwnsTurret(*actor)); // somebody else owns it
            turret->turret->owner = actor->obj;
            CHECK(world.debugActorOwnsTurret(*actor));
            actor->usingTurret.reset();
            CHECK(!world.debugActorOwnsTurret(*actor));
            turret->turret->owner = oldOwner;
        }

        // aimatpos hands 0.1 back to the script (0x53d194), not the 0.2 an earlier version guessed.
        world.vm().start("maps/iw2test_aitarget.gsc", "aim", {}, iw2::script::Value(actor->obj));
        const auto t = world.vm().level()->get("t_aimtime");
        CHECK(t.isNumber() && near(t.asFloat(), 0.1f));
    }
    fsys::remove_all(dir);
    if (failures) return 1;
    std::cout << "aitarget tests passed\n";
    return 0;
}
