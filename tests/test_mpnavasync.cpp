// Navigation graph generation on a worker thread (docs/spec/mp-bots.md "Background generation"): with an empty cache the
// frames keep running while the graph is made, bots asked for meanwhile join once it is ready, a second world reads the
// cache synchronously, and a world destroyed while generating is safe. Needs the game files (IW2_MAIN).

#include "game/mpbots.h"
#include "game/world.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <unistd.h>

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)
using Clock = std::chrono::steady_clock;
double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

size_t navFiles(const std::string& dir) {
    size_t n = 0;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec))
        if (e.path().extension() == ".nav") ++n;
    return n;
}
} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "IW2_MAIN not set, skipped\n";
        return 0;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    const char* shared = std::getenv("IW2_NAV_CACHE");
    const std::string dir = (shared && *shared ? std::string(shared) : std::filesystem::temp_directory_path().string()) + "/mpnavasync." +
                            std::to_string(::getpid());
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    setenv("IW2_NAV_CACHE", dir.c_str(), 1);

    // 1. No cache: the graph is not ready at once, frames keep advancing, the two bots join once it is.
    {
        iw2::game::World w(vfs, "mp_toujane", true);
        w.mpStart("dm");
        w.frame();
        w.mpSetBotSkill(1);
        CHECK(!w.mpNavReady());
        w.mpSetPendingBots(2);
        CHECK(w.mpPendingBots() == 2);
        int framesWhileGenerating = 0, frames = 0;
        double worstFrame = 0;
        const auto t0 = Clock::now();
        while (w.mpBotCount() < 2 && since(t0) < 240) {
            const auto f0 = Clock::now();
            w.frame();
            worstFrame = std::max(worstFrame, since(f0));
            ++frames;
            if (w.mpBotCount() == 0) ++framesWhileGenerating;
            std::this_thread::sleep_for(std::chrono::milliseconds(5)); // the worker has the cores
        }
        CHECK(w.mpBotCount() == 2);
        CHECK(w.mpPendingBots() == 0);
        CHECK(framesWhileGenerating >= 5); // the server frames ran before the graph was ready
        CHECK(worstFrame < 1.0);           // none of them waited for the generation
        CHECK(navFiles(dir) == 1);         // the worker wrote the cache
        CHECK(w.mpNavReady());
        CHECK(w.mpNav().size() > 100);
        for (int i = 0; i < 200; ++i) w.frame(); // the bots play on the graph
        CHECK(w.mpBotCount() == 2);
        std::cout << "frames " << frames << ", before the bots " << framesWhileGenerating << ", worst frame " << worstFrame << " s\n";
    }

    // 2. Cache hit: ready at once, the bots join without waiting.
    {
        iw2::game::World w(vfs, "mp_toujane", true);
        w.mpStart("dm");
        w.frame();
        CHECK(w.mpNavReady());
        w.mpSetPendingBots(1);
        for (int i = 0; i < 5 && w.mpBotCount() < 1; ++i) w.frame();
        CHECK(w.mpBotCount() == 1);
    }

    // 3. A pending request is cancelled by 0 and no bot joins.
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    {
        iw2::game::World w(vfs, "mp_toujane", true);
        w.mpStart("dm");
        w.frame();
        w.mpSetPendingBots(3);
        w.mpSetPendingBots(0);
        CHECK(!w.mpNavReady() || w.mpBotCount() == 0);
        for (int i = 0; i < 20; ++i) w.frame();
        CHECK(w.mpBotCount() == 0);
        // The world goes away while the job runs: the worker is detached, finishes on its own data and writes the cache.
    }
    const auto t1 = Clock::now();
    while (navFiles(dir) == 0 && since(t1) < 240) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(navFiles(dir) == 1);

    std::filesystem::remove_all(dir, ec);
    return failures ? 1 : 0;
}
