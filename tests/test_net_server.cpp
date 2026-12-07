// Loopback test of the server core (src/net/server.cpp) with the protocol test client (src/net/client.cpp):
// connect, gamestate with configstrings and a baseline, reliable commands both ways, user commands driving a stub
// game, delta snapshots with entities appearing / changing / disappearing, disconnect and timeout.
// Single-threaded on an in-memory network with an injected clock: the server and the clients advance one millisecond at
// a time, so every time limit below is exact and the result does not depend on how loaded the machine is.

#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <utility>
#include <vector>

#include "net/client.h"
#include "net/gameclient.h"
#include "net/netfields.h"
#include "net/server.h"

#include <unistd.h>

using namespace iw2::net;

namespace {

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

void putF(std::vector<uint8_t>& v, int off, float f) { std::memcpy(v.data() + off, &f, 4); }
void putI(std::vector<uint8_t>& v, int off, int32_t i) { std::memcpy(v.data() + off, &i, 4); }

struct StubGame : ServerGame {
    int time = 0;
    float x[8] = {};
    bool active[8] = {};
    std::vector<std::string> commands;
    int begins = 0, disconnects = 0, thinks = 0;

    std::map<int, std::string> configstrings() override {
        return {{0, "\\mapname\\stub\\g_gametype\\dm\\protocol\\118"}, {1, "\\sv_serverid\\77\\sv_pure\\0"}};
    }
    std::map<int, std::vector<uint8_t>> baselines() override {
        std::vector<uint8_t> e(kEntityStateSize, 0);
        putI(e, 4, 5);  // eType
        return {{100, e}};
    }
    bool clientConnect(int, const std::string& userinfo) override {
        return userinfo.find("\\name\\") != std::string::npos;
    }
    void clientBegin(int slot) override {
        active[slot] = true;
        ++begins;
    }
    void clientCommand(int, const std::string& text) override {
        commands.push_back(text);
    }
    void clientThink(int slot, const UserCmd& cmd) override {
        x[slot] += cmd.forwardmove > 0 ? 10.0f : 0.0f;
        ++thinks;
    }
    void clientDisconnect(int slot) override {
        active[slot] = false;
        ++disconnects;
    }
    void runFrame(int ms) override { time += ms; }
    int serverTime() const override { return time; }
    SnapshotView snapshot(int slot) override {
        SnapshotView v;
        v.ps.assign(kPlayerStateSize, 0);
        putI(v.ps, 0, time);
        putF(v.ps, 20, x[slot]);
        putI(v.ps, 204, slot);  // clientNum
        std::vector<uint8_t> e(kEntityStateSize, 0);
        putI(e, 4, 5);
        putF(e, 24, static_cast<float>(time % 1000));  // pos.trBase[0] changes every frame
        v.entities[100] = e;
        if (time < 1500) v.entities[200] = std::vector<uint8_t>(kEntityStateSize, 0);  // disappears later
        std::vector<uint8_t> c(kClientStateSize, 0);
        putI(c, 4, 1);  // team
        v.clients[slot] = c;
        return v;
    }
};

} // namespace

// docs/spec/net.md section 10 "Commands on a bursty path": a client sends a command every 8 ms (command time = real
// time - 60); the path holds everything for darkMs out of every periodMs until `evenFromMs`, then it is even. The
// server reads its socket every 5 ms and runs a game frame every 50 ms. Per frame: how far the last command run
// moved on (what the other clients see the player move).
struct PlayoutRun {
    int minStep = 1 << 30, maxStep = 0; // per frame, from fromMs on
    int held = 0, maxHold = 0;          // frames with a hold; the largest hold
    bool holdingAtEnd = false;
    size_t waitingAtEnd = 0;
    int ran = 0, sent = 0;
};
PlayoutRun runPlayout(bool playout, int periodMs, int darkMs, int fromMs, int toMs, int evenFromMs = 1 << 30, int maxHoldMs = -1) {
    PlayoutRun r;
    CommandPlayout p;
    if (maxHoldMs >= 0) p.maxHoldMs = maxHoldMs;
    std::vector<std::pair<int, int>> path; // (arrival, command time), in order
    for (int t = 0; t < toMs; t += 8) {
        int at = t + 2;
        if (periodMs > 0 && t < evenFromMs && at % periodMs < darkMs) at = at - at % periodMs + darkMs;
        path.emplace_back(at, t - 60);
    }
    r.sent = int(path.size());
    size_t next = 0;
    int lastRun = -61, lastAtFrame = -61;
    auto think = [&](const UserCmd& c) {
        CHECK(c.serverTime > lastRun); // in order, each once
        lastRun = c.serverTime;
        ++r.ran;
    };
    for (int now = 0; now < toMs; now += 5) {
        size_t end = next;
        while (end < path.size() && path[end].first <= now) ++end;
        for (; next < end; ++next) { // one packet per command, read in order
            UserCmd c;
            c.serverTime = path[next].second;
            if (playout) p.packet(now, c.serverTime);
            std::vector<UserCmd> first;
            if (!playout || !p.accept(c, now, first)) think(c);
            CHECK(first.empty()); // no action, nothing let go
        }
        if (now % 50 == 0) {
            if (playout)
                for (const UserCmd& c : p.due(now)) think(c);
            if (now >= fromMs) {
                r.minStep = std::min(r.minStep, lastRun - lastAtFrame);
                r.maxStep = std::max(r.maxStep, lastRun - lastAtFrame);
                if (p.holdMs() > 0) ++r.held;
                r.maxHold = std::max(r.maxHold, p.holdMs());
            }
            lastAtFrame = lastRun;
        }
    }
    r.holdingAtEnd = p.holding();
    r.waitingAtEnd = p.waiting();
    for (const UserCmd& c : p.flush()) think(c);
    return r;
}

// The same through scan storms (docs/spec/net.md section 10 "Commands on a bursty path", the late stretches told apart
// by order): every 6 s a storm of 17 dark stretches of 100..158 ms with 17..40 ms open between them. Counted from
// fromMs on: the frames in which the player got nothing or less than a fifth of a frame's commands, those in which he
// got more than two frames' worth at once, and the frames with a hold.
// tapMs > 0: the player also fires, one command with the attack button every tapMs (docs/spec/net.md section 10
// "Commands on a bursty path", actions are not held); actionTailMs as CommandPlayout's. Counted then too: the commands
// with the button that had to wait, the times an action let waiting commands go and how many of them at most, and the
// frames outside the storms (from 300 ms after one to the next) that did not get 30 to 70 ms of commands.
struct StormPlayout {
    int frames = 0, starved = 0, bursts = 0, held = 0, maxHold = 0, ran = 0, sent = 0;
    bool holdingAtEnd = false;
    int fired = 0, firedHeld = 0, releases = 0, maxReleased = 0, unevenOutside = 0;
    bool inOrder = true;
};
StormPlayout runPlayoutStorm(int stretchGapMs, int toMs, int lastStormMs, int tapMs = 0, int actionTailMs = CommandPlayout::kActionTailMs) {
    StormPlayout r;
    CommandPlayout p;
    p.window.stretchGapMs = stretchGapMs;
    p.actionTailMs = actionTailMs;
    std::vector<std::pair<int, int>> storms; // [first dark ms, end of the last dark stretch)
    std::vector<std::pair<int, int>> dark;
    uint32_t seed = 7;
    auto rnd = [&](int a, int b) { seed = seed * 1664525u + 1013904223u; return a + int((seed >> 8) % uint32_t(b - a + 1)); };
    for (int t = 3000; t <= lastStormMs; t += 6000) {
        int x = t;
        for (int i = 0; i < 17; ++i) {
            const int d = rnd(100, 158);
            dark.push_back({x, x + d});
            x += d + rnd(17, 40);
        }
        storms.push_back({t, dark.back().second});
    }
    std::vector<std::pair<int, int>> path; // (arrival, command time), in order
    for (int t = 0; t < toMs; t += 8) {
        int at = t + 2;
        for (const auto& d : dark)
            if (at >= d.first && at < d.second) at = d.second;
        path.emplace_back(at, t - 60);
    }
    r.sent = int(path.size());
    size_t next = 0;
    int lastRun = -61, lastAtFrame = -61, nextTap = 2600;
    auto think = [&](const UserCmd& c) {
        r.inOrder = r.inOrder && c.serverTime > lastRun; // each once, none before an earlier one
        lastRun = c.serverTime;
        ++r.ran;
    };
    std::vector<UserCmd> first;
    for (int now = 0; now < toMs; now += 5) {
        for (; next < path.size() && path[next].first <= now; ++next) {
            UserCmd c;
            c.serverTime = path[next].second;
            if (tapMs > 0 && c.serverTime + 60 >= nextTap) c.buttons = 1, nextTap += tapMs;
            p.packet(now, c.serverTime);
            const bool waits = p.accept(c, now, first);
            if (!first.empty()) ++r.releases, r.maxReleased = std::max(r.maxReleased, int(first.size()));
            for (const UserCmd& w : first) think(w);
            if (c.buttons) ++r.fired, r.firedHeld += waits;
            if (!waits) think(c);
        }
        if (now % 50 == 0) {
            for (const UserCmd& c : p.due(now)) think(c);
            if (now >= 2500) {
                ++r.frames;
                if (lastRun - lastAtFrame < 10) ++r.starved;
                if (lastRun - lastAtFrame > 100) ++r.bursts;
                if (p.holdMs() > 0) ++r.held;
                r.maxHold = std::max(r.maxHold, p.holdMs());
                bool outside = true;
                for (const auto& st : storms) outside = outside && (now < st.first || now >= st.second + 300);
                if (outside && (lastRun - lastAtFrame < 30 || lastRun - lastAtFrame > 70)) ++r.unevenOutside;
            }
            lastAtFrame = lastRun;
        }
    }
    r.holdingAtEnd = p.holding();
    for (const UserCmd& c : p.flush()) think(c);
    return r;
}

void playoutActionTests();

void playoutTests() {
    // Scan storms: counted only 200 ms apart (stretchGapMs out of reach) a storm is one late stretch and nothing is
    // held, so the player gets nothing in some frames and the backlog in the next; told apart by order, the third
    // dark stretch of a storm starts the hold and far fewer frames starve or run a backlog. After the last storm the
    // hold runs down.
    {
        const StormPlayout apart = runPlayoutStorm(1 << 30, 30000, 30000);
        const StormPlayout order = runPlayoutStorm(50, 30000, 30000);
        std::printf("commands through scan storms: %d frames; 200 ms apart: %d starved, %d backlogs, %d held; by order: %d starved, %d backlogs, %d held (hold up to %d ms)\n",
                    apart.frames, apart.starved, apart.bursts, apart.held, order.starved, order.bursts, order.held, order.maxHold);
        CHECK(apart.ran == apart.sent && order.ran == order.sent);
        CHECK(apart.held == 0 && apart.starved >= 20 && apart.bursts >= 20);
        CHECK(order.held > 100 && order.maxHold > 60 && order.maxHold <= 100);
        CHECK(order.starved * 2 < apart.starved && order.bursts * 2 < apart.bursts);
        const StormPlayout after = runPlayoutStorm(50, 16000, 9000);
        CHECK(!after.holdingAtEnd && after.ran == after.sent);
    }
    // An even path: the commands never wait, with the playout or without.
    const PlayoutRun even = runPlayout(true, 0, 0, 1000, 8000);
    CHECK(even.held == 0 && !even.holdingAtEnd && even.ran == even.sent);
    CHECK(even.minStep >= 40 && even.maxStep <= 60);
    // 85 ms dark out of every 500 ms: on arrival the player gets nothing in one frame and the backlog in the next;
    // with the playout every frame moves him by a frame's worth, at the price of a hold of about the dark stretch.
    const PlayoutRun plain = runPlayout(false, 500, 85, 4000, 16000);
    const PlayoutRun ours = runPlayout(true, 500, 85, 4000, 16000);
    std::printf("commands through 85 ms spikes: per frame %d..%d ms on arrival, %d..%d ms with the playout (hold up to %d ms)\n",
                plain.minStep, plain.maxStep, ours.minStep, ours.maxStep, ours.maxHold);
    CHECK(plain.minStep <= 16 && plain.maxStep >= 100);
    CHECK(ours.minStep >= 40 && ours.maxStep <= 60);
    CHECK(ours.maxHold >= 60 && ours.maxHold <= 100);
    CHECK(ours.ran == ours.sent && plain.ran == plain.sent);
    // 220 ms dark out of every 520 ms: with a hold limit of 250 ms the same, the hold near the dark stretch. The default
    // limit (100 ms: the others see the player's movement that much later) smooths only part of it, never holding more.
    const PlayoutRun radio = runPlayout(true, 520, 220, 5000, 16000, 1 << 30, 250);
    CHECK(radio.minStep >= 40 && radio.maxStep <= 60 && radio.maxHold <= 250);
    const PlayoutRun radioDefault = runPlayout(true, 520, 220, 5000, 16000);
    std::printf("commands through 220 ms dark stretches with the default limit: per frame %d..%d ms, hold up to %d ms\n",
                radioDefault.minStep, radioDefault.maxStep, radioDefault.maxHold);
    CHECK(radioDefault.maxHold <= 100 && radioDefault.ran == radioDefault.sent);
    // The path gets even again: the hold runs down (a tenth of real time: the player a tenth faster, never at once)
    // and the commands run on arrival again.
    const PlayoutRun back = runPlayout(true, 500, 85, 8000, 16000, 8000);
    CHECK(!back.holdingAtEnd && back.waitingAtEnd == 0 && back.ran == back.sent);
    CHECK(back.minStep >= 40 && back.maxStep <= 66);
    // The client's clock sliding (its command times fall behind the real time by 60 ms over 2 s, as after the first
    // snapshot of a level): not a bursty path.
    {
        CommandPlayout p;
        bool held = false;
        for (int now = 0; now < 6000; now += 5) {
            if (now % 15 == 0) p.packet(now, now - 60 - (now > 2000 ? std::min((now - 2000) * 60 / 2000, 60) : 0));
            if (now % 50 == 0) {
                (void)p.due(now);
                held = held || p.holding();
            }
        }
        CHECK(!held);
    }
    // Long frames of the client itself (300 ms without a packet, twice within the window; each packet's newest command
    // carries the client's time of the moment it was sent): the packets are not late, so this is no bursty path and
    // nothing is held.
    {
        CommandPlayout p;
        bool held = false;
        for (int now = 0; now < 6000; now += 5) {
            const bool stalled = (now >= 2000 && now < 2300) || (now >= 2900 && now < 3200);
            if (now % 10 == 0 && !stalled) p.packet(now, now - 60);
            if (now % 50 == 0) {
                (void)p.due(now);
                held = held || p.holding();
            }
        }
        CHECK(!held);
    }
    // A stall of the server's own process inside the wait of a poll (twice within the window, 900 ms apart; the client
    // and its path are even): the packets that came during the stall are read when it ends. Dated by the poll's time
    // (before its wait) they look 0 to 70 ms early, so the ones after them look late against that and the path looked
    // bursty (seen as holds of the clients' commands under a busy server host); dated by their arrival (packetArrivalMs)
    // nothing is held. The poll after the stall reads after a pause of over 30 ms and is left out, as in Server::poll.
    for (const bool byArrival : {true, false}) {
        CommandPlayout p;
        bool held = false;
        int64_t lastPoll = -5, nextPacket = 0;
        for (int64_t now = 0; now < 6000; now += 5) {
            const bool stall = now == 2000 || now == 2900;
            const int64_t readAt = stall ? now + 70 : now; // the wait began at `now`; the stall ends at readAt
            const bool leftOut = now - lastPoll > 30;      // kLateReadMs
            for (; nextPacket <= readAt; nextPacket += 10) {
                const int64_t ageUs = (readAt - nextPacket) * 1000;
                const int64_t dated = byArrival ? packetArrivalMs(now, (readAt - now) * 1000, ageUs) : now;
                if (!leftOut) p.packet(dated, int(nextPacket - 60));
            }
            lastPoll = now;
            if (stall) now += 70;
            if (now % 50 == 0) {
                (void)p.due(now);
                held = held || p.holding();
            }
        }
        std::printf("server stalls inside the wait, packets dated by %s: %s\n", byArrival ? "arrival" : "the poll's time", held ? "held" : "not held");
        CHECK(held == !byArrival);
    }
    CHECK(packetArrivalMs(1000, 30000, 50000) == 1000 && packetArrivalMs(1000, 30000, 10000) == 1020 && packetArrivalMs(1000, 4000, 0) == 1004);
    // A queue that only grows (commands far in the future) is cut at maxQueue.
    {
        CommandPlayout p;
        for (int i = 0; i < 4; ++i) p.packet(i * 300, i * 300 - (i % 2 ? 200 : 0)); // two late stretches: bursty
        CHECK(!p.holding() && p.due(900).empty()); // the window is looked at once per frame
        CHECK(p.holding());
        UserCmd c;
        for (int i = 0; i < 600; ++i) {
            c.serverTime = 100000 + i;
            p.push(c);
        }
        CHECK(p.due(950).size() == 600 - p.maxQueue);
        CHECK(p.flush().size() == p.maxQueue && p.waiting() == 0);
    }
    playoutActionTests();
}

// docs/spec/net.md section 10 "Commands on a bursty path", actions are not held. A client sends a command every 8 ms
// (command time = real time - 60) through a path that holds everything back until openAt(send time); the server reads
// its socket every 5 ms, looks at the hold at every read (as with snapshots between the game frames) and runs a game
// frame every 50 ms. Kept: per command when its packet was read and when it ran, the hold after every read, how many
// waiting commands an action let go at a read, and per game frame how far the last command run moved on.
struct ActionRun {
    struct Cmd {
        int time = 0, buttons = 0, read = -1, ran = -1;
    };
    std::vector<Cmd> cmds;
    std::vector<int> hold, released; // index: real time / 5
    std::vector<int> advance;        // index: real time / 50
    bool inOrder = true;
    // The command sent at this real time (a multiple of 8).
    const Cmd& sentAt(int ms) const { return cmds[size_t(ms / 8)]; }
    // The largest wait between the read and the run of the commands sent in [fromMs, toMs).
    int maxWait(int fromMs, int toMs) const {
        int w = 0;
        for (int t = (fromMs + 7) / 8 * 8; t < toMs; t += 8) w = std::max(w, sentAt(t).ran - sentAt(t).read);
        return w;
    }
};
template <class OpenAt, class Buttons>
ActionRun runActions(int toMs, OpenAt openAt, Buttons buttons, int actionTailMs = CommandPlayout::kActionTailMs) {
    ActionRun r;
    CommandPlayout p;
    p.actionTailMs = actionTailMs;
    std::vector<int> arrival;
    for (int t = 0; t < toMs; t += 8) {
        ActionRun::Cmd c;
        c.time = t - 60, c.buttons = buttons(t);
        r.cmds.push_back(c);
        arrival.push_back(std::max(t + 2, int(openAt(t + 2))));
    }
    size_t next = 0;
    int lastRun = -61, lastAtFrame = -61;
    std::vector<UserCmd> first;
    for (int now = 0; now < toMs; now += 5) {
        auto think = [&](const UserCmd& u) {
            ActionRun::Cmd& c = r.cmds[size_t((u.serverTime + 60) / 8)];
            r.inOrder = r.inOrder && u.serverTime > lastRun && c.ran < 0; // each once, none before an earlier one
            c.ran = now;
            lastRun = u.serverTime;
        };
        int released = 0;
        for (; next < r.cmds.size() && arrival[next] <= now; ++next) { // one packet per command, read in order
            UserCmd u;
            u.serverTime = r.cmds[next].time, u.buttons = r.cmds[next].buttons;
            r.cmds[next].read = now;
            p.packet(now, u.serverTime);
            const bool waits = p.accept(u, now, first);
            released += int(first.size());
            for (const UserCmd& w : first) think(w);
            if (!waits) think(u);
        }
        for (const UserCmd& u : p.due(now)) think(u);
        r.hold.push_back(p.holdMs());
        r.released.push_back(released);
        if (now % 50 == 0) {
            r.advance.push_back(lastRun - lastAtFrame);
            lastAtFrame = lastRun;
        }
    }
    return r;
}

void playoutActionTests() {
    // What an action is: one of the six buttons down, the command after it (the release), another weapon.
    {
        const UserCmd none;
        CHECK(!CommandPlayout::isAction(none, none));
        for (const int32_t bit : {0x1, 0x4, 0x8, 0x20, 0x10000, 0x20000}) { // attack, melee, use, use / reload, frag, smoke
            UserCmd down;
            down.buttons = bit | 0x1400; // with the sights up, in a jump
            CHECK(CommandPlayout::isAction(down, none) && CommandPlayout::isAction(down, down) && CommandPlayout::isAction(none, down));
        }
        for (const int32_t bit : {0x2, 0x10, 0x40, 0x80, 0x100, 0x200, 0x400, 0x1000, 0x2000, 0x4000, 0x8000}) { // reload, lean, stance, jump, sights ...
            UserCmd down;
            down.buttons = bit;
            CHECK(!CommandPlayout::isAction(down, none) && !CommandPlayout::isAction(down, down) && !CommandPlayout::isAction(none, down));
        }
        UserCmd rifle, pistol;
        rifle.weapon = 3, pistol.weapon = 5;
        CHECK(CommandPlayout::isAction(pistol, rifle) && !CommandPlayout::isAction(rifle, rifle));
        UserCmd moved = rifle; // the walk, the view and the byte after the weapon are no action
        moved.serverTime = 50, moved.forwardmove = 127, moved.rightmove = -127, moved.angles[0] = 300, moved.angles[1] = 9000, moved.offhand = 9;
        CHECK(!CommandPlayout::isAction(moved, rifle));
    }
    const auto spikes = [](int at) { return at % 500 < 85 ? at - at % 500 + 85 : at; }; // 85 ms dark out of every 500 ms
    const auto tapAt = [](int tap) { return [tap](int t) { return t == tap ? 1 : 0; }; };
    const auto ceil5 = [](int ms) { return (ms + 4) / 5 * 5; };
    // A shot under a full hold. The commands before it were waiting about 85 ms; the shot's command is read at 6405.
    {
        const ActionRun r = runActions(9000, spikes, tapAt(6400));
        CHECK(r.inOrder);
        CHECK(r.hold[6400 / 5] >= 60 && r.maxWait(6100, 6300) >= 60); // held like every command before
        const ActionRun::Cmd& shot = r.sentAt(6400);
        // The flush and the order: the waiting commands run at that read, the shot behind them (inOrder), nothing waits.
        CHECK(shot.read == 6405 && shot.ran == 6405);
        CHECK(r.released[6405 / 5] >= 5);
        for (int t = 0; t < 6400; t += 8) CHECK(r.sentAt(t).ran >= 0 && r.sentAt(t).ran <= 6405);
        CHECK(r.hold[6405 / 5] == 0);
        // The tail: the release (read at 6410) is the last action, so until 6710 every command runs when it is read,
        // also the ones the dark stretch from 6500 held back until 6585, although the path is as bursty as before.
        CHECK(r.sentAt(6408).ran == r.sentAt(6408).read);
        CHECK(r.maxWait(6400, 6700) == 0);
        CHECK(r.sentAt(6504).read == 6585 && r.sentAt(6504).ran == 6585);
        for (int now = 6405; now < 6710; now += 5) CHECK(r.hold[size_t(now / 5)] == 0 && (now == 6405 || r.released[size_t(now / 5)] == 0));
        // The return: after the tail the hold comes back for the stretch that came late after the shot, from 0, by
        // at most half of the real time (3 ms per read of 5 ms), and is back at its size 200 ms later ...
        CHECK(r.hold[6710 / 5] <= 3);
        for (int now = 6710; now < 7000; now += 5) CHECK(r.hold[size_t(now / 5)] >= r.hold[size_t(now / 5) - 1] && r.hold[size_t(now / 5)] - r.hold[size_t(now / 5) - 1] <= 3);
        CHECK(r.hold[6950 / 5] >= 60 && r.hold[6950 / 5] <= 100);
        // ... while the player keeps moving: at half his pace at the least, never more than a frame's worth.
        for (int f = 6750 / 50; f <= 7000 / 50; ++f) CHECK(r.advance[size_t(f)] >= 20 && r.advance[size_t(f)] <= 60);
        // Then he is held as before the shot: every frame a frame's worth, through the dark stretches as well.
        CHECK(r.maxWait(7200, 8900) >= 60);
        for (int f = 7300 / 50; f < 8900 / 50; ++f) CHECK(r.advance[size_t(f)] >= 40 && r.advance[size_t(f)] <= 60);
        std::printf("a shot under a hold of %d ms: %d waiting commands ran before it at its read; hold 0 for the tail, back at %d ms 240 ms after it\n",
                    r.hold[6400 / 5], r.released[6405 / 5], r.hold[6950 / 5]);
    }
    // The same press with the rule off (actionTailMs < 0, IW2_CMD_ACTION=-1): it waits like the commands around it.
    {
        const ActionRun r = runActions(9000, spikes, tapAt(6400), -1);
        CHECK(r.inOrder && r.sentAt(6400).ran - r.sentAt(6400).read >= 60 && r.released[6405 / 5] == 0);
    }
    // Shots in a row 250 ms apart are one release: the hold does not come back between them (each is inside the tail
    // of the one before), so only the first lets waiting commands go; 300 ms after the last one it may.
    {
        const ActionRun r = runActions(9000, spikes, [](int t) { return t == 6400 || t == 6648 || t == 6896 || t == 7144 ? 1 : 0; });
        CHECK(r.inOrder && r.released[6405 / 5] >= 5);
        for (int now = 6410; now < 7450; now += 5) CHECK(r.hold[size_t(now / 5)] == 0 && r.released[size_t(now / 5)] == 0);
        CHECK(r.maxWait(6400, 7440) == 0);
        CHECK(r.hold[7700 / 5] >= 60);
    }
    // A tail of 0: only the commands with the action run at once; the next movement command may wait again.
    {
        const ActionRun r = runActions(9000, spikes, tapAt(6480), 0);
        CHECK(r.inOrder && r.sentAt(6480).ran == r.sentAt(6480).read && r.sentAt(6488).ran == r.sentAt(6488).read);
        CHECK(r.hold[6700 / 5] >= 60); // back for the stretch from 6500, without the wait of the tail
    }
    // The path gets even at 8000. Without a shot the hold stays for as long as the window remembers the dark stretches
    // and then runs down; a shot at 8100 ends it at once and for good: no packet comes late after it, so nothing comes
    // back that the next shot would have to let go (the player would slow down and step forward with every shot).
    {
        const auto until8000 = [&](int at) { return at < 8000 ? spikes(at) : at; };
        const ActionRun quiet = runActions(12000, until8000, [](int) { return 0; });
        CHECK(quiet.hold[8400 / 5] >= 60 && quiet.hold[9000 / 5] >= 20 && quiet.hold[11900 / 5] == 0);
        const ActionRun r = runActions(12000, until8000, [](int t) { return t == 8104 || t == 8504 || t == 9304 ? 1 : 0; });
        CHECK(r.inOrder && r.released[ceil5(8106) / 5] >= 5);
        for (int now = ceil5(8106); now < 12000; now += 5) CHECK(r.hold[size_t(now / 5)] == 0 && (now == ceil5(8106) || r.released[size_t(now / 5)] == 0));
        CHECK(r.maxWait(8104, 11990) == 0);
        for (int f = 8200 / 50; f < 12000 / 50; ++f) CHECK(r.advance[size_t(f)] >= 40 && r.advance[size_t(f)] <= 60);
    }
    // Scan storms with a shot every 400 ms (the walking player fires a self-loading rifle): no shot waits, every command
    // runs once and in order, and outside the storms he moves as evenly as without the hold. With the rule off most
    // shots of the storms and of the seconds after them wait.
    {
        const StormPlayout quiet = runPlayoutStorm(50, 30000, 30000);
        const StormPlayout fire = runPlayoutStorm(50, 30000, 30000, 400);
        const StormPlayout before = runPlayoutStorm(50, 30000, 30000, 400, -1);
        const StormPlayout plain = runPlayoutStorm(1 << 30, 30000, 30000);
        std::printf("scan storms, a shot every 400 ms: %d shots; rule off: %d held, %d starved frames, %d backlogs; rule on: %d held, %d releases "
                    "(%d commands at most), %d starved, %d backlogs, %d uneven frames outside the storms (%d without shots, %d without the hold)\n",
                    fire.fired, before.firedHeld, before.starved, before.bursts, fire.firedHeld, fire.releases, fire.maxReleased, fire.starved,
                    fire.bursts, fire.unevenOutside, quiet.unevenOutside, plain.unevenOutside);
        CHECK(fire.fired >= 60 && fire.firedHeld == 0 && fire.inOrder && fire.ran == fire.sent);
        CHECK(before.firedHeld * 2 > before.fired && before.inOrder && before.ran == before.sent);
        CHECK(before.starved == quiet.starved && before.bursts == quiet.bursts && before.held == quiet.held); // the shots change nothing then
        CHECK(fire.releases > 0 && fire.unevenOutside <= plain.unevenOutside + 2);
        // The price: while he fires that fast he moves as the path delivers, as without the hold.
        CHECK(fire.starved <= plain.starved && fire.bursts <= plain.bursts);
        // A bolt rifle's pace (a shot every 1300 ms) leaves the hold most of its work between the shots.
        const StormPlayout bolt = runPlayoutStorm(50, 30000, 30000, 1300);
        std::printf("scan storms, a shot every 1300 ms: %d shots, %d held, %d releases, %d starved, %d backlogs, %d frames with a hold\n", bolt.fired,
                    bolt.firedHeld, bolt.releases, bolt.starved, bolt.bursts, bolt.held);
        CHECK(bolt.firedHeld == 0 && bolt.inOrder && bolt.ran == bolt.sent);
        CHECK(bolt.held * 2 > quiet.held && bolt.starved * 2 < plain.starved + quiet.starved);
        // Shots 250 ms apart: with the tail of 300 ms the hold stays off between them; without a tail it comes back
        // and is let go again more than twice as often.
        const StormPlayout fast = runPlayoutStorm(50, 30000, 30000, 250), fastNoTail = runPlayoutStorm(50, 30000, 30000, 250, 0);
        std::printf("scan storms, a shot every 250 ms: %d releases with the tail, %d without\n", fast.releases, fastNoTail.releases);
        CHECK(fast.firedHeld == 0 && fastNoTail.firedHeld == 0 && fast.releases * 2 < fastNoTail.releases);
        // What the tail's length does (the table of docs/spec/net.md): per pace of fire and tail, the frames without
        // commands and the times an action let waiting commands go. Whatever the tail, no shot waits.
        for (const int tap : {250, 400, 700, 1300}) {
            std::printf("scan storms, a shot every %4d ms, tail: starved frames / releases:", tap);
            for (const int tail : {0, 100, 200, 300, 500, 1000}) {
                const StormPlayout t = runPlayoutStorm(50, 30000, 30000, tap, tail);
                std::printf(" %d: %d / %d%s", tail, t.starved, t.releases, tail == 1000 ? "\n" : ",");
                CHECK(t.firedHeld == 0 && t.inOrder && t.ran == t.sent && t.starved <= plain.starved && t.starved >= quiet.starved);
            }
        }
    }
}

// The same through the server itself (Server::parseMove and its hold): a network client whose datagrams to the server
// pass a path of the in-memory network that keeps them back for 85 ms out of every 500 ms and can lose one. The game
// notes every command it is given with the time.
struct HeldPath {
    UdpSocket front, back; // the client talks to front, back to the server
    NetAddress server, client;
    bool haveClient = false;
    bool loseNext = false; // the next datagram towards the server is lost
    std::vector<std::pair<int64_t, std::vector<uint8_t>>> up; // towards the server: when the path lets it through
    static int64_t opensAt(int64_t ms) { return ms % 500 < 85 ? ms - ms % 500 + 85 : ms; }
    void pump(int64_t now) {
        static uint8_t buf[0x10000];
        NetAddress from;
        for (int n; (n = front.receive(buf, sizeof buf, from, 0)) > 0;) {
            client = from, haveClient = true;
            if (std::exchange(loseNext, false)) continue;
            up.emplace_back(opensAt(now), std::vector<uint8_t>(buf, buf + n));
        }
        size_t k = 0;
        for (; k < up.size() && up[k].first <= now; ++k) back.sendTo(server, up[k].second.data(), int(up[k].second.size()));
        up.erase(up.begin(), up.begin() + std::ptrdiff_t(k));
        for (int n; (n = back.receive(buf, sizeof buf, from, 0)) > 0;)
            if (haveClient) front.sendTo(client, buf, n);
    }
};
struct ThinkGame : StubGame {
    struct Think {
        int time, buttons;
        int64_t at;
    };
    const int64_t* now = nullptr;
    std::vector<Think> log;
    void clientThink(int slot, const UserCmd& cmd) override {
        StubGame::clientThink(slot, cmd);
        log.push_back({cmd.serverTime, cmd.buttons, *now});
    }
};

void playoutServerTest() {
    for (const bool rule : {true, false}) {
        MemoryUdp network;
        ThinkGame game;
        Server server(game, 11);
        server.maxClients = 4;
        server.serverId = 77;
        if (!rule) server.commandActionTailMs = -1; // IW2_CMD_ACTION=-1
        if (!server.open(0)) return;
        HeldPath path;
        CHECK(path.front.open(0x7f000001, 0) && path.back.open(0x7f000001, 0));
        NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), path.server, 28960);
        NetAddress addr;
        NetAddress::parse("127.0.0.1:" + std::to_string(path.front.localPort()), addr, 28960);
        GameClient client;
        client.name = "walker";
        int64_t now = 10000;
        game.now = &now;
        CHECK(client.connect(addr, now));
        // The client sends a command every 8 ms (command time = real time - 60); the attack button is down in the
        // commands sent at the times of `shots`, and the datagram sent at a time of `lost` does not arrive.
        const std::vector<int64_t> shots = {16400, 18400}, lost = {18392};
        int sent = 0;
        auto run = [&](int64_t until) {
            while (now < until) {
                ++now;
                client.poll(now, 0);
                if (client.state() >= ClientState::Primed && now % 8 == 0) {
                    UserCmd u;
                    u.serverTime = int(now) - 60;
                    u.forwardmove = 127;
                    u.buttons = std::count(shots.begin(), shots.end(), now) ? 1 : 0;
                    path.loseNext = std::count(lost.begin(), lost.end(), now) != 0;
                    client.sendCommand(u, now);
                    ++sent;
                }
                path.pump(now);
                server.poll(now, 0);
                path.pump(now);
            }
        };
        const CommandPlayout& playout = server.client(0).playout;
        // When the game was given the command sent at that time (-1: not yet).
        auto ranAt = [&](int64_t sentMs) {
            for (const auto& t : game.log)
                if (t.time == int(sentMs) - 60) return t.at;
            return int64_t(-1);
        };
        auto inOrder = [&] {
            for (size_t i = 1; i < game.log.size(); ++i)
                if (game.log[i].time <= game.log[i - 1].time) return false;
            return true;
        };
        run(16399);
        CHECK(client.state() == ClientState::Active);
        // Walking through the dark stretches: held by about their length.
        CHECK(playout.holdMs() >= 60 && playout.waiting() >= 5);
        CHECK(ranAt(16200) - 16200 >= 60);
        const size_t waiting = playout.waiting();
        run(16400); // the shot's packet is read
        if (rule) {
            // The waiting commands ran in that read, in order, the shot last; nothing waits and the hold is off.
            CHECK(game.log.size() == size_t(sent) && inOrder());
            CHECK(game.log.back().time == 16340 && game.log.back().buttons == 1 && game.log.back().at == 16400);
            for (size_t i = 0; i <= waiting; ++i) CHECK(game.log[game.log.size() - 1 - i].at == 16400);
            CHECK(playout.waiting() == 0 && playout.holdMs() == 0);
            // The tail: every command runs when its packet is read, the ones of the dark stretch from 16500 at 16585.
            run(16700);
            for (int64_t t = 16408; t <= 16696; t += 8) CHECK(ranAt(t) == HeldPath::opensAt(t));
            CHECK(ranAt(16504) == 16585 && playout.holdMs() == 0);
            // The return of the hold, for that stretch: from nothing, at most half of the real time.
            run(16712);
            CHECK(playout.holdMs() <= 4);
            run(16960);
            CHECK(playout.holdMs() >= 60 && playout.holdMs() <= 100);
            run(18399);
            CHECK(ranAt(18200) - 18200 >= 60 && playout.waiting() >= 5);
            // A packet with two new commands (the one before it was lost): the movement command, then the shot, both
            // behind the waiting ones in that read.
            run(18400);
            CHECK(game.log.size() == size_t(sent) && inOrder() && playout.waiting() == 0);
            CHECK(ranAt(18392) == 18400 && game.log.back().time == 18340 && game.log.back().at == 18400);
        } else {
            // The rule off: the shot waits behind the others for the hold.
            CHECK(game.log.back().time != 16340 && playout.waiting() == waiting + 1);
            run(16600);
            CHECK(inOrder() && ranAt(16400) - 16400 >= 60);
        }
        run(19090); // (the path is open: nothing on its way)
        CHECK(path.up.empty() && inOrder() && game.log.size() + playout.waiting() == size_t(sent));
        std::printf("server, a shot of a held client with the rule %s: its command ran %lld ms after its packet was read\n", rule ? "on" : "off",
                    static_cast<long long>(ranAt(16400) - 16400));
        client.disconnect();
    }
}

// docs/spec/net.md section 10 "Snapshot rate": a server that offers 60 snapshots a second cuts the 50 ms frame into
// three steps. A client that asks for 60 gets a snapshot at every step, stamped with the frame's time plus the step;
// one that asks for 20 gets one per frame as before; the game is asked for the places of every step once; a client
// the game takes out of the steps (a killcam) falls back to one per frame without a time that goes back.
struct RateGame : StubGame {
    std::vector<int> prepared;           // snapshot times prepareSubFrame was called for
    std::map<int, std::vector<int>> at;  // per slot: the times snapshotAt built
    int perFrame = 0;                    // snapshots built through snapshot() directly
    bool allowSlot0 = true;
    void prepareSubFrame(int subMs) override { prepared.push_back(time + subMs); }
    SnapshotView snapshotAt(int slot, int subMs) override {
        at[slot].push_back(time + subMs);
        SnapshotView v = StubGame::snapshot(slot);
        v.serverTime = time + subMs;
        return v;
    }
    SnapshotView snapshot(int slot) override {
        ++perFrame;
        return StubGame::snapshot(slot);
    }
    bool subFrameAllowed(int slot) override { return slot != 0 || allowSlot0; }
};

void snapshotRateTest() {
    MemoryUdp network;
    RateGame game;
    Server server(game, 9);
    server.maxClients = 4;
    server.serverId = 77;
    server.snapshotHz = 60;
    if (!server.open(0)) return;
    NetAddress addr;
    NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), addr, 28960);
    GameClient fast, slow;
    fast.name = "fast", slow.name = "slow";
    fast.snaps = 60, slow.snaps = 20;
    int64_t now = 7000;
    CHECK(fast.connect(addr, now));
    std::vector<int> fastTimes, slowTimes;
    auto run = [&](int ms) {
        for (int i = 0; i < ms; ++i) {
            ++now;
            for (GameClient* c : {&fast, &slow}) {
                if (c->state() == ClientState::Disconnected) continue;
                c->poll(now, 0);
                if (c->state() >= ClientState::Primed && now % 8 == 0) {
                    UserCmd u;
                    u.serverTime = c->commandTime(now);
                    c->sendCommand(u, now);
                }
            }
            server.poll(now, 0);
            if (const ClientSnapshot* s = fast.latest(); s && (fastTimes.empty() || fastTimes.back() != s->serverTime)) fastTimes.push_back(s->serverTime);
            if (const ClientSnapshot* s = slow.latest(); s && (slowTimes.empty() || slowTimes.back() != s->serverTime)) slowTimes.push_back(s->serverTime);
        }
    };
    run(400);
    CHECK(fast.state() == ClientState::Active);
    CHECK(slow.connect(addr, now));
    run(400);
    CHECK(slow.state() == ClientState::Active);
    fastTimes.clear(), slowTimes.clear(), game.prepared.clear(), game.at.clear();
    run(2000);
    // The client that asked for 60: every step, 16 or 17 ms apart, on the frame's grid.
    CHECK(fastTimes.size() >= 118 && fastTimes.size() <= 121);
    bool grid = true, spacing = true;
    for (size_t i = 0; i < fastTimes.size(); ++i) {
        const int sub = fastTimes[i] % 50;
        grid = grid && (sub == 0 || sub == 16 || sub == 33);
        if (i) spacing = spacing && (fastTimes[i] - fastTimes[i - 1] == 16 || fastTimes[i] - fastTimes[i - 1] == 17);
    }
    CHECK(grid && spacing);
    // The one that asked for 20: one per frame, built without a step.
    CHECK(slowTimes.size() >= 39 && slowTimes.size() <= 41);
    bool frames = true;
    for (size_t i = 0; i < slowTimes.size(); ++i) frames = frames && slowTimes[i] % 50 == 0 && (!i || slowTimes[i] - slowTimes[i - 1] == 50);
    CHECK(frames);
    CHECK(game.at.count(1) == 0 && game.perFrame >= 39);
    // The game prepared every step once, in rising order, before the snapshots of that time.
    bool rising = true;
    for (size_t i = 1; i < game.prepared.size(); ++i) rising = rising && game.prepared[i] > game.prepared[i - 1];
    CHECK(rising && game.prepared.size() >= 118 && game.prepared.size() <= 121);
    CHECK(game.at[0].size() + 2 >= fastTimes.size() && game.at[0].size() <= fastTimes.size() + 2); // what was built is what arrived
    std::printf("snapshot rate: %zu snapshots in 2 s for snaps 60, %zu for snaps 20, %zu steps prepared\n", fastTimes.size(), slowTimes.size(),
                game.prepared.size());
    // Taken out of the steps (a killcam): one per frame, and the time never goes back at the change.
    game.allowSlot0 = false;
    const size_t before = fastTimes.size();
    run(1000);
    bool forward = true, perFrameNow = true;
    for (size_t i = 1; i < fastTimes.size(); ++i) forward = forward && fastTimes[i] > fastTimes[i - 1];
    for (size_t i = before + 2; i < fastTimes.size(); ++i) perFrameNow = perFrameNow && fastTimes[i] % 50 == 0 && fastTimes[i] - fastTimes[i - 1] == 50;
    CHECK(forward && perFrameNow && fastTimes.size() - before >= 19 && fastTimes.size() - before <= 22);
    game.allowSlot0 = true;
    const size_t back = fastTimes.size();
    run(1000);
    CHECK(fastTimes.size() - back >= 58);
    for (size_t i = 1; i < fastTimes.size(); ++i) forward = forward && fastTimes[i] > fastTimes[i - 1];
    CHECK(forward);
    fast.disconnect();
    slow.disconnect();
}


// The baselines are made once per level (docs/spec/net.md section 4, "Gamestate"): a client that joins later gets the
// baselines the first client got, although the game's entities have changed since, and only a new map makes new ones.
struct ChangingGame : StubGame {
    int baselineCalls = 0;
    std::map<int, std::vector<uint8_t>> baselines() override {
        ++baselineCalls;
        std::vector<uint8_t> e(kEntityStateSize, 0);
        putI(e, 4, 2 + baselineCalls); // another eType each time the game is asked
        return {{100 + baselineCalls, e}};
    }
};

void baselineOnceTest() {
    MemoryUdp network;
    ChangingGame game;
    Server server(game, 11);
    server.maxClients = 4;
    server.serverId = 77;
    if (!server.open(0)) return;
    NetAddress addr;
    NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), addr, 28960);
    GameClient first, later;
    first.name = "first", later.name = "later";
    int64_t now = 9000;
    auto run = [&](int ms) {
        for (int i = 0; i < ms; ++i) {
            ++now;
            for (GameClient* c : {&first, &later}) {
                if (c->state() == ClientState::Disconnected) continue;
                c->poll(now, 0);
                if (c->state() >= ClientState::Primed && now % 8 == 0) {
                    UserCmd u;
                    u.serverTime = c->commandTime(now);
                    c->sendCommand(u, now);
                }
            }
            server.poll(now, 0);
        }
    };
    CHECK(first.connect(addr, now));
    run(400);
    CHECK(first.state() == ClientState::Active);
    CHECK(later.connect(addr, now));
    run(400);
    CHECK(later.state() == ClientState::Active);
    CHECK(game.baselineCalls == 1);
    CHECK(first.baselines == later.baselines);
    CHECK(later.baselines.count(101) == 1 && later.baselines.size() == 1);
    // A new map: the next gamestates carry the new level's baselines, the same for both.
    server.newMap(78);
    run(800);
    CHECK(game.baselineCalls == 2);
    CHECK(first.baselines.count(102) == 1 && first.baselines == later.baselines);
    std::printf("baselines: %d built for two gamestates of a level and one more after a new map\n", game.baselineCalls);
    first.disconnect();
    later.disconnect();
}

// The wait for packets ends when the next frame is due (docs/spec/net.md section 10 "Server cadence"): a poll asked
// to wait 40 ms with the frame due in 3 ms returns within a few ms, and the next poll runs that frame.
void frameWaitTest() {
    StubGame game;
    Server server(game, 7);
    if (!server.open(0)) return;
    const auto real = [] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    int64_t now = 5000;
    server.poll(now, 0); // the first frame at once; the next one 50 ms later
    const int before = game.time;
    now += 47;
    const int64_t t0 = real();
    server.poll(now, 40);
    const int64_t waited = real() - t0;
    std::printf("frame wait: asked 40 ms with the frame due in 3, waited %lld ms\n", (long long)waited);
    CHECK(waited < 20);
    now += 3;
    server.poll(now, 40);
    CHECK(game.time > before);
}

// docs/spec/net.md section 10 "Command steps" (0x8062594): a poll makes up at most maxFrameMsec of missed game frames
// (5000 ms, 100 frames of 50 ms) after a long gap such as a map load; the rest of the gap is not made up.
void frameCapTest() {
    StubGame game;
    Server server(game, 7);
    if (!server.open(0)) return;
    int64_t now = 5000;
    for (int i = 0; i < 10; ++i) server.poll(now += 10, 0);
    const int before = game.time;
    server.poll(now += 40000, 0); // a map load of 40 s
    std::printf("frame cap: a 40 s gap made up %d ms of game frames\n", game.time - before);
    CHECK(game.time - before <= 5000 && game.time - before >= 4950);
    const int after = game.time;
    for (int i = 0; i < 20; ++i) server.poll(now += 10, 0); // then the frames follow the real time again
    CHECK(game.time - after >= 150 && game.time - after <= 250);
    const int small = game.time;
    server.poll(now += 3000, 0); // a gap under the cap is made up in full
    CHECK(game.time - small >= 2950 && game.time - small <= 3050);
    // The dedicated server's line for a gap over 500 ms (hitchWarning), on stdout: one for 800 ms, none for 300 ms.
    server.hitchWarning = true;
    std::fflush(stdout);
    FILE* captured = std::tmpfile();
    const int saved = dup(1);
    if (!captured || saved < 0) return;
    dup2(fileno(captured), 1);
    server.poll(now += 300, 0);
    server.poll(now += 800, 0);
    std::fflush(stdout);
    dup2(saved, 1);
    close(saved);
    std::rewind(captured);
    std::string out;
    for (int ch; (ch = std::fgetc(captured)) != EOF;) out += char(ch);
    std::fclose(captured);
    std::printf("frame cap: hitch lines \"%s\"\n", out.c_str());
    CHECK(out == "Hitch warning: 800 msec frame time\n");
}

// The cap by the kind of server (MP 0x434cb0): 5000 ms dedicated, 200 ms for a listen server (sv_running), 5000 ms with
// no server. A listen server's poll after a long host frame makes up four game frames, not a hundred.
void listenFrameCapTest() {
    static_assert(frameMsecCap(true, true) == 5000 && frameMsecCap(true, false) == 5000);
    static_assert(frameMsecCap(false, true) == 200 && frameMsecCap(false, false) == 5000);
    StubGame game;
    Server server(game, 9);
    if (!server.open(0)) return;
    server.maxFrameMsec = frameMsecCap(false, true);
    int64_t now = 5000;
    for (int i = 0; i < 10; ++i) server.poll(now += 10, 0);
    int before = game.time;
    server.poll(now += 3000, 0); // a level load of the host or a stall of 3 s
    std::printf("listen frame cap: a 3 s gap made up %d ms of game frames\n", game.time - before);
    CHECK(game.time - before >= 150 && game.time - before <= 250);
    before = game.time;
    server.poll(now += 150, 0); // a gap under the cap is made up in full
    CHECK(game.time - before >= 100 && game.time - before <= 200);
}

// A listen server's world steps on the host's clock (WorldGame::worldOwnedByHost): the game frames of the server do not
// move the time, the host does, at most 200 ms after a long host frame. A host frame of 560 ms is still a jump of the
// server's time (the clients' clocks are reset), although the 200 ms cap leaves the schedule only 200 ms behind.
void listenTimeJumpTest() {
    struct HostGame : StubGame {
        void runFrame(int) override {}
    } game;
    Server server(game, 11);
    if (!server.open(0)) return;
    server.maxFrameMsec = frameMsecCap(false, true);
    int64_t now = 5000;
    int64_t hostClock = 0;
    auto hostFrame = [&](int ms) { // the host's world: 50 ms frames, at most 200 ms a drawn frame
        hostClock += std::min(ms, 200);
        while (hostClock >= 50) game.time += 50, hostClock -= 50;
        server.poll(now += ms, 0);
    };
    for (int i = 0; i < 50; ++i) hostFrame(10);
    CHECK(server.timeJumps() == 0);
    hostFrame(300); // a hitch under the jump threshold
    for (int i = 0; i < 10; ++i) hostFrame(10);
    CHECK(server.timeJumps() == 0);
    hostFrame(560);
    std::printf("listen time jump: %d jumps after a 560 ms host frame\n", server.timeJumps());
    CHECK(server.timeJumps() == 1);
}

// The server id of a map load (docs/spec/net.md section 4, "How the server picks it"): the high nibble goes up by one
// and skips 0, the low nibble stays; so a map load never keeps the previous id and a client always sees a new map.
void serverIdTest() {
    CHECK(nextMapServerId(0) == 0x10);
    CHECK(nextMapServerId(0x10) == 0x20);
    CHECK(nextMapServerId(0x37) == 0x47);
    CHECK(nextMapServerId(0xe5) == 0xf5);
    CHECK(nextMapServerId(0xf5) == 0x15); // wraps past 0x05: the high nibble 0 is skipped
    CHECK(nextMapServerId(0xff) == 0x1f);
    for (int start = 0; start < 256; ++start) {
        int id = start;
        for (int load = 0; load < 40; ++load) {
            const int next = nextMapServerId(id);
            CHECK(next != id && next >= 0x10 && next <= 0xff);
            CHECK((next & 0x0f) == (start & 0x0f));
            CHECK((next & 0xf0) != (id & 0xf0)); // never taken for a restart of the same map either
            id = next;
        }
    }
    std::printf("server id: every map load changes the high nibble and keeps the low one\n");
}

// The version gate (docs/spec/net.md section 5 "Version gate", an OpenIW2 extension): the release named in the connect
// userinfo must be the server's; a refused client gets the plain-text reason, keeps no slot and sends nothing more.
void versionGateTest() {
    CHECK(releaseVersion("v0.5.0") == "0.5.0" && releaseVersion("0.4.4") == "0.4.4");
    CHECK(releaseVersion("v0.4.4-3-g1a2b3c4") == "0.4.4" && releaseVersion("v0.4.4-dirty") == "0.4.4");
    CHECK(releaseVersion("").empty() && releaseVersion("1a2b3c4").empty() && releaseVersion("1234567").empty());
    CHECK(releaseVersion("v0.5").empty() && releaseVersion("v0.5.0.1").empty() && releaseVersion("v0.5.0rc1").empty());
    CHECK(versionRejection("", "", false).empty()); // a server without a release: the gate is off
    CHECK(versionRejection("0.5.0", "\\openiw2\\0.4.4", true).empty());
    CHECK(versionRejection("0.5.0", "\\name\\a\\openiw2\\0.5.0", false).empty());
    CHECK(versionRejection("0.5.0", "\\openiw2\\0.4.4", false) ==
          "Server runs OpenIW2 0.5.0, you have 0.4.4. Download the matching version.");
    CHECK(versionRejection("0.5.0", "\\name\\a", false) ==
          "Server runs OpenIW2 0.5.0, you have an unknown version. Download the matching version.");

    MemoryUdp network;
    StubGame game;
    Server server(game, 13);
    server.maxClients = 4;
    server.serverId = 77;
    server.version = "0.5.0";
    bool allowAny = false;
    server.allowAnyVersion = [&] { return allowAny; };
    if (!server.open(0)) return;
    int challenges = 0, connects = 0; // getchallenge / connect lines that reached the server
    server.oobHook = [&](const NetAddress&, const std::string& line, int64_t) {
        challenges += line.rfind("getchallenge", 0) == 0;
        connects += line.rfind("connect", 0) == 0;
        return false;
    };
    NetAddress addr;
    NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), addr, 28960);
    int64_t now = 5000;
    auto run = [&](GameClient& c, int ms) {
        for (int i = 0; i < ms; ++i) {
            ++now;
            if (c.state() != ClientState::Disconnected) c.poll(now, 0);
            server.poll(now, 0);
        }
    };
    auto slotsInUse = [&] {
        int n = 0;
        for (int i = 0; i < server.maxClients; ++i) n += server.client(i).state != ServerClientState::Free;
        return n;
    };
    // The same release: admitted.
    GameClient same;
    same.name = "same";
    same.version = "0.5.0";
    CHECK(same.connect(addr, now));
    run(same, 400);
    CHECK(same.state() >= ClientState::Primed);
    CHECK(slotsInUse() == 1);
    // Another release and no release: refused with the text for the error dialog, no slot, no resend.
    for (const std::string v : {"0.4.4", ""}) {
        GameClient other;
        other.name = "other";
        other.version = v;
        const int challengesBefore = challenges, connectsBefore = connects;
        CHECK(other.connect(addr, now));
        run(other, 400);
        CHECK(other.state() == ClientState::Disconnected);
        CHECK(challenges - challengesBefore == 1 && connects - connectsBefore == 1);
        CHECK(!other.dropFromServer);
        CHECK(other.dropReason == "Server runs OpenIW2 0.5.0, you have " + (v.empty() ? std::string("an unknown version") : v) +
                                      ". Download the matching version.");
        CHECK(slotsInUse() == 1);
        for (int i = 0; i < 3000; ++i) { // far past the handshake's resend interval, the refused client still polled
            ++now;
            other.poll(now, 0);
            server.poll(now, 0);
        }
        CHECK(challenges - challengesBefore == 1 && connects - connectsBefore == 1);
        CHECK(other.state() == ClientState::Disconnected);
    }
    CHECK(same.state() >= ClientState::Primed); // never disturbed
    // sv_allowAnyVersion lets another release in.
    allowAny = true;
    GameClient dev;
    dev.name = "dev";
    dev.version = "0.4.4";
    CHECK(dev.connect(addr, now));
    run(dev, 400);
    CHECK(dev.state() >= ClientState::Primed);
    CHECK(slotsInUse() == 2);
    // getinfo / getstatus name the server's release.
    UdpSocket probe;
    CHECK(probe.open(0x7f000001, 0));
    for (const char* q : {"getinfo x", "getstatus x"}) {
        auto pkt = makeOutOfBand(q);
        probe.sendTo(addr, pkt.data(), int(pkt.size()));
        server.poll(++now, 0);
        static uint8_t buf[0x20000];
        NetAddress from;
        const int n = probe.receive(buf, sizeof buf, from, 0);
        const auto text = n > 0 ? outOfBandText(buf, n) : std::nullopt;
        CHECK(text.has_value());
        if (text) {
            const std::string body = text->substr(text->find('\n') + 1);
            CHECK(infoValueForKey(body.substr(0, body.find('\n')), "openiw2") == "0.5.0");
        }
    }
    std::printf("version gate: same release admitted, other / missing refused without a resend, sv_allowAnyVersion admits\n");
    same.disconnect();
    dev.disconnect();
}

int main() {
    versionGateTest();
    serverIdTest();
    frameWaitTest();
    frameCapTest();
    listenFrameCapTest();
    listenTimeJumpTest();
    baselineOnceTest();
    playoutTests();
    playoutServerTest();
    snapshotRateTest();
    MemoryUdp network;
    StubGame game;
    Server server(game, 7);
    server.maxClients = 4;
    server.serverId = 77;
    server.checksumFeed = 0x1234567;
    if (!server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        return 1;
    }
    bool pingSeen = false;
    int64_t now = 1000;
    // One millisecond of the virtual time; the only place the server runs.
    auto tick = [&] {
        ++now;
        server.poll(now, 0);
        if (server.client(0).ping < 999) pingSeen = true;
    };
    auto advance = [&](int ms) {
        for (int i = 0; i < ms; ++i) tick();
    };
    auto attach = [&](TestClient& c) {
        c.clock = [&now] { return now; };
        c.idle = tick;
    };
    tick();
    {
        server.sendServerCommand(-1, "nobody yet");  // no client: nothing queued
    }

    NetAddress addr;
    NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), addr, 28960);
    TestClient client;
    attach(client);
    client.forwardMove = 127;
    client.addReliableCommand("say hello");
    CHECK(client.connect(addr, 2000));
    client.run(600);
    {
        server.sendServerCommand(0, "print \"welcome\"");
        // A command slot holds 1024 bytes (docs/spec/net.md section 4a): a longer command arrives cut to 1023
        // characters, and `%` arrives as `.` (the message writer would have sent an empty string).
        server.sendServerCommand(0, "b " + std::string(1100, '7'));
        server.sendServerCommand(0, "h \"100%\"");
    }
    client.run(1800);
    std::cout << client.summary();
    CHECK(client.gamestateReceived);
    CHECK(client.configstrings[0].find("mapname") != std::string::npos);
    CHECK(client.baselines == 1);
    CHECK(client.clientNum == 0);
    CHECK(client.checksumFeed == 0x1234567);
    CHECK(client.error.empty());
    CHECK(client.snapshots >= 20);
    CHECK(client.deltaSnapshots >= 10);
    CHECK(client.entitiesInLastSnapshot == 1);  // entity 200 was removed at 1.5 s
    CHECK(client.clientsInLastSnapshot == 1);
    CHECK(client.lastOrigin[0] > 100.0f);
    CHECK(client.reliableAcknowledged == 1);
    bool welcome = false, cut = false, percent = false;
    for (auto& c : client.serverCommands) {
        welcome |= c == "print \"welcome\"";
        cut |= c == "b " + std::string(1021, '7');
        percent |= c == "h \"100.\"";
    }
    CHECK(welcome);
    CHECK(cut);
    CHECK(percent);
    // sv_maxclients at a map load (docs/spec/mp.md "sv_maxclients"): the count never drops below the highest slot in use
    // + 1, the connected client keeps its slot, and a larger table keeps it too.
    CHECK(server.changeMaxClients(64) == 64 && server.maxClients == 64 && server.client(0).state != ServerClientState::Free);
    CHECK(server.changeMaxClients(1) == 1 && server.client(0).state != ServerClientState::Free);
    CHECK(server.changeMaxClients(100) == 64 && server.changeMaxClients(0) == 1);
    CHECK(server.changeMaxClients(4) == 4);
    {
        CHECK(game.begins == 1);
        CHECK(game.thinks > 10);
        CHECK(game.commands.size() == 1 && game.commands[0] == "say hello");
    }
    // The last entity state the client holds matches what the game sent (delta chain intact).
    if (const auto* f = client.lastFrame()) {
        auto it = f->entities.find(100);
        CHECK(it != f->entities.end());
        if (it != f->entities.end()) {
            float x;
            std::memcpy(&x, it->second.data() + 24, 4);
            CHECK(std::fabs(x - static_cast<float>((f->serverTime) % 1000)) < 0.01f);
        }
    }
    CHECK(isLanAddress(addr));
    NetAddress wan; NetAddress::parse("8.8.8.8:1", wan, 1);
    CHECK(!isLanAddress(wan));
    NetAddress v172; NetAddress::parse("172.20.0.1:1", v172, 1);
    CHECK(isLanAddress(v172));
    {
        CHECK(server.timeoutMs == 240000);
        CHECK(server.zombieMs == 2000);
        CHECK(server.client(0).rate == 99999);  // a LAN address on a non-public server
        CHECK(server.client(0).snapshotMs == 50);
    }
    // Flood protection: the second floodable command within 800 ms is ignored; a team command never counts.
    client.addReliableCommand("say one");
    client.addReliableCommand("say two");
    client.addReliableCommand("team axis");
    client.run(400);
    {
        CHECK(pingSeen);  // the mean round trip of acknowledged snapshots; a long silence returns it to 999
    }
    {
        bool one = false, two = false, team = false;
        for (auto& c : game.commands) { one |= c == "say one"; two |= c == "say two"; team |= c == "team axis"; }
        CHECK(one); CHECK(!two); CHECK(team);
    }
    // Disconnect command.
    client.addReliableCommand("disconnect");
    client.run(300);
    {
        CHECK(server.client(0).state == ServerClientState::Free);
    }
    // Timeout: a second client connects and goes silent.
    {
        server.timeoutMs = 1500;
    }
    TestClient silent;
    attach(silent);
    CHECK(silent.connect(addr, 2000));
    silent.run(200);
    {
        CHECK(server.client(1).state != ServerClientState::Free);  // slot 0 is still a zombie of the first client
        CHECK(server.client(0).state == ServerClientState::Free);
    }
    // The last packet was at most one send interval (50 ms) ago: still connected well inside the limit.
    advance(1200);
    CHECK(server.client(1).state != ServerClientState::Free);
    // More than five failing checks after the limit.
    advance(1300);
    {
        for (int i = 0; i < 4; ++i) CHECK(server.client(i).state == ServerClientState::Free);
    }
    {
        CHECK(game.disconnects == 2);
    }
    // Server command overflow: 129 unacknowledged commands drop the client; a gap in the client's commands too.
    {
        server.timeoutMs = 60000;
    }
    TestClient over;
    attach(over);
    CHECK(over.connect(addr, 2000));
    // The zombie of the first client has expired: its slot is the first free one again.
    over.run(300);
    CHECK(over.clientNum == 0);
    {
        for (int i = 0; i < 135; ++i) server.sendServerCommand(-1, "x");
    }
    advance(200);
    {
        CHECK(game.disconnects == 3);
    }
    TestClient gap;
    attach(gap);
    CHECK(gap.connect(addr, 2000));
    gap.run(300);
    gap.reliableSequence += 5;
    gap.reliableAcknowledged = gap.reliableSequence;  // the next command leaves a gap in the sequence
    gap.addReliableCommand("say skip");
    gap.run(300);
    {
        CHECK(game.disconnects == 4);
        bool skipped = false;
        for (auto& c : game.commands) skipped |= c == "say skip";
        CHECK(!skipped);
    }
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "net_server: all tests passed\n";
    return 0;
}
