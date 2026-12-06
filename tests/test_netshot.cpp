// The shared shot of a network client (docs/spec/net.md section 10 "View angles", section 13 "Shot direction and
// spread" and "Bullet hit events"): the view kick in the command angles, the spread seed, the test for the server's
// hit event of an own shot, and the shot inputs and aim spread notes of the client's prediction. No game data.
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <set>
#include <vector>

#include "game/collision.h"
#include "netgame/netmove.h"
#include "netgame/netshot.h"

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

bool near(float a, float b, float eps = 0.01f) { return std::fabs(a - b) <= eps; }

// The first two numbers of a shot's spread sequence (World::fireWeaponShot: the angle, then the radius).
std::array<int, 2> firstDraws(int64_t seed) {
    uint32_t s = uint32_t(seed);
    std::array<int, 2> out{};
    for (int& v : out) {
        s = s * 0x343fd + 0x269ec3;
        v = int(s >> 0x11 & 0x7fff);
    }
    return out;
}

void kick() {
    // The command's view is the camera plus the recoil's view kick; the pitch stays within 89 degrees.
    const auto v = netgame::kickedView(10.0f, 200.0f, {-3.5f, 1.25f, 0.6f});
    CHECK(near(v[0], 6.5f) && near(v[1], 201.25f));
    CHECK(near(netgame::kickedView(-88.0f, 0.0f, {-5.0f, 0.0f, 0.0f})[0], -89.0f));
    CHECK(near(netgame::kickedView(88.0f, 0.0f, {5.0f, 0.0f, 0.0f})[0], 89.0f));
    const auto none = netgame::kickedView(12.0f, 34.0f, {0.0f, 0.0f, 0.0f});
    CHECK(near(none[0], 12.0f, 0.0f) && near(none[1], 34.0f, 0.0f));
}

void seed() {
    // The same command time and shot number give the same seed on both sides; another time or shot gives another.
    CHECK(netgame::shotSpreadSeed(123456, 0) == netgame::shotSpreadSeed(123456, 0));
    CHECK(netgame::shotSpreadSeed(123456, 0) != netgame::shotSpreadSeed(123457, 0));
    CHECK(netgame::shotSpreadSeed(123456, 0) != netgame::shotSpreadSeed(123456, 1));
    // Never negative (World::fireSpreadSeed keeps -1 for "none"), and distinct over a long run of command times.
    std::set<int64_t> seen;
    bool negative = false;
    for (int t = 0; t < 20000; ++t)
        for (int shot = 0; shot < 2; ++shot) {
            const int64_t s = netgame::shotSpreadSeed(1000000 + t, shot);
            negative |= s < 0;
            seen.insert(s);
        }
    CHECK(!negative);
    CHECK(seen.size() > 39990);
    // Neighbouring command times give unrelated points of the disc: the angle and the radius fill their ranges evenly
    // (8 sectors and 4 rings over 4096 consecutive milliseconds), and the step from one time to the next is not small.
    std::array<int, 8> sectors{};
    std::array<int, 4> rings{};
    int closeSteps = 0;
    int prevAngle = -1;
    for (int t = 0; t < 4096; ++t) {
        const auto d = firstDraws(netgame::shotSpreadSeed(5000000 + t, 0));
        ++sectors[size_t(d[0] * 8 / 32768)];
        ++rings[size_t(d[1] * 4 / 32768)];
        if (prevAngle >= 0 && std::abs(d[0] - prevAngle) < 328) ++closeSteps; // within 1 % of the range
        prevAngle = d[0];
    }
    for (const int n : sectors) CHECK(n > 400 && n < 630);  // 512 expected
    for (const int n : rings) CHECK(n > 900 && n < 1150);   // 1024 expected
    CHECK(closeSteps < 160);                                // about 2 % of 4095 expected
}

void clientHit() {
    // The server's event for a hit on a client: 0xb6 / 0xb7 with the flesh surface and one direction byte as both
    // normal and reflection. A world impact (another surface, or a reflection off the normal), the pellet event and the
    // victim's own sound event are not.
    CHECK(netgame::ownClientHit(0xb6, 7, 40, 40));
    CHECK(netgame::ownClientHit(0xb7, 7, 0, 0));
    CHECK(!netgame::ownClientHit(0xb6, 7, 40, 41));
    CHECK(!netgame::ownClientHit(0xb6, 3, 40, 40));
    CHECK(!netgame::ownClientHit(0xb5, 7, 40, 40));
    CHECK(!netgame::ownClientHit(0xb9, 7, 40, 40));
    CHECK(!netgame::ownClientHit(0xba, 7, 40, 40));
}

net::UserCmd command(int time, float pitch, float yaw) { return netgame::makeUserCmd(time, 0, 0, 0, pitch, yaw, 0); }

void shotAim() {
    const game::CollisionWorld empty;
    netgame::PsFields server;
    server.commandTime = 1000;
    server.viewangles[0] = 5.0f;
    server.viewangles[1] = 100.0f;
    // No command after the acknowledged one: the view the server holds.
    {
        netgame::Predictor p;
        p.predict(empty, server, {}, nullptr, 0);
        CHECK(near(p.shotAim().pitch, 5.0f) && near(p.shotAim().yaw, 100.0f) && near(p.shotAim().eyeYaw, 100.0f));
    }
    // The first command after it fires along the acknowledged view, from an eye that leans along its own yaw; the
    // second one along the first command's view.
    {
        netgame::Predictor p;
        p.predict(empty, server, {command(1010, 10.0f, 110.0f)}, nullptr, 0);
        CHECK(near(p.shotAim().pitch, 5.0f) && near(p.shotAim().yaw, 100.0f) && near(p.shotAim().eyeYaw, 110.0f));
        p.predict(empty, server, {command(1010, 10.0f, 110.0f), command(1020, -20.0f, 120.0f)}, nullptr, 0);
        CHECK(near(p.shotAim().pitch, 10.0f) && near(p.shotAim().yaw, 110.0f) && near(p.shotAim().eyeYaw, 120.0f));
        // Once the server has run the first one, its view comes with the player state: the same inputs again.
        netgame::PsFields acked = server;
        acked.commandTime = 1010;
        acked.viewangles[0] = 10.0f;
        acked.viewangles[1] = 110.0f;
        p.predict(empty, acked, {command(1010, 10.0f, 110.0f), command(1020, -20.0f, 120.0f)}, nullptr, 0);
        CHECK(near(p.shotAim().pitch, 10.0f) && near(p.shotAim().yaw, 110.0f) && near(p.shotAim().eyeYaw, 120.0f));
    }
    // The server's delta_angles turn every command's view (docs/spec/net.md section 10 "View angles").
    {
        netgame::Predictor p;
        netgame::PsFields turned = server;
        turned.deltaAngles[1] = int(std::lround(30.0f * 65536.0f / 360.0f));
        p.predict(empty, turned, {command(1010, 10.0f, 110.0f), command(1020, 0.0f, 120.0f)}, nullptr, 0);
        CHECK(near(p.shotAim().yaw, 140.0f) && near(p.shotAim().eyeYaw, 150.0f));
    }
    // A command that is not newer than the one before it is not run by the server: it leaves the view as it was.
    {
        netgame::Predictor p;
        p.predict(empty, server, {command(1010, 10.0f, 110.0f), command(1010, 40.0f, 170.0f), command(1020, 0.0f, 120.0f)}, nullptr, 0);
        CHECK(near(p.shotAim().pitch, 10.0f) && near(p.shotAim().yaw, 110.0f) && near(p.shotAim().eyeYaw, 120.0f));
    }
    // Intermission keeps the view the server set: the commands' angles are ignored.
    {
        netgame::Predictor p;
        netgame::PsFields still = server;
        still.pmType = 5;
        p.predict(empty, still, {command(1010, 10.0f, 110.0f), command(1020, 0.0f, 120.0f)}, nullptr, 0);
        CHECK(near(p.shotAim().pitch, 5.0f) && near(p.shotAim().yaw, 100.0f) && near(p.shotAim().eyeYaw, 100.0f));
    }
}

void aimSpreadNotes() {
    const game::CollisionWorld empty;
    netgame::PsFields server;
    server.commandTime = 1000;
    // A weapon with a hip spread decay, so the move changes the scale by a little per command (without one the scale
    // drops to 0 at once): in the air of the empty world it rises by (2.56 - 4.2 / 2) * 0.01 * 255 = 1.17 per 10 ms.
    netgame::WeaponMove wm;
    wm.params.hipSpread.decayRate = 4.2f;
    const std::vector<net::UserCmd> one{command(1010, 0, 0)};
    const std::vector<net::UserCmd> two{command(1010, 0, 0), command(1020, 0, 0)};
    netgame::Predictor p;
    // The scale before the first command's move is the state's own (255 for a fresh one).
    p.predict(empty, server, one, &wm, 0);
    CHECK(near(p.shotAim().aimSpread, 255.0f));
    const float afterMove = p.state().aimSpread;
    CHECK(near(afterMove, 255.0f));
    // The weapon step of that command set the scale (a shot, a raised weapon): the state holds it at once ...
    p.noteAimSpread(1010, 77.0f);
    CHECK(near(p.state().aimSpread, 77.0f));
    // ... the next command starts from it (its shot's spread angle), also when the first one is run again ...
    p.predict(empty, server, two, &wm, 0);
    CHECK(near(p.shotAim().aimSpread, 77.0f));
    const float second = p.state().aimSpread;
    CHECK(near(second, 77.0f + (2.56f - 2.1f) * 0.01f * 255.0f, 0.05f));
    p.predict(empty, server, two, &wm, 0);
    CHECK(near(p.shotAim().aimSpread, 77.0f) && near(p.state().aimSpread, second, 0.0001f));
    // ... and after the server has run it (the note is dropped, the kept state carries the value).
    netgame::PsFields acked = server;
    acked.commandTime = 1010;
    p.predict(empty, acked, two, &wm, 0);
    CHECK(near(p.shotAim().aimSpread, 77.0f) && near(p.state().aimSpread, second, 0.0001f));
    // Without the note the second command starts from the move's own value.
    netgame::Predictor plain;
    plain.predict(empty, server, two, &wm, 0);
    CHECK(near(plain.shotAim().aimSpread, afterMove, 0.0001f));
    // A respawn starts afresh: no note of the old life is applied.
    netgame::PsFields respawned = acked;
    respawned.spawnCount = 1;
    p.noteAimSpread(1020, 33.0f);
    CHECK(near(p.state().aimSpread, 33.0f));
    p.predict(empty, respawned, two, &wm, 0);
    CHECK(near(p.state().aimSpread, 255.0f));
}

} // namespace

int main() {
    kick();
    seed();
    clientHit();
    shotAim();
    aimSpreadNotes();
    if (failures) {
        std::cerr << failures << " checks failed\n";
        return 1;
    }
    std::cout << "netshot ok\n";
    return 0;
}
