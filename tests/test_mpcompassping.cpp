// Compass ping of a quick message (docs/spec/mp-chat.md "Compass ping"): a teammate's pingPlayer re-arms his compass slot on the local
// client (World::compassFriendlies, chatPingEndMs = now + 3000, not extended while running), and a network client sees the same
// through the snapshot's entity flag 0x400000 (World::mpSetRemotePlayers). Needs the game files (IW2_MAIN).
#include "fs/vfs.h"
#include "game/mpchat.h"
#include "game/world.h"
#include "script/vm.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>

using namespace iw2::game;

static int failures = 0;
#define CHECK(c)                                                                     \
    do {                                                                             \
        if (!(c)) {                                                                  \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #c "\n"; \
            ++failures;                                                              \
        }                                                                            \
    } while (0)

static void run(World& w, int frames) {
    for (int i = 0; i < frames; ++i) w.frame();
}

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "MP compass ping test skipped (IW2_MAIN not set)\n";
        return 0;
    }
    const auto dir = std::filesystem::temp_directory_path() / ("iw2_test_mpcompassping_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "maps");
    std::ofstream(dir / "maps/pingtest.gsc") << "go()\n{\n\tself pingplayer();\n}\n";
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    vfs.mountDirectory(dir.string());
    World w(vfs, "mp_toujane", true);
    w.mpStart("dm");
    const int c0 = w.mpConnect("Local");
    w.mpBegin(c0);
    run(w, 2);
    const int c1 = w.mpConnect("Mate");
    w.mpBegin(c1);
    run(w, 2);
    w.mpAutoJoin(c0);
    w.mpMenuResponse(c1, "serverinfo_dm", "close");
    run(w, 1);
    w.mpAutoJoin(c1);
    run(w, 2);
    Entity* p0 = w.mpClientEntity(c0);
    Entity* p1 = w.mpClientEntity(c1);
    CHECK(p0 && p1);
    if (!p0 || !p1) return 1;
    p0->obj->set("sessionteam", iw2::script::Value("axis"));
    p1->obj->set("sessionteam", iw2::script::Value("axis"));
    CHECK(w.mpLocalClient() == c0);

    auto mate = [&]() -> World::CompassMarker {
        auto m = w.compassFriendlies();
        return m.size() == 1 ? m[0] : World::CompassMarker{};
    };
    CHECK(w.compassFriendlies().size() == 1);
    CHECK(mate().chatPingEndMs == 0);

    w.vm().start("maps/pingtest", "go", {}, iw2::script::Value(p1->obj));
    const int64_t t0 = w.timeMs();
    const int64_t end = mate().chatPingEndMs;
    CHECK(end == t0 + kMpPingMs);
    // A second ping while the slot runs does not extend it.
    run(w, 20);
    w.vm().start("maps/pingtest", "go", {}, iw2::script::Value(p1->obj));
    CHECK(mate().chatPingEndMs == end);
    // Blinking: 500 ms period while it runs.
    bool on = false, off = false;
    for (int64_t t = t0; t < end; t += 50) (mpCompassPingBlinkOn(end, t) ? on : off) = true;
    CHECK(on && off && !mpCompassPingBlinkOn(end, end));
    // Once the slot ran out and the flag (restarted by the second call) still holds, it is re-armed.
    run(w, 41); // past t0 + 3000, before the second call's end
    const int64_t again = mate().chatPingEndMs;
    CHECK(again > end && again == w.timeMs() + kMpPingMs);
    run(w, 70); // the flag is over
    const int64_t last = mate().chatPingEndMs;
    run(w, 70);
    CHECK(mate().chatPingEndMs == last);

    // A network client: the flag of the snapshot.
    {
        World rw(vfs, "mp_toujane", true);
        rw.mpStartRemote();
        rw.player()->obj->set("sessionteam", iw2::script::Value("axis")); // as the front end sets it from the client state
        World::RemotePlayer self, other;
        self.client = 0;
        self.name = "Local";
        self.team = "axis";
        other.client = 1;
        other.name = "Mate";
        other.team = "axis";
        other.origin = {100, 0, 0};
        rw.mpSetRemotePlayers({self, other});
        run(rw, 1);
        const auto before = rw.compassFriendlies();
        other.pinged = true;
        rw.mpSetRemotePlayers({self, other});
        const auto after = rw.compassFriendlies();
        CHECK(after.size() == 1 && after[0].chatPingEndMs == rw.timeMs() + kMpPingMs);
        CHECK(before.size() == 1 && before[0].chatPingEndMs == 0);
    }
    std::filesystem::remove_all(dir);
    std::cout << (failures ? "FAILED\n" : "MP compass ping test OK\n");
    return failures ? 1 : 0;
}
