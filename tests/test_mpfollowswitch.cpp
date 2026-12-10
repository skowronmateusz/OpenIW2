// A spectator switching the followed client must not play the new target's earlier weapon events (docs/spec/mp-hud.md
// "Change of identity"): the new followed player state's ring holds that client's old shots, and before the rule a
// network follower played up to four of them as fresh shots (fire sound, muzzle flash, tracer and impact) at every
// switch. The view weapon's kick and flash count (game::FollowShotCount) takes the same rule for the host's killcam rig.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <string>

#include "fs/vfs.h"
#include "game/mpkillcam.h"
#include "game/viewweapon.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "netgame/remoteview.h"

using namespace iw2;

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

constexpr int kEvFireWeapon = game::mpev::kFireWeapon;

// A followed player state (pm_flags 0x400000) of `client` in its life `spawn`, with its event ring at `seq` full of
// fire events of weapon index 1.
net::ClientSnapshot followed(int msg, int client, int spawn, int seq, int fireEv) {
    net::ClientSnapshot s;
    s.valid = true;
    s.messageNum = msg;
    s.serverTime = 1000 + 50 * msg;
    s.ps.assign(1600, 0);
    auto putI = [&](int off, int32_t v) { std::memcpy(s.ps.data() + off, &v, 4); };
    putI(12, 0x400000);
    putI(204, client);
    putI(320, spawn);
    putI(164, seq & 0xff);
    for (int i = 0; i < 4; ++i) {
        putI(168 + 4 * i, fireEv);
        putI(184 + 4 * i, 1);
    }
    putI(212, 1);
    return s;
}

int fires(const netgame::RemoteView& rv, const net::ClientSnapshot& s, const std::map<int, std::string>& cs) {
    return rv.killcamView(s, s, 1.0f, cs, 0, nullptr).fireCount;
}

void networkFollower(game::World& w, int fireEv) {
    netgame::RemoteView rv;
    std::map<int, std::string> cs;
    int msg = 1;
    // Each target has fired earlier: its ring sequence stands well past the follower's last one, the ring all shots.
    const int seqOf[4] = {37, 112, 5, 250};
    auto s = followed(msg++, 0, 1, seqOf[0], fireEv);
    rv.followEvents(w, s, cs, 0);
    CHECK(fires(rv, s, cs) == 0); // the start of a follow plays nothing old
    for (int round = 0; round < 40; ++round) {
        const int target = (round + 1) % 4;
        for (int k = 0; k < 3; ++k) { // a few snapshots of the new target, which does not fire
            s = followed(msg++, target, 1, seqOf[target], fireEv);
            rv.followEvents(w, s, cs, 0);
        }
        CHECK(fires(rv, s, cs) == 0);
    }
    // A respawn of the followed client (new spawn count) with a moved ring plays nothing either.
    s = followed(msg++, 2, 2, seqOf[2] + 3, fireEv);
    rv.followEvents(w, s, cs, 0);
    CHECK(fires(rv, s, cs) == 0);
    // Positive control: a real shot of the followed client (its sequence moves by one) is played.
    s = followed(msg++, 2, 2, seqOf[2] + 4, fireEv);
    rv.followEvents(w, s, cs, 0);
    CHECK(fires(rv, s, cs) == 1);
}

void hostShotCount() {
    game::FollowShotCount c;
    CHECK(c.take(3, 10, true) == 0);  // a new killcam: earlier shots are not kicked
    CHECK(c.take(3, 12, false) == 2); // two new shots of the same client
    CHECK(c.take(5, 40, false) == 0); // another client with more shots: a switch, not shots
    CHECK(c.take(3, 12, false) == 0); // and back
    CHECK(c.take(3, 13, false) == 1);
}
} // namespace

int main() {
    hostShotCount();
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "IW2_MAIN not set, network part skipped\n";
        return failures ? 1 : 0;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    game::World w(vfs, "mp_toujane", true);
    networkFollower(w, kEvFireWeapon);
    if (failures) std::cerr << failures << " failure(s)\n";
    else std::cout << "ok\n";
    return failures ? 1 : 0;
}
