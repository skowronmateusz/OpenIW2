// An effect played in the past (the killcam's seed, docs/spec/mp-hud.md "Effects in the killcam") runs forward to the drawn
// time: the effects an emitter starts begin at their own times, and what has ended by then is gone.
#include "assets/efx.h"
#include "fs/vfs.h"
#include "game/fx.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

using iw2::game::FxSystem;

// The emitter starts a short-lived puff every 20 units of its path; the loader knows the puff.
const char* const kEmitter =
    "Emitter\n{\n\tname e\n\tflags emitFx absoluteVel\n\tlife 8000\n\tdensity 20 20\n\tvariance 0 0\n\temitFx\n\t[\n\t\tfx/puff.efx\n\t]\n"
    "\tvelocityX\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 100\n\t\t]\n\t}\n\tshaders\n\t[\n\t\tgfx_e\n\t]\n}\n";
FxSystem make() {
    static const auto puff = std::make_shared<const iw2::assets::EfxEffect>(
        iw2::assets::parseEfx("Particle\n{\n\tname p\n\tlife 1000\n\tsize\n\t{\n\t\tcurve\n\t\t[\n\t\t\t0 4\n\t\t]\n\t}\n\tshaders\n\t[\n\t\tgfx_p\n\t]\n}\n"));
    FxSystem s;
    s.loader = [](const std::string&) { return puff; };
    return s;
}
} // namespace

int main() {
    const auto emitter = std::make_shared<const iw2::assets::EfxEffect>(iw2::assets::parseEfx(kEmitter));

    // Played live at 0 and drawn every 50 ms, against played 4 s ago and drawn once at 4 s: the same puffs at the same places.
    FxSystem live = make(), past = make();
    live.play(emitter, {0, 0, 0}, {1, 0, 0}, 0);
    for (int64_t t = 50; t <= 4000; t += 50) (void)live.sprites(t);
    const auto a = live.sprites(4000);
    (void)past.sprites(4000); // the system has drawn its frame at 4000 already (a killcam starts in the middle of a frame loop)
    past.play(emitter, {0, 0, 0}, {1, 0, 0}, 0);
    const auto b = past.sprites(4050);
    const auto a2 = live.sprites(4050);
    std::cout << "live puffs " << a2.size() << ", past " << b.size() << "\n";
    CHECK(!a.empty());
    CHECK(a2.size() >= 4 && a2.size() <= 6);
    CHECK(b.size() >= 4 && b.size() <= 6); // 1 s of puffs, 5 a second (not the 40 of a whole run started at the drawn time)
    // The puffs began at their own times, not all at the drawn time: the positions spread along the emitter's path.
    float minX = 1e9f, maxX = -1e9f;
    for (const auto& s : b) minX = std::min(minX, s.position[0]), maxX = std::max(maxX, s.position[0]);
    CHECK(maxX - minX > 60.0f);
    CHECK(std::abs(int(b.size()) - int(a2.size())) <= 3);

    // An effect that ended before the drawn time is gone.
    FxSystem gone = make();
    (void)gone.sprites(20000);
    gone.play(emitter, {0, 0, 0}, {1, 0, 0}, 0);
    CHECK(gone.sprites(20050).empty());
    // The shipped smoke grenade (its cloud lives 60 s): played 40 s ago and drawn now it is a cloud, 70 s ago it is over; the
    // run forward costs a fraction of a second.
    if (const char* main = std::getenv("IW2_MAIN")) {
        iw2::fs::Vfs vfs;
        vfs.mountDirectory(main);
        std::map<std::string, std::shared_ptr<const iw2::assets::EfxEffect>> cache;
        FxSystem sys;
        sys.loader = [&](const std::string& path) -> std::shared_ptr<const iw2::assets::EfxEffect> {
            auto& e = cache[path];
            if (!e)
                if (const auto d = vfs.read(path)) e = std::make_shared<iw2::assets::EfxEffect>(iw2::assets::parseEfx(std::string_view(reinterpret_cast<const char*>(d->data()), d->size())));
            return e;
        };
        const auto smoke = sys.loader("fx/props/american_smoke_grenade.efx");
        CHECK(smoke != nullptr);
        if (smoke) {
            (void)sys.sprites(100000);
            sys.play(smoke, {0, 0, 0}, {0, 0, 1}, 60000);
            const auto t0 = std::chrono::steady_clock::now();
            const auto at40 = sys.sprites(100000);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            std::cout << "smoke grenade run forward 40 s: " << at40.size() << " sprites, " << ms << " ms\n";
            CHECK(at40.size() > 20);
            CHECK(ms < 2000.0);
            FxSystem over;
            over.loader = sys.loader;
            (void)over.sprites(200000);
            over.play(smoke, {0, 0, 0}, {0, 0, 1}, 130000);
            CHECK(over.sprites(200000).empty());
        }
    }
    std::cout << (failures ? "fxcatchup: FAILED\n" : "fxcatchup: ok\n");
    return failures ? 1 : 0;
}
