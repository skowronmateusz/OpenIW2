// sound_blend voices play the fraction interpolated between the last two server frames by the client render fraction (cgame 0x4ac8a0,
// docs/spec/sound.md "Sound blend entities"). Needs IW2_MAIN.
#include "fs/vfs.h"
#include "game/world.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>
#include <utility>

using namespace iw2::game;

static int failures = 0;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                                \
        }                                                                              \
    } while (0)

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "soundblend test skipped (IW2_MAIN not set)\n";
        return 0;
    }
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("iw2_soundblend_" + std::to_string(::getpid()));
    fs::create_directories(dir / "maps");
    {
        std::ofstream f(dir / "maps" / "zz_soundblend.gsc");
        f << "blend(v)\n{\n\tif (!isdefined(level.zzb))\n\t\tlevel.zzb = spawn(\"sound_blend\", (0, 0, 0));\n\tlevel.zzb setSoundBlend(\"a_null\", \"a\", v);\n}\n";
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    vfs.mountDirectory(dir.string());
    {
        World w(vfs, "duhoc_assault");
        float lastF = -1.0f;
        int plays = 0;
        w.playBlendSound = [&](const std::string&, const std::string&, float f, const Vec3&, int) {
            lastF = f;
            ++plays;
            return 7;
        };
        w.setBlendSound = [&](int, float f, const Vec3&) {
            lastF = f;
            return true;
        };
        w.start();
        auto run = [&](float v) {
            w.vm().start("maps/zz_soundblend.gsc", "blend", {iw2::script::Value(v)}, iw2::script::Value(w.vm().level()));
            w.vm().drainReady();
        };
        run(0.0f);
        for (int i = 0; i < 3; ++i) w.frame();
        w.refreshSoundBlends(1.0f);
        CHECK(plays >= 1 && std::fabs(lastF) < 1e-6f); // settled at 0
        run(1.0f);
        w.frame(); // the server frame that carries the new value: previous 0, current 1
        w.refreshSoundBlends(0.0f);
        CHECK(std::fabs(lastF - 0.0f) < 1e-6f); // the start of the interval shows the previous snapshot's value
        w.refreshSoundBlends(0.25f);
        CHECK(std::fabs(lastF - 0.25f) < 1e-6f);
        w.refreshSoundBlends(0.8f);
        CHECK(std::fabs(lastF - 0.8f) < 1e-6f);
        w.refreshSoundBlends(1.0f);
        CHECK(std::fabs(lastF - 1.0f) < 1e-6f);
        w.frame(); // the next server frame: both snapshots hold 1
        w.refreshSoundBlends(0.5f);
        CHECK(std::fabs(lastF - 1.0f) < 1e-6f);
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (failures) return 1;
    std::cout << "soundblend test passed\n";
    return 0;
}
