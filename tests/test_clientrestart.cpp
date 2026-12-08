// The client caches across an in-place restart (docs/spec/mp.md "Fast restart", src/game/clientlevel.h): the host's fast_restart
// rebuilds the World in the same object, so the animation library, trees and entities the client's caches point into are gone
// while the World's address is the same. The test runs a listen-server-like level: players in the game, the player's shadow body
// posed every frame, the interpolation caches filled from the entities' animation states, and several fast restarts in a row,
// with the reset the frame loop runs and once without it (the body is keyed by the level instance, so it cannot outlive its
// level). Run under AddressSanitizer it finds a read of freed animation data. A last check reads iw2view's source (argv[1]) for the
// shape of the reset: the restart block and the level change run the same function, and no cache is keyed by a World address.
// Needs IW2_MAIN.
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/clientlevel.h"
#include "game/playeranimscript.h"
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

using namespace iw2;
using game::World;

// What the frame loop does every rendered frame for the cache: the entities' animation states before the frame, the shadow body.
struct Client {
    game::ClientLevelCaches caches;
    const game::PlayerAnimScript& script;
    int64_t renderMs = 1000;
    int posed = 0;
    explicit Client(const game::PlayerAnimScript& s) : script(s) {}

    void frame(World& w, bool moving, int viewHeight) {
        caches.bind(w); // as the frame loop does before it writes and reads the caches
        // The interpolated pose reads the cached state advanced by the fraction, as the draw does: it comes before this frame's capture, so the
        // states are those of the frame before (and of the old level just after a restart).
        for (auto& [n, a] : caches.prevAnim) {
            game::AnimState copy = a;
            copy.update(0.016f, nullptr, false);
            (void)n;
        }
        for (const auto& e : w.entities())
            if (e->anim) {
                caches.prevAnim.erase(e->number);
                caches.prevAnim.emplace(e->number, *e->anim);
            }
        game::PlayerShadowInput in;
        in.renderMs = renderMs += 16;
        in.weapon = "thompson", in.weaponClass = "smg", in.mpAnimType = "thompson";
        in.clip = 20;
        in.viewHeightTarget = viewHeight;
        in.vx = moving ? 190.0f : 0.0f;
        in.yaw = float(renderMs % 360);
        game::PlayerShadowBody& body = caches.shadowBody.get(w, script);
        if (body.update(in)) ++posed;
    }
};

void connectAll(World& w) {
    w.mpStart("dm");
    for (const char* name : {"alpha", "bravo", "charlie", "delta"}) {
        const int c = w.mpConnect(name);
        w.mpBegin(c);
        w.frame();
        w.mpAutoJoin(c);
    }
    for (int i = 0; i < 40; ++i) w.frame();
}

void hostRestarts(const fs::Vfs& vfs, const game::PlayerAnimScript& script, bool resetOnRestart) {
    World w(vfs, "mp_toujane", true);
    connectAll(w);
    Client client(script);
    const World* address = &w;
    uint64_t lastInstance = w.instanceId();
    std::vector<int> stopped; // the voices the level's entities held, ended by the restart (the front end owns them)
    w.stopSound = [&](int h) { stopped.push_back(h); };
    for (int round = 0; round < 6; ++round) {
        for (int i = 0; i < 20; ++i) {
            w.frame();
            client.frame(w, i % 3 != 0, i < 12 ? 60 : 40);
        }
        CHECK(client.caches.shadowBody.has() && client.caches.shadowBody.instance() == w.instanceId());
        CHECK(!client.caches.prevAnim.empty());
        w.mpClientEntity(0)->obj->set("$loopsound", script::Value(int32_t(4200 + round))); // a loop the entity started
        stopped.clear();
        CHECK(w.mpQueueFastRestart());
        const int before = w.mpRestarts();
        w.frame(); // the restart runs at the end of this frame: the World is built again in the same object
        CHECK(w.mpRestarts() == before + 1);
        CHECK(std::find(stopped.begin(), stopped.end(), 4200 + round) != stopped.end());
        CHECK(&w == address);                   // the address says nothing about the level
        CHECK(w.instanceId() != lastInstance);  // the instance number does
        lastInstance = w.instanceId();
        if (resetOnRestart) {
            client.caches.reset(); // the frame loop's restart block
            CHECK(!client.caches.shadowBody.has() && client.caches.prevAnim.empty() && client.caches.lerpPrev.empty());
        } else {
            // Without the explicit reset everything is still tied to the old instance: the first use of the caches (bind) drops it,
            // the entity numbers being new but the same, so a state of the old level must never be read.
            CHECK(client.caches.shadowBody.instance() != w.instanceId());
            CHECK(!client.caches.prevAnim.empty());
        }
        for (int c = 0; c < 4; ++c) w.mpAutoJoin(c); // the team choice starts again after a restart
        for (int i = 0; i < 40; ++i) {
            w.frame();
            client.frame(w, true, 60);
        }
        CHECK(client.caches.shadowBody.instance() == w.instanceId());
    }
    CHECK(client.posed > 100);
    CHECK(w.mpRestarts() == 6);
}

// A World built over another one at the same address (the level load of iw2view's load path when the allocator reuses it).
void worldReplaced(const fs::Vfs& vfs, const game::PlayerAnimScript& script) {
    auto w = std::make_unique<World>(vfs, "mp_toujane", true);
    connectAll(*w);
    Client client(script);
    for (int i = 0; i < 10; ++i) {
        w->frame();
        client.frame(*w, true, 60);
    }
    const uint64_t first = w->instanceId();
    w.reset();
    w = std::make_unique<World>(vfs, "mp_toujane", true);
    CHECK(w->instanceId() != first);
    connectAll(*w);
    for (int i = 0; i < 10; ++i) {
        w->frame();
        client.frame(*w, true, 60);
    }
    CHECK(client.caches.shadowBody.instance() == w->instanceId());
}

std::string readFile(const char* path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
int count(const std::string& hay, const std::string& needle) {
    int n = 0;
    for (size_t p = hay.find(needle); p != std::string::npos; p = hay.find(needle, p + 1)) ++n;
    return n;
}

// The shape of iw2view's reset: one function for what a level owns on the client, run by the level change and the restart block.
void sourceShape(const char* path) {
    const std::string src = readFile(path);
    if (src.empty()) {
        std::cerr << "cannot read " << path << "\n";
        ++failures;
        return;
    }
    CHECK(count(src, "void resetLevelBoundState(ClientState& ctx) {") == 1);
    CHECK(count(src, "resetLevelBoundState(ctx);") == 2);    // resetClientState and the restart block
    CHECK(count(src, "levelCaches.reset();") == 1);          // the one reset of the caches
    CHECK(count(src, "const game::World* animWorld") == 0);  // no cache keyed by a World address
    CHECK(count(src, "const game::World* squadWorld") == 0);
}

} // namespace

int main(int argc, char** argv) {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    game::PlayerAnimScript script;
    const auto bytes = vfs.read("mp/playeranim.script");
    if (!bytes || !script.parse(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()))) {
        std::cerr << "mp/playeranim.script missing\n";
        return 1;
    }
    hostRestarts(vfs, script, true);
    hostRestarts(vfs, script, false);
    worldReplaced(vfs, script);
    if (argc > 1) sourceShape(argv[1]);
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "clientrestart: ok\n";
    return failures ? 1 : 0;
}
