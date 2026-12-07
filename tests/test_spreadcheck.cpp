// The server's spread check (docs/spec/net.md section 13 "Spread check"), on made-up clients: command streams with the
// views of honest players (standing still, turning, pulling the recoil down, walking the fire onto a target after each
// impact, with storms that lose commands) are never flagged, and the clients that use the seed are: the ones that turn
// the view against the coming point (in the last command, in every command, held since the shot before, eased in) and
// the ones that pick the command time by its point. No game data.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <vector>

#include "netgame/netshot.h"
#include "netgame/spreadcheck.h"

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
using netgame::SpreadCheck;

enum class Use { None, Snap, Every, Hold, Ease, Pick, PickEnds };

struct Session {
    Use use = Use::None;
    float share = 1.0f;   // the part of the shots the seed is used for
    int candidates = 4;   // Pick: command times to choose from
    bool storms = false;  // commands lost in stretches
    float feedback = 0;   // the honest player's correction after each impact, as a part of the point's turn
};

struct Outcome {
    int shots = 0, flags = 0, firstFlagShot = -1, firstFlagTest = -1;
    std::array<float, SpreadCheck::kTests> widest{};  // the widest window and whole-run values seen
};

struct Cmd {
    int time = 0;
    bool fire = false;
    float pitch = 0, yaw = 0;
    float spread = 0;
};

// A stream of commands of one client and what the check makes of it.
Outcome run(const Session& s, uint32_t seedOf, int seconds) {
    std::mt19937 rng(seedOf);
    const auto uni = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(rng); };
    const auto pickInt = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
    // The command times: a frame rate of the client's, at times uneven; a storm loses the commands of its dark stretches.
    static const int rates[] = {4, 8, 8, 8, 10, 16, 17, 33};
    int rate = rates[pickInt(0, 7)];
    if (s.use == Use::Pick || s.use == Use::PickEnds) rate = std::max(rate, s.candidates + 1);
    const bool uneven = pickInt(0, 2) == 0;
    std::vector<Cmd> cmds;
    int t = 100000 + pickInt(0, 100000);
    const int end = t + seconds * 1000;
    int stormAt = t + pickInt(2000, 6000);
    while (t < end) {
        t += uneven ? std::max(1, rate + pickInt(-rate / 2, rate / 2)) : rate;
        if (s.storms && t >= stormAt) {
            for (int k = 0; k < 17; ++k) {
                t += pickInt(100, 158);                       // dark: these commands never reach the server
                for (int open = pickInt(17, 40); open > 0; open -= rate) {
                    t += rate;
                    cmds.push_back({t});
                }
            }
            stormAt = t + pickInt(3000, 8000);
            continue;
        }
        cmds.push_back({t});
    }
    // The trigger: bursts and single shots of a weapon with its fire time; the spread angle of each burst.
    {
        const int fireMs = pickInt(0, 3) == 0 ? pickInt(250, 500) : pickInt(60, 130);
        int next = 0, holdUntil = 0, releaseUntil = cmds.front().time + 300;
        float spread = 3.0f;
        for (Cmd& c : cmds) {
            if (c.time >= releaseUntil && c.time >= holdUntil) {
                holdUntil = c.time + pickInt(100, 3000);
                releaseUntil = holdUntil + pickInt(150, 1500);
                spread = uni(0.5f, 5.5f);
            }
            if (c.time < holdUntil && c.time >= next) {
                c.fire = true;
                c.spread = spread;
                next = c.time + fireMs;
            }
        }
    }
    // A client that picks its command times: of the next `candidates` milliseconds the one whose point is nearest
    // the middle (for the shots it uses the seed on).
    // PickEnds takes the nearest point for one shot and the farthest for the next, so that the mean distance stays
    // where chance has it while every other bullet goes where the view points.
    if (s.use == Use::Pick || s.use == Use::PickEnds) {
        bool far = false;
        for (Cmd& c : cmds) {
            if (!c.fire || uni(0, 1) > s.share) continue;
            int best = c.time;
            for (int k = 1; k < s.candidates; ++k) {
                const float r = netgame::spreadDiscPoint(netgame::shotSpreadSeed(c.time + k, 0)).radius;
                const float b = netgame::spreadDiscPoint(netgame::shotSpreadSeed(best, 0)).radius;
                if (far ? r > b : r < b) best = c.time + k;
            }
            c.time = best;
            if (s.use == Use::PickEnds) far = !far;
        }
    }
    // The view of an honest player: a target followed at a rate that changes, the hand's noise, the recoil of every
    // shot with the pull against it, and the correction after an impact was seen.
    {
        float pitch = uni(-20, 20), yaw = uni(0, 360), ratePitch = 0, rateYaw = 0, kickPitch = 0, kickYaw = 0;
        float owedPitch = 0, owedYaw = 0;
        int changeAt = 0, last = cmds.front().time;
        const float pull = uni(0.0f, 12.0f);    // degrees a second down while the kick is up
        const float still = pickInt(0, 4) == 0 ? 0.0f : 1.0f;
        for (Cmd& c : cmds) {
            const float dt = float(c.time - last) / 1000.0f;
            last = c.time;
            if (c.time >= changeAt) {
                changeAt = c.time + pickInt(200, 1500);
                rateYaw = still * uni(-90, 90);
                ratePitch = still * uni(-15, 15);
            }
            pitch += ratePitch * dt + still * uni(-0.02f, 0.02f);
            yaw += rateYaw * dt + still * uni(-0.02f, 0.02f);
            kickPitch *= std::exp(-dt * 6.0f);
            kickYaw *= std::exp(-dt * 6.0f);
            if (kickPitch < -0.1f) pitch += pull * dt;
            // The correction after an impact: a part of what is owed with every command.
            const float pay = std::min(1.0f, dt * 8.0f);
            pitch += owedPitch * pay;
            yaw += owedYaw * pay;
            owedPitch -= owedPitch * pay;
            owedYaw -= owedYaw * pay;
            pitch = std::clamp(pitch, -80.0f, 80.0f);
            c.pitch = std::clamp(pitch + kickPitch, -89.0f, 89.0f);
            c.yaw = yaw + kickYaw;
            if (c.fire) {  // after this command's shot: its kick, and the player sees where it went
                kickPitch -= uni(0.3f, 1.6f);
                kickYaw += uni(-0.8f, 0.8f);
                const auto o = netgame::spreadTurn(netgame::spreadDiscPoint(netgame::shotSpreadSeed(c.time, 0)), c.spread);
                owedPitch -= s.feedback * o[0];
                owedYaw -= s.feedback * o[1] / std::cos(c.pitch * float(M_PI) / 180.0f);
            }
        }
    }
    // The clients that turn the view against the coming point. The shot of command i is fired along the view of
    // command i - 1.
    const auto turnOf = [&](const Cmd& shot) { return netgame::spreadTurn(netgame::spreadDiscPoint(netgame::shotSpreadSeed(shot.time, 0)), shot.spread); };
    const auto against = [&](Cmd& c, const std::array<float, 2>& o, float part) {
        c.pitch -= o[0] * part;
        c.yaw -= o[1] * part / std::cos(c.pitch * float(M_PI) / 180.0f);
    };
    if (s.use == Use::Every) {
        for (size_t i = 0; i + 1 < cmds.size(); ++i) {
            Cmd would = cmds[i + 1];  // the point a shot of the next command would have
            if (would.spread <= 0) would.spread = 3.0f;
            against(cmds[i], turnOf(would), 1.0f);
        }
    } else if (s.use == Use::Snap || s.use == Use::Hold || s.use == Use::Ease) {
        size_t lastShot = 0;
        for (size_t i = 1; i < cmds.size(); ++i) {
            if (!cmds[i].fire) continue;
            const size_t before = lastShot;
            lastShot = i;
            if (uni(0, 1) > s.share) continue;
            const auto o = turnOf(cmds[i]);
            if (s.use == Use::Snap) {
                against(cmds[i - 1], o, 1.0f);
            } else if (s.use == Use::Hold) {  // from the command of the shot before (three commands for a first shot)
                size_t from = cmds[i].time - cmds[before].time <= 300 && before > 0 ? before : (i >= 3 ? i - 3 : 0);
                for (size_t k = from; k < i; ++k) against(cmds[k], o, 1.0f);
            } else {  // eased in over the 80 ms before the shot's view, and out after it
                const int at = cmds[i - 1].time;
                for (size_t k = i - 1; k < cmds.size() && k > 0 && at - cmds[k].time < 80; --k)
                    against(cmds[k], o, 1.0f - float(at - cmds[k].time) / 80.0f);
                for (size_t k = i; k < cmds.size() && cmds[k].time - at < 80; ++k) against(cmds[k], o, 1.0f - float(cmds[k].time - at) / 80.0f);
            }
        }
    }
    // The server's side: every command's shot against the views before it, then the command's view.
    Outcome out;
    SpreadCheck check;
    for (const Cmd& c : cmds) {
        if (c.fire) {
            const int flagged = check.shot(c.time, netgame::shotSpreadSeed(c.time, 0), c.spread);
            if (flagged >= 0 && out.firstFlagShot < 0) {
                out.firstFlagShot = check.shots();
                out.firstFlagTest = flagged;
            }
            for (int k = 0; k < SpreadCheck::kTests; ++k) {
                const SpreadCheck::Stat st = check.stat(k);
                if (st.n >= SpreadCheck::kMinShots) out.widest[size_t(k)] = std::max(out.widest[size_t(k)], st.z);
                if (st.nAll >= SpreadCheck::kMinShots) out.widest[size_t(k)] = std::max(out.widest[size_t(k)], st.zAll);
            }
        }
        check.view(c.time, c.pitch, c.yaw);
    }
    out.shots = check.shots();
    out.flags = check.flags();
    return out;
}

void point() {
    // The disc point is the bullet code's: the angle first, then the radius; the turn is against the axes' right and up.
    for (int i = 0; i < 2000; ++i) {
        const netgame::SpreadPoint p = netgame::spreadDiscPoint(netgame::shotSpreadSeed(5000000 + i * 7, i % 3));
        const float r = std::sqrt(p.x * p.x + p.y * p.y);
        CHECK(r < 1.0f && p.radius > 0.0f && p.radius < 1.0f && std::fabs(p.radius - r) < 1.0f / 32768.0f);
    }
    netgame::SpreadPoint right{1.0f, 0.0f, 1.0f}, up{0.0f, 1.0f, 1.0f};
    CHECK(std::fabs(netgame::spreadTurn(right, 3.0f)[1] + 3.0f) < 1e-3f && netgame::spreadTurn(right, 3.0f)[0] == 0.0f);
    CHECK(std::fabs(netgame::spreadTurn(up, 2.0f)[0] + 2.0f) < 1e-3f && netgame::spreadTurn(up, 2.0f)[1] == 0.0f);
    // Over the command times of a client the radius is even from 0 to 1 and the direction has no favourite.
    double radius = 0, sx = 0, sy = 0;
    const int n = 200000;
    for (int i = 0; i < n; ++i) {
        const netgame::SpreadPoint p = netgame::spreadDiscPoint(netgame::shotSpreadSeed(3000000 + i * 8, 0));
        radius += double(p.radius);
        const float r = std::sqrt(p.x * p.x + p.y * p.y);
        if (r > 0) sx += double(p.x / r), sy += double(p.y / r);
    }
    CHECK(std::fabs(radius / n - 0.5) < 0.005);
    CHECK(std::fabs(sx / n) < 0.01 && std::fabs(sy / n) < 0.01);
    // The same for the even cadences of a held trigger (a shot every so many milliseconds from some start): the
    // radius test finds nothing in them, and the direction of a point says nothing about the direction of the next
    // three (a player who turns against the bullet he saw must not look like one who turns against the coming one).
    float widest = 0, widestSerial = 0;
    for (int every : {60, 75, 90, 97, 100, 105, 110, 120, 150, 400}) {
        std::array<double, 3> serial{};
        std::array<int, 3> serialN{};
        for (int start = 0; start < 40; ++start) {
            SpreadCheck c;
            int t = 700000 + start * 1237;
            c.view(t, 0, 0);
            std::array<float, 3> before{};    // the directions of the three points before, newest first
            for (int i = 0; i < 2000; ++i) {
                t += every;
                const int64_t seed = netgame::shotSpreadSeed(t, 0);
                CHECK(c.shot(t, seed, 3.0f) == -1);
                c.view(t, 0, 0);
                widest = std::max({widest, c.stat(SpreadCheck::Radius).z, c.stat(SpreadCheck::Radius).zAll});
                const netgame::SpreadPoint p = netgame::spreadDiscPoint(seed);
                const float dir = std::atan2(p.y, p.x);
                for (int lag = 0; lag < 3 && lag < i; ++lag) {
                    serial[size_t(lag)] += std::cos(double(dir - before[size_t(lag)]));
                    ++serialN[size_t(lag)];
                }
                before = {dir, before[0], before[1]};
            }
        }
        for (size_t lag = 0; lag < 3; ++lag)
            widestSerial = std::max(widestSerial, float(std::fabs(serial[lag]) / std::sqrt(0.5 * serialN[lag])));
    }
    std::cout << "even cadences: 800000 shots, the radius test at most " << widest
              << "; a point's direction against the three before: at most " << widestSerial << " deviations\n";
    CHECK(widest < 6.0f);
    CHECK(widestSerial < 4.0f);
}

void rules() {
    const int64_t seed = netgame::shotSpreadSeed(123456, 0);
    {  // No view yet, or a spread too small to gain from: not counted.
        SpreadCheck c;
        CHECK(c.shot(1000, seed, 3.0f) == -1 && c.shots() == 0);
        c.view(1000, 0, 0);
        CHECK(c.shot(1008, seed, 0.05f) == -1 && c.shots() == 0);
        CHECK(c.shot(1008, seed, 3.0f) == -1 && c.shots() == 1);
        // One view only: the radius is counted, no turn is.
        CHECK(c.stat(SpreadCheck::Radius).nAll == 1 && c.stat(SpreadCheck::Step).nAll == 0);
    }
    {  // A view that did not turn has no direction: only the radius counts.
        SpreadCheck c;
        for (int i = 0; i < 40; ++i) {
            c.view(1000 + i * 8, 5.0f, 90.0f);
            if (i >= 2) (void)c.shot(1008 + i * 8, netgame::shotSpreadSeed(1008 + i * 8, 0), 3.0f);
        }
        CHECK(c.stat(SpreadCheck::Radius).nAll == 38);
        CHECK(c.stat(SpreadCheck::Step).nAll == 0 && c.stat(SpreadCheck::Lead).nAll == 0 && c.stat(SpreadCheck::Burst).nAll == 0);
    }
    {  // The turn against the point counts as 1, with it as -1, across it as 0; the yaw's wrap at 360 is no turn of 360.
        const netgame::SpreadPoint p = netgame::spreadDiscPoint(seed);
        const auto o = netgame::spreadTurn(p, 3.0f);
        for (int sign : {1, -1, 0}) {
            SpreadCheck c;
            c.view(1000, 0.0f, 359.9f);
            const float dp = sign ? -float(sign) * o[0] : o[1], dy = sign ? -float(sign) * o[1] : -o[0];
            c.view(1008, dp, 359.9f + dy + 360.0f);
            (void)c.shot(1016, seed, 3.0f);
            const SpreadCheck::Stat st = c.stat(SpreadCheck::Step);
            CHECK(st.nAll == 1);
            CHECK(std::fabs(st.zAll - float(sign) * std::sqrt(2.0f)) < 0.01f);
        }
    }
    {  // Command times that start again: the history starts again, the shot after it has no turn to compare.
        SpreadCheck c;
        c.view(5000, 0, 0);
        c.view(5008, 1, 1);
        c.view(100, 2, 2);
        (void)c.shot(108, seed, 3.0f);
        CHECK(c.stat(SpreadCheck::Step).nAll == 0 && c.stat(SpreadCheck::Radius).nAll == 1);
    }
    {  // The burst sum takes the shot before only within kBurstMs; the lead sum a view at least kLeadMs back.
        SpreadCheck c;
        for (int i = 0; i <= 60; ++i) c.view(1000 + i * 8, float(i) * 0.1f, float(i) * 0.2f);
        (void)c.shot(1488, netgame::shotSpreadSeed(1488, 0), 3.0f);
        CHECK(c.stat(SpreadCheck::Lead).nAll == 1 && c.stat(SpreadCheck::Burst).nAll == 0);
        c.view(1488, 6.1f, 12.2f);
        c.view(1588, 6.2f, 12.4f);
        (void)c.shot(1596, netgame::shotSpreadSeed(1596, 0), 3.0f);
        CHECK(c.stat(SpreadCheck::Burst).nAll == 1);
        c.view(1596, 6.3f, 12.6f);
        c.view(2096, 6.4f, 12.8f);
        (void)c.shot(2104, netgame::shotSpreadSeed(2104, 0), 3.0f);
        CHECK(c.stat(SpreadCheck::Burst).nAll == 1);
    }
}

void honest() {
    // 600 sessions of two minutes each, with every kind of honest view: none is flagged, and no sum comes near the
    // limit of 7.
    std::array<float, SpreadCheck::kTests> widest{};
    int flags = 0, shots = 0, sessions = 0;
    for (int i = 0; i < 600; ++i) {
        Session s;
        s.storms = i % 3 == 0;
        s.feedback = i % 2 ? 0.0f : 0.25f * float(1 + i % 4);
        const Outcome o = run(s, 1000u + uint32_t(i), 120);
        flags += o.flags;
        shots += o.shots;
        ++sessions;
        for (size_t k = 0; k < widest.size(); ++k) widest[k] = std::max(widest[k], o.widest[k]);
    }
    std::cout << "honest: " << sessions << " sessions, " << shots << " shots, " << flags << " flags; widest sums: radius " << widest[0]
              << " step " << widest[1] << " lead " << widest[2] << " burst " << widest[3] << " (limit " << SpreadCheck::kFlagZ << ")\n";
    CHECK(flags == 0);
    CHECK(shots > 200000);
    for (const float w : widest) CHECK(w < 6.0f);
}

void users() {
    struct Case {
        const char* what;
        Session s;
        int within;  // half of the sessions are flagged by this many counted shots
    };
    const auto make = [](Use u, float share, int candidates) {
        Session s;
        s.use = u;
        s.share = share;
        s.candidates = candidates;
        return s;
    };
    const Case cases[] = {
        {"view against the point in the last command", make(Use::Snap, 1.0f, 0), 50},
        {"the same for half of the shots", make(Use::Snap, 0.5f, 0), 180},
        {"view against the next command's point in every command", make(Use::Every, 1.0f, 0), 110},
        {"view held against the point since the shot before", make(Use::Hold, 1.0f, 0), 210},
        {"view eased against the point over 80 ms", make(Use::Ease, 1.0f, 0), 170},
        {"command time picked from 8", make(Use::Pick, 1.0f, 8), 40},
        {"command time picked from 4", make(Use::Pick, 1.0f, 4), 70},
        {"command time picked from 2", make(Use::Pick, 1.0f, 2), 240},
        {"command time picked from 8, the nearest and the farthest point in turn", make(Use::PickEnds, 1.0f, 8), 400},
    };
    for (const Case& c : cases) {
        std::vector<int> at;
        int missed = 0;
        std::array<int, SpreadCheck::kTests> by{};
        for (int i = 0; i < 40; ++i) {
            const Outcome o = run(c.s, 5000u + uint32_t(i), 240);
            if (o.firstFlagShot < 0) {
                ++missed;
                continue;
            }
            at.push_back(o.firstFlagShot);
            ++by[size_t(o.firstFlagTest)];
        }
        std::sort(at.begin(), at.end());
        std::cout << c.what << ": flagged " << at.size() << " of 40, after " << (at.empty() ? -1 : at[at.size() / 2]) << " shots (median), "
                  << (at.empty() ? -1 : at.back()) << " at most; by radius " << by[0] << " step " << by[1] << " lead " << by[2] << " burst " << by[3]
                  << "\n";
        // Four minutes of play each: at most one session in forty gets through them unflagged (the held view is the
        // hardest to tell from a player's own turn).
        CHECK(missed <= 1);
        CHECK(!at.empty() && at[at.size() / 2] <= c.within);
    }
}

} // namespace

int main() {
    point();
    rules();
    honest();
    users();
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "spreadcheck: ok\n";
    return failures ? 1 : 0;
}
