// The jump state in the network player state (docs/spec/net.md section 10, "Jump state from the snapshot"): pm_flags
// 0x80000 / 0x200 / 0x400, pm_time, jumpStartTime and the jump's start height go through the 1.3 delta coder, the
// client's prediction takes them from the snapshot (so it matches the server after a map change, a spawn in the middle
// of a jump and a push only the server ran), and the prone timer (docs/spec/pmove.md "Stance requests") starts the jump
// flag with pm_time 1800 on the way to prone. The world part (IW2_MAIN) checks the server's snapshot of a network client.

#include "assets/d3dbsp.h"
#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/collision.h"
#include "game/pmove.h"
#include "game/world.h"
#include "net/netfields.h"
#include "net/playerstate.h"
#include "netgame/netmove.h"
#include "netgame/worldgame.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <string>
#include <vector>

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
using script::Value;

int getI(const std::vector<uint8_t>& b, int off) {
    int32_t v = 0;
    std::memcpy(&v, b.data() + off, 4);
    return v;
}
float getF(const std::vector<uint8_t>& b, int off) {
    float v = 0;
    std::memcpy(&v, b.data() + off, 4);
    return v;
}

// A player state through the 1.3 delta coder against `base`, as a client receives it.
std::vector<uint8_t> throughWire(const std::vector<uint8_t>& base, const std::vector<uint8_t>& ps) {
    static uint8_t buf[0x10000];
    net::Msg m(buf, int(sizeof buf));
    net::writeDeltaPlayerState(m, base.empty() ? nullptr : base.data(), ps.data());
    CHECK(!m.overflowed());
    m.beginReading();
    std::vector<uint8_t> got(size_t(net::kPlayerStateSize), 0);
    net::readDeltaPlayerState(m, base.empty() ? nullptr : base.data(), got.data());
    CHECK(!m.overflowed());
    return got;
}

const net::NetField* psField(const char* name) {
    for (const net::NetField& f : net::kPlayerStateFields)
        if (std::strcmp(f.name, name) == 0) return &f;
    return nullptr;
}

void wireRoundTrip() {
    // The fields sit where the 1.3 table has them: pm_flags 27 bits at +12, pm_time signed 16 at +16, jumpStartTime 32
    // at +112, the start height a float at +116.
    const net::NetField* flags = psField("pm_flags");
    const net::NetField* time = psField("pm_time");
    const net::NetField* start = psField("jumpStartTime");
    const net::NetField* height = psField("jumpStartHeight");
    CHECK(flags && flags->offset == 12 && flags->bits == 27);
    CHECK(time && time->offset == 16 && time->bits == -16);
    CHECK(start && start->offset == 112 && start->bits == 32);
    CHECK(height && height->offset == 116 && height->bits == 0);

    // A movement state on the server's step clock: jumped 700 ms before the acknowledged command, landed, in the
    // slowdown with the push timer bits as well.
    game::PlayerState s;
    s.timeMs = 90000;
    s.lastJumpMs = 89300;
    s.jumping = true;
    s.landTimer = true;
    s.spawnSlide = true;
    s.pmTimeMs = 1234;
    for (float h : {120.0f, 37.3f}) { // integral (the 13-bit path) and not (the raw float path)
        s.jumpOriginZ = h;
        netgame::PsFields f;
        f.commandTime = 456789;
        f.pmFlags = 0x800001; // playing, prone: kept beside the jump bits
        netgame::jumpStateToWire(s, f.commandTime, f);
        CHECK(f.pmFlags == (0x800001 | 0x80000 | 0x200 | 0x400));
        CHECK(f.pmTime == 1234 && f.jumpStartTime == 456789 - 700 && f.jumpStartHeight == h);
        std::vector<uint8_t> raw;
        netgame::writePs(raw, f);
        std::vector<uint8_t> base(size_t(net::kPlayerStateSize), 0);
        const std::vector<uint8_t> got = throughWire(base, raw);
        CHECK(getI(got, 12) == f.pmFlags && getI(got, 16) == 1234 && getI(got, 112) == 456789 - 700 && getF(got, 116) == h);
        // Against a base that has other values (a delta, not a full send) and back to zero.
        const std::vector<uint8_t> again = throughWire(got, raw);
        CHECK(again == got);
        netgame::PsFields cleared = f;
        cleared.pmFlags = 0x800000;
        cleared.pmTime = 0;
        cleared.jumpStartTime = 0;
        cleared.jumpStartHeight = 0;
        std::vector<uint8_t> raw0 = raw;
        netgame::writePs(raw0, cleared);
        const std::vector<uint8_t> got0 = throughWire(got, raw0);
        CHECK(getI(got0, 12) == 0x800000 && getI(got0, 16) == 0 && getI(got0, 112) == 0 && getF(got0, 116) == 0.0f);
        // The client puts it on its own step clock at the same command.
        const netgame::PsFields r = netgame::readPs(got);
        CHECK(r.pmTime == 1234 && r.jumpStartTime == 456789 - 700 && r.jumpStartHeight == h);
        game::PlayerState c;
        c.timeMs = 777;
        netgame::jumpStateFromWire(r, c);
        CHECK(c.jumping && c.landTimer && c.spawnSlide && c.pmTimeMs == 1234 && c.jumpOriginZ == h);
        CHECK(c.timeMs - c.lastJumpMs == 700);
    }
    // A negative pm_time (signed field) and "no jump in this life" (0 both ways).
    game::PlayerState none;
    none.timeMs = 5000;
    netgame::PsFields f;
    f.commandTime = 7000;
    netgame::jumpStateToWire(none, f.commandTime, f);
    CHECK(f.jumpStartTime == 0 && f.pmFlags == 0 && f.pmTime == 0);
    game::PlayerState c;
    c.lastJumpMs = 1;
    netgame::jumpStateFromWire(f, c);
    CHECK(c.lastJumpMs == game::PlayerState{}.lastJumpMs);
    f.pmTime = -5;
    std::vector<uint8_t> raw;
    netgame::writePs(raw, f);
    CHECK(netgame::readPs(throughWire({}, raw)).pmTime == -5);
}

// An open, flat spot of the map (as tests/test_pmoveprone.cpp finds one): flat ground at a spawn point with nothing
// within 80 units at knee and waist height, so a prone body fits in any direction and a jump lands where it started.
game::Vec gSpot{};
bool findSpot(const assets::D3dBsp& bsp, const game::CollisionWorld& cw) {
    for (const auto& ent : bsp.entities()) {
        const std::string* cls = ent.get("classname");
        const std::string* org = ent.get("origin");
        if (!cls || !org || cls->rfind("mp_", 0) != 0 || cls->find("spawn") == std::string::npos) continue;
        game::Vec o{};
        if (std::sscanf(org->c_str(), "%f %f %f", &o[0], &o[1], &o[2]) != 3) continue;
        const game::TraceResult down = cw.trace(o, {o[0], o[1], o[2] - 200}, {-15, -15, 0}, {15, 15, 30}, 0x810011);
        if (down.startSolid || down.fraction == 1.0f || down.normal[2] < 0.99f) continue;
        o = down.endPos;
        bool open = true;
        for (int k = 0; k < 36 && open; ++k) {
            const float r = float(k * 10) * 3.14159265f / 180.0f;
            const game::Vec dir{std::cos(r), std::sin(r), 0};
            for (float z : {12.0f, 40.0f}) {
                const game::Vec a{o[0], o[1], o[2] + z};
                if (cw.trace(a, {a[0] + dir[0] * 80, a[1] + dir[1] * 80, a[2]}, {-6, -6, -6}, {6, 6, 6}, 0x810011).fraction < 1.0f)
                    open = false;
            }
            for (float x = 0; x <= 76 && open; x += 8) {
                const game::Vec p{o[0] + dir[0] * x, o[1] + dir[1] * x, o[2] + 20};
                const game::TraceResult g = cw.trace(p, {p[0], p[1], p[2] - 40}, {0, 0, 0}, {0, 0, 0}, 0x810011);
                open = g.fraction < 1.0f && std::fabs(g.endPos[2] - o[2]) < 1.0f;
            }
        }
        if (open) {
            gSpot = o;
            return true;
        }
    }
    return false;
}

// The server's movement of one network client (WorldGame::clientThink runs runUsercmd on its state) and the snapshot
// it sends of it, through the wire (WorldGame::snapshot fills these fields).
struct Server {
    game::PlayerState ps = [] {
        game::PlayerState p;
        p.origin = gSpot;
        return p;
    }();
    int lastTime = 1000;
    int spawnCount = 1;
    bool sendJumpState = true; // false: a server that does not send it (the old openiw2 one)
    void run(const game::CollisionWorld& cw, const net::UserCmd& c) {
        netgame::runUsercmd(cw, ps, c, lastTime, nullptr, -1, false);
        lastTime = c.serverTime;
    }
    netgame::PsFields snapshot(std::vector<uint8_t>& last) const {
        netgame::PsFields f;
        f.commandTime = lastTime;
        f.clientNum = 3;
        f.spawnCount = spawnCount;
        f.pmFlags = 0x800000;
        for (size_t i = 0; i < 3; ++i) f.origin[i] = ps.origin[i], f.velocity[i] = ps.velocity[i];
        f.bobCycle = ps.bobCycle;
        if (sendJumpState) netgame::jumpStateToWire(ps, lastTime, f);
        std::vector<uint8_t> raw(size_t(net::kPlayerStateSize), 0);
        netgame::writePs(raw, f);
        last = throughWire(last, raw);
        return netgame::readPs(last);
    }
};

net::UserCmd command(int t, bool jump, bool prone = false, int8_t fwd = 127) {
    net::UserCmd c{};
    c.serverTime = t;
    c.forwardmove = fwd;
    if (jump) c.buttons = int32_t(game::Button::Jump);
    if (prone) c.buttons |= int32_t(game::Button::Prone);
    return c;
}

// The client sends a command every 16 ms; the server runs them `lag` commands late. Each frame the client predicts
// its unacknowledged commands from the server's newest snapshot; the result for each command is compared with the
// server's state after the same command. `press(t)` gives the buttons of the command at t. Returns the largest
// distance between the prediction and the server and the number of commands compared.
struct Compare {
    float worst = 0;
    int compared = 0;
    bool jumpStateAgreed = true;
};
template <class Press>
Compare playAgainst(const game::CollisionWorld& cw, Server& server, netgame::Predictor& pred, int& t, int frames, Press press,
                    int lag = 3) {
    Compare out;
    std::deque<net::UserCmd> pending;
    std::map<int, game::PlayerState> predicted;
    std::vector<uint8_t> wire;
    int64_t now = 100000;
    for (int i = 0; i < frames; ++i) {
        t += 16;
        pending.push_back(press(t));
        while (int(pending.size()) > lag) {
            const net::UserCmd c = pending.front();
            pending.pop_front();
            server.run(cw, c);
            if (const auto it = predicted.find(c.serverTime); it != predicted.end()) {
                const game::PlayerState& p = it->second;
                float d = 0;
                for (size_t k = 0; k < 3; ++k) d = std::max(d, std::fabs(p.origin[k] - server.ps.origin[k]));
                out.worst = std::max(out.worst, d);
                ++out.compared;
                if (p.jumping != server.ps.jumping || p.pmTimeMs != server.ps.pmTimeMs || p.jumpOriginZ != server.ps.jumpOriginZ)
                    out.jumpStateAgreed = false;
            }
        }
        const netgame::PsFields snap = server.snapshot(wire);
        const std::vector<net::UserCmd> cmds(pending.begin(), pending.end());
        predicted[pending.back().serverTime] = pred.predict(cw, snap, cmds, nullptr, now += 16);
    }
    return out;
}

// A new map (or a client that connects while the server's player is in a jump): the client's prediction starts with
// nothing of its own while the server's state is in the air of a jump and then in its landing slowdown. With the jump
// state from the snapshot the prediction matches the server command for command, through the landing and a jump
// made within the slowdown; without it (an old server) it does not.
void afterMapChange(const game::CollisionWorld& cw) {
    for (bool send : {true, false}) {
        Server server;
        server.sendJumpState = send;
        int t = server.lastTime;
        for (int i = 0; i < 20; ++i) server.run(cw, command(t += 16, false, false, 0));
        // The server's client jumps and is in the air when the client's prediction (re)starts.
        server.run(cw, command(t += 16, true));
        for (int i = 0; i < 8; ++i) server.run(cw, command(t += 16, false));
        CHECK(server.ps.jumping && !server.ps.onGround);
        netgame::Predictor pred;
        // Run on: the landing starts the slowdown (pm_time 1800), a jump in it (at about 600 ms after the landing)
        // is lowered, its landing starts the next.
        int frame = 0;
        const Compare r = playAgainst(cw, server, pred, t, 160, [&](int at) {
            ++frame;
            return command(at, frame >= 60 && frame < 64);
        });
        std::cout << (send ? "with" : "without") << " the jump state: worst " << r.worst << " over " << r.compared << " commands\n";
        CHECK(r.compared > 140);
        if (send) {
            CHECK(r.worst < 0.001f);
            CHECK(r.jumpStateAgreed);
        } else {
            CHECK(r.worst > 1.0f); // the test sees the difference
        }
    }
}

// A spawn in the middle of a jump: the server clears its state (MP ClientSpawn 0x80f910e: no jump bit, pm_time 0,
// jumpStartTime 0) and places the client; the snapshot of the new life starts the prediction afresh and the jump state
// of the old life is gone on both sides, so a jump pressed at once after the spawn is a full one on both.
void spawnMidJump(const game::CollisionWorld& cw) {
    Server server;
    netgame::Predictor pred;
    int t = server.lastTime;
    int frame = 0;
    // Jump, land (slowdown running), jump again: in the air of the second jump the server spawns the client.
    Compare r = playAgainst(cw, server, pred, t, 120, [&](int at) {
        ++frame;
        return command(at, (frame >= 20 && frame < 24) || (frame >= 112 && frame < 116), false, 0); // in place
    });
    CHECK(r.worst < 0.001f && r.jumpStateAgreed);
    // Mid-air of the second jump.
    std::cout << "spawn mid-jump: jumping " << server.ps.jumping << " on ground " << server.ps.onGround << " z " << server.ps.origin[2] << "\n";
    CHECK(server.ps.jumping && !server.ps.onGround);
    std::vector<uint8_t> wire;
    const netgame::PsFields beforeSpawn = server.snapshot(wire);
    CHECK((beforeSpawn.pmFlags & netgame::kPmfJumping) && beforeSpawn.jumpStartTime > 0 && beforeSpawn.jumpStartHeight > -1.0f);
    server.ps = game::PlayerState{};
    server.ps.origin = gSpot;
    ++server.spawnCount;
    // The snapshot of the new life carries the cleared jump state.
    const netgame::PsFields afterSpawn = server.snapshot(wire);
    CHECK(afterSpawn.pmTime == 0 && afterSpawn.jumpStartTime == 0 && afterSpawn.jumpStartHeight == 0.0f &&
          (afterSpawn.pmFlags & netgame::kPmfJumpStateMask) == 0);
    frame = 0;
    float top = server.ps.origin[2];
    r = playAgainst(cw, server, pred, t, 100, [&](int at) {
        ++frame;
        top = std::max(top, server.ps.origin[2]);
        return command(at, frame >= 2 && frame < 6, false, 0);
    });
    CHECK(r.compared > 80 && r.worst < 0.001f && r.jumpStateAgreed);
    // That jump was a full one (jump_height 39; the old life's slowdown would have cut it to at most 39 / 1.5).
    std::cout << "jump after the spawn: " << top - gSpot[2] << " units\n";
    CHECK(top - gSpot[2] > 35.0f);
}

// A push only the server runs (G_Damage's knockback, 0x80fb4a9..0x80fb518: pm_flags 0x400 with pm_time 2·knockback):
// the client's prediction takes the timer and its bit from the snapshot and moves as the server does.
void serverOnlyPush(const game::CollisionWorld& cw) {
    Server server;
    netgame::Predictor pred;
    int t = server.lastTime;
    Compare r = playAgainst(cw, server, pred, t, 30, [&](int at) { return command(at, false); });
    CHECK(r.worst < 0.001f);
    game::KnockbackHit hit;
    hit.amount = 1000; // the largest push (knockback 60): pm_time 120
    hit.mp = true;
    hit.dir = {0, 1, 0.2f};
    game::applyKnockback(server.ps, hit, 1000.0f);
    CHECK(server.ps.spawnSlide && server.ps.pmTimeMs == 120);
    r = playAgainst(cw, server, pred, t, 60, [&](int at) { return command(at, false); }, 1);
    CHECK(r.worst < 0.001f && r.jumpStateAgreed);
    // The same against a server that does not send the jump state: the prediction misses the push's timer.
    Server old;
    old.sendJumpState = false;
    netgame::Predictor oldPred;
    int t2 = old.lastTime;
    playAgainst(cw, old, oldPred, t2, 30, [&](int at) { return command(at, false); });
    game::applyKnockback(old.ps, hit, 1000.0f);
    r = playAgainst(cw, old, oldPred, t2, 60, [&](int at) { return command(at, false); }, 1);
    std::cout << "push without the jump state: worst " << r.worst << "\n";
    CHECK(!r.jumpStateAgreed);
}

// The prone timer (SP 0x5412e0, MP 0x80dc7ee via 0x80e4f39): the crouch-to-prone stage sets the jump flag with pm_time
// 1800 when no timer runs; it counts down and clears the flag; a running timer is left alone; on the network the
// prediction has it as the server does.
void proneTimer(const game::CollisionWorld& cw) {
    game::MoveParams mp = game::multiplayerMoveParams();
    game::PlayerState ps;
    ps.origin = gSpot;
    ps.onGround = true;
    game::PlayerInput in;
    in.stance = game::Stance::Prone;
    // Stand -> crouch: no timer yet.
    game::playerMove(cw, ps, in, 0.016f, mp);
    CHECK(ps.stance == game::Stance::Crouch && !ps.jumping && ps.pmTimeMs == 0);
    // Wait for the crouch transition (200 ms); the step that starts the prone stage sets it.
    int steps = 0;
    while (ps.stance != game::Stance::Prone && steps < 40) {
        game::playerMove(cw, ps, in, 0.016f, mp);
        ++steps;
    }
    CHECK(ps.stance == game::Stance::Prone && ps.viewHeightTarget == 11);
    // Set at the start of the stage, then the step's countdown ran once.
    CHECK(ps.jumping && ps.pmTimeMs == 1800 - 16);
    // Counted down: gone after 1800 ms.
    int left = 0;
    for (int i = 0; i < 200 && ps.jumping; ++i, ++left) game::playerMove(cw, ps, in, 0.016f, mp);
    CHECK(!ps.jumping && ps.pmTimeMs == 0 && left * 16 >= 1700 && left * 16 <= 1800);
    // With a timer running (a push) going prone does not start or change it.
    game::PlayerState q;
    q.origin = gSpot;
    q.onGround = true;
    in.stance = game::Stance::Crouch;
    for (int i = 0; i < 20; ++i) game::playerMove(cw, q, in, 0.016f, mp);
    CHECK(q.stance == game::Stance::Crouch && q.transitionStartMs < 0);
    q.pmTimeMs = 150;
    q.spawnSlide = true;
    in.stance = game::Stance::Prone;
    game::playerMove(cw, q, in, 0.016f, mp);
    CHECK(q.viewHeightTarget == 11 && !q.jumping && q.pmTimeMs == 150 - 16);
    // A turret's forced prone stance goes through the same write.
    game::PlayerState tu;
    tu.origin = gSpot;
    tu.onGround = true;
    tu.stance = game::Stance::Crouch;
    tu.viewHeightTarget = 40;
    tu.viewHeight = 40;
    game::PlayerInput ti;
    ti.turretBits = 0x100;
    game::playerMove(cw, tu, ti, 0.016f, mp);
    CHECK(tu.viewHeightTarget == 11 && tu.jumping && tu.pmTimeMs == 1800 - 16);

    // On the network: the server's client goes prone; the snapshot carries 0x80000 and pm_time and the prediction
    // agrees with the server through the whole timer.
    Server server;
    netgame::Predictor pred;
    int t = server.lastTime;
    int frame = 0;
    bool sawFlag = false;
    std::vector<uint8_t> wire;
    const Compare r = playAgainst(cw, server, pred, t, 200, [&](int at) {
        ++frame;
        if (server.ps.jumping && server.ps.stance == game::Stance::Prone) sawFlag = true;
        return command(at, false, frame >= 10, frame < 60 ? 0 : 127);
    });
    CHECK(sawFlag && r.worst < 0.001f && r.jumpStateAgreed);
}

net::UserCmd idle(int t) {
    net::UserCmd c{};
    c.serverTime = t;
    return c;
}

Value call(World& w, const std::string& fn, std::vector<Value> args, Value self = Value()) {
    script::Thread th;
    script::CallContext c{w.vm(), th, self, std::span<Value>(args)};
    return w.vm().builtin(fn)(c);
}

// The server's snapshot of a network client (WorldGame::snapshot, on the map and spot of the movement tests): the jump fields after a jump, the prone timer, and a
// spawn the movement has not seen yet (no command since) sent as the spawn leaves them.
void worldSnapshot(const fs::Vfs& vfs) {
    World host(vfs, "mp_leningrad", true);
    host.vm().setLoopGuardIterations(200000u);
    host.cvars["mapname"] = "mp_leningrad";
    host.mpStart("dm");
    (void)host.mpNav();
    const int local = host.mpConnect("host");
    host.mpBegin(local);
    host.frame();
    host.mpAutoJoin(local);
    netgame::WorldGame game(&host, "mp_leningrad", "dm", 7, 8);
    game.worldOwnedByHost = true;
    CHECK(game.clientConnect(1, "\\name\\remote"));
    const int n = game.clientNumber(1);
    host.mpBegin(n);
    host.frame();
    host.mpAutoJoin(n);
    for (int i = 0; i < 10; ++i) host.frame();
    game::Entity* pn = host.mpClientEntity(n);
    CHECK(pn != nullptr);
    if (!pn) return;
    // One server frame and the client's command for it (commands beyond the level time + 200 ms would not run,
    // docs/spec/net.md "Command steps").
    const auto step = [&](int buttons) {
        host.frame();
        net::UserCmd c = idle(game.serverTime());
        c.buttons = buttons;
        game.clientThink(1, c);
        return c.serverTime;
    };
    // On the open spot (room for the prone body in every direction).
    call(host, "spawn", {Value(script::Vec3{gSpot[0], gSpot[1], gSpot[2]}), Value(script::Vec3{0, 0, 0})}, Value(pn->obj));
    for (int i = 0; i < 10; ++i) step(0);
    std::vector<uint8_t> ps = game.snapshot(1).ps;
    CHECK((getI(ps, 12) & 0x800000) && (getI(ps, 12) & 0x80600) == 0 && getI(ps, 16) == 0 && getI(ps, 112) == 0);
    // A jump: the snapshot of the jump's command has the flag, the command's time and the height it started from.
    const float groundZ = netgame::readPs(ps).origin[2];
    const int jumpTime = step(int(game::Button::Jump));
    ps = game.snapshot(1).ps;
    CHECK((getI(ps, 12) & 0x80000) != 0 && getI(ps, 16) == 0);
    CHECK(getI(ps, 112) == jumpTime);
    CHECK(std::fabs(getF(ps, 116) - groundZ) < 0.01f);
    // Landed: the landing timer runs.
    bool timer = false;
    for (int i = 0; i < 40 && !timer; ++i) {
        step(0);
        ps = game.snapshot(1).ps;
        timer = (getI(ps, 12) & 0x80000) && getI(ps, 16) > 0;
    }
    CHECK(timer && getI(ps, 112) == jumpTime);
    // A spawn before the next command: the snapshot already has the new life's spawn count and no jump state.
    const int spawnsBefore = getI(ps, 320) & 0xff;
    call(host, "spawn", {pn->obj->get("origin"), Value(script::Vec3{0, 0, 0})}, Value(pn->obj));
    ps = game.snapshot(1).ps;
    CHECK((getI(ps, 320) & 0xff) != spawnsBefore);
    CHECK((getI(ps, 12) & 0x80600) == 0 && getI(ps, 16) == 0 && getI(ps, 112) == 0 && getF(ps, 116) == 0.0f);
    step(0);
    ps = game.snapshot(1).ps;
    CHECK((getI(ps, 12) & 0x80600) == 0 && getI(ps, 16) == 0 && getI(ps, 112) == 0);
    // Prone: some time after the request the snapshot has 0x80000 with the timer (the crouch-to-prone stage).
    bool proneFlag = false;
    for (int i = 0; i < 30 && !proneFlag; ++i) {
        step(int(game::Button::Prone));
        ps = game.snapshot(1).ps;
        proneFlag = (getI(ps, 12) & 1) && (getI(ps, 12) & 0x80000) && getI(ps, 16) > 1700;
    }
    CHECK(proneFlag);
}

} // namespace

int main() {
    wireRoundTrip();
    if (const char* mainDir = std::getenv("IW2_MAIN")) {
        fs::Vfs vfs;
        vfs.mountDirectory(mainDir);
        bool found = false;
        for (const char* map : {"mp_leningrad"}) { // the first stock map with such a spot (tests/test_pmoveprone.cpp's list)
            const auto bytes = vfs.read(std::string("maps/mp/") + map + ".d3dbsp"); // outlives the bsp's views into it
            if (!bytes) continue;
            const assets::D3dBsp bsp(*bytes);
            const game::CollisionWorld cw(bsp);
            if (!findSpot(bsp, cw)) continue;
            std::cout << "spot on " << map << ": " << gSpot[0] << " " << gSpot[1] << " " << gSpot[2] << "\n";
            found = true;
            afterMapChange(cw);
            spawnMidJump(cw);
            serverOnlyPush(cw);
            proneTimer(cw);
            break;
        }
        CHECK(found);
        worldSnapshot(vfs);
    } else {
        std::cout << "IW2_MAIN not set: movement and world tests skipped\n";
    }
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "ok\n";
    return 0;
}
