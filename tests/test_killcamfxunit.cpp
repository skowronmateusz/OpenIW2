// The killcam's effect log and marks (docs/spec/mp-hud.md "Effects in the killcam"): which effects a killcam seeds, and which
// marks (decals) it shows. The marks need IW2_MAIN.
#include "assets/d3dbsp.h"
#include "fs/vfs.h"
#include "game/marks.h"
#include "game/mpkillcam.h"

#include <cstdlib>
#include <iostream>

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

void effectLog() {
    game::MpArchive a;
    const auto add = [&](int64_t t, game::ArchivedEvent::Kind k, const char* name) {
        game::ArchivedEvent ev;
        ev.kind = k;
        ev.name = name;
        a.effects.push_back({t, ev});
    };
    // Now is 500 s: smoke 450 s old (gone), a wreck 300 s old (still burns), smoke 30 s and 5 s old, a script effect 1 s old.
    add(50000, game::ArchivedEvent::Explosion, "old");
    add(200000, game::ArchivedEvent::ScriptFx, "wreck");
    add(470000, game::ArchivedEvent::Explosion, "smoke");
    add(495000, game::ArchivedEvent::Explosion, "newer");
    add(499000, game::ArchivedEvent::ScriptFx, "newest");
    // The end of a killcam: all of them, as they stand now.
    auto all = game::killcamPastEffects(a, INT64_MAX, 500000);
    CHECK(all.size() == 4);
    CHECK(all.size() == 4 && all[0].event->name == "wreck" && all[0].ageMs == 300000 && all[3].ageMs == 1000);
    // The start of a killcam showing 497 s: what began before it, at its age then.
    auto start = game::killcamPastEffects(a, 497000, 497000);
    CHECK(start.size() == 3);
    CHECK(start.size() == 3 && start[2].event->name == "newer" && start[2].ageMs == 2000 && start[1].ageMs == 27000);
    // Nothing is older than the log.
    for (const auto& p : all) CHECK(p.ageMs <= game::MpArchive::kEffectLogMs);
}

void marks(const fs::Vfs& vfs) {
    const auto data = vfs.read("maps/mp/mp_carentan.d3dbsp");
    const auto data2 = data ? data : vfs.read("maps/mp_carentan.d3dbsp");
    CHECK(data2.has_value());
    if (!data2) return;
    const assets::D3dBsp bsp(*data2);
    game::MarkSystem ms;
    ms.setWorld(bsp, vfs);
    // Marks at three places of the map's surfaces, made at 1 s, 3 s and 5 s.
    std::vector<size_t> sites;
    const auto& vs = bsp.vertices();
    size_t made = 0;
    for (size_t i = 0; i < vs.size() && made < 3; i += 97) {
        const size_t before = ms.marks().size();
        const game::MVec at{vs[i].position[0], vs[i].position[1], vs[i].position[2]}, n{vs[i].normal[0], vs[i].normal[1], vs[i].normal[2]};
        ms.impactMark("mark", at, n, 0, {1, 1, 1, 1}, 6, 1000 + 2000 * int64_t(made));
        if (ms.marks().size() > before) ++made;
    }
    CHECK(made == 3);
    const size_t all = ms.marks().size();
    auto createdAfter = [&](int64_t t) {
        size_t n = 0;
        for (const auto& m : ms.marks()) n += m.createdMs > t;
        return n;
    };
    CHECK(createdAfter(0) == all);
    // The killcam shows 2 s: the marks of 3 s and 5 s are set aside.
    ms.syncKillcam(2000);
    CHECK(ms.marks().size() < all && ms.marks().size() > 0);
    CHECK(createdAfter(2000) == 0);
    const size_t first = ms.marks().size();
    // The replay makes its own mark (as it replays the explosion of 3 s); the moment moves on: nothing is set aside again.
    ms.impactMark("mark", {vs[0].position[0], vs[0].position[1], vs[0].position[2]}, {vs[0].normal[0], vs[0].normal[1], vs[0].normal[2]}, 0, {1, 1, 1, 1}, 6, 9000);
    ms.syncKillcam(3500);
    CHECK(ms.marks().size() >= first);
    // The view jumps back: the killcam starts again with what is made before the new moment.
    ms.syncKillcam(500);
    CHECK(createdAfter(500) == 0);
    // The killcam ends: the replay's marks are gone, the marks of the live world are all back.
    ms.syncKillcam(-1);
    CHECK(ms.marks().size() == all);
    for (const auto& m : ms.marks()) CHECK(!m.replay);
}
} // namespace

int main() {
    effectLog();
    if (const char* main = std::getenv("IW2_MAIN")) {
        fs::Vfs vfs;
        vfs.mountDirectory(main);
        marks(vfs);
    }
    std::cout << (failures ? "killcamfxunit: FAILED\n" : "killcamfxunit: ok\n");
    return failures ? 1 : 0;
}
