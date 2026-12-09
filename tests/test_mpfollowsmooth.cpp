// A network spectator's live follow view between two snapshots (docs/spec/mp-spectate.md "Interpolation of the followed
// view", docs/spec/net.md section 10 "Snapshot rate"), headless on mp_toujane (dm): a listen host with a bot, a walking
// network client and a network spectator that asks for 60 snapshots a second and follows the bot, then the walker. The
// spectator's drawn view (RemoteView::followView on the two snapshots around the client's drawn time) is sampled at
// render frames 2.5 ms apart. While the followed player moves, the view moves in every render frame, by about the same
// step: it does not stand for two snapshot intervals and then cover a whole game frame in one. The listen host's own
// follow view of both is sampled the same way. The drawn time runs on with the real time through the follow's start and
// end, and the followed walker's landings, bob and lean reach the follower's state. Needs IW2_MAIN.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/server.h"
#include "netgame/netmove.h"
#include "netgame/remoteview.h"
#include "netgame/worldgame.h"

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

constexpr const char* kMap = "mp_toujane";
int angle16(float deg) { return int(std::lround(deg * 65536.0f / 360.0f)) & 0xffff; }

struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::vector<std::unique_ptr<net::GameClient>> clients;
    std::vector<net::UserCmd> cmds;
    int64_t now = 1000;

    explicit Game(fs::Vfs& vfs) : host(vfs, kMap, true), game(nullptr, "", "", 7, 8), server(game, 5) {
        server.snapshotHz = 60; // sv_snaps 60: three snapshots per game frame for a client that asks for them
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = kMap;
        host.mpStart("dm");
        const int local = host.mpConnect("host");
        host.mpBegin(local);
        host.frame();
        game.setWorld(&host, kMap, "dm", 7);
        game.worldOwnedByHost = true;
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = kMap;
        server.info().gametype = "dm";
    }
    // 50 ms of real time: the world steps, then the clients send and the server is polled five times, 10 ms apart.
    // `render` is called after every poll with the real time of that poll.
    template <class F> void frame(F&& render) {
        server.poll(now, 0);
        host.frame();
        for (int k = 0; k < 5; ++k) {
            for (size_t i = 0; i < clients.size(); ++i) {
                if (clients[i]->state() < net::ClientState::Primed) continue;
                const net::ClientSnapshot* ls = clients[i]->latest();
                net::UserCmd c = ls ? netgame::viewCommand(cmds[i], ls->ps) : cmds[i];
                c.serverTime = clients[i]->commandTime(now);
                clients[i]->sendCommand(c, now);
            }
            server.poll(now, 0);
            for (auto& c : clients) {
                c->poll(now, 0);
                (void)c->takeServerCommands();
            }
            render(now);
            now += 10;
        }
    }
    void run(int frames) {
        for (int i = 0; i < frames; ++i) frame([](int64_t) {});
    }
    int connect(const std::string& name) {
        auto c = std::make_unique<net::GameClient>();
        c->name = name;
        c->snaps = 60;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        c->connect(a, now);
        clients.push_back(std::move(c));
        cmds.emplace_back();
        for (int i = 0; i < 200 && clients.back()->state() != net::ClientState::Active; ++i) run(1);
        return clients.back()->state() == net::ClientState::Active ? clients.back()->clientNum : -1;
    }
};

struct Sample {
    double t;
    float eye[3], angles[3];
};

// The watcher's drawn follow view, four render frames per 10 ms poll, for `frames` game frames.
std::vector<Sample> sampleFollow(Game& g, int frames, float turnDegrees) {
    std::vector<Sample> out;
    net::GameClient& w = *g.clients[0];
    double lastT = -1;
    for (int f = 0; f < frames; ++f) {
        if (turnDegrees != 0) g.cmds[1].angles[1] = angle16(float(f) * turnDegrees); // the walker turns as he walks
        g.frame([&](int64_t now) {
            for (int r = 0; r < 4; ++r) {
                const double t = w.drawTime(now, 2.5 * r);
                if (t <= lastT) continue;
                lastT = t;
                const net::ClientSnapshot *a = nullptr, *b = nullptr;
                float frac = 0;
                Sample s{t, {}, {}};
                if (!w.interpolation(t, a, b, frac) || !netgame::RemoteView::followView(*a, *b, frac, s.eye, s.angles)) continue;
                out.push_back(s);
            }
        });
    }
    return out;
}

// The listen host's own follow view of `client` (World::mpClientViewLerp, as iw2view draws it on the render fraction),
// four render frames per 10 ms poll, for `frames` game frames.
std::vector<Sample> sampleHostFollow(Game& g, int client, int frames, float turnDegrees) {
    std::vector<Sample> out;
    int64_t frameStart = 0;
    for (int f = 0; f < frames; ++f) {
        if (turnDegrees != 0) g.cmds[1].angles[1] = angle16(float(f) * turnDegrees);
        frameStart = g.now;
        g.frame([&](int64_t now) {
            for (int r = 0; r < 4; ++r) {
                const double ms = double(now - frameStart) + 2.5 * r;
                script::Vec3 eye, ang;
                if (!g.host.mpClientViewLerp(client, float(ms / 50.0), eye, ang)) continue;
                out.push_back({double(now) + 2.5 * r, {eye[0], eye[1], eye[2]}, {ang[0], ang[1], ang[2]}});
            }
        });
    }
    return out;
}

struct Smoothness {
    int moving = 0;     // render steps inside a stretch where the followed view moves
    int stalls = 0;     // of those, steps where the view stood
    float worstRatio = 0; // the largest step against the mean step of its 50 ms window
};

// A render step's movement: the eye's way plus the yaw's turn (degrees as units).
float stepOf(const Sample& a, const Sample& b) {
    const float d = std::sqrt((b.eye[0] - a.eye[0]) * (b.eye[0] - a.eye[0]) + (b.eye[1] - a.eye[1]) * (b.eye[1] - a.eye[1]) +
                              (b.eye[2] - a.eye[2]) * (b.eye[2] - a.eye[2]));
    return d + std::fabs(std::remainder(b.angles[1] - a.angles[1], 360.0f));
}

// Windows of 50 ms of drawn time in which the view moved more than 3 units (a walk; a spawn or another target, more
// than 40 units in one step, is left out); in each, how many render steps stood still and the largest step against
// the window's mean.
Smoothness measure(const std::vector<Sample>& s) {
    Smoothness m;
    size_t i = 1;
    while (i < s.size()) {
        const double end = s[i - 1].t + 50.0;
        std::vector<float> steps;
        bool jump = false;
        for (; i < s.size() && s[i].t <= end; ++i) {
            const float st = stepOf(s[i - 1], s[i]);
            if (st > 40.0f) jump = true;
            steps.push_back(st);
        }
        ++i;
        float sum = 0, mx = 0;
        for (const float st : steps) sum += st, mx = std::max(mx, st);
        if (jump || steps.size() < 8 || sum < 3.0f) continue;
        m.moving += int(steps.size());
        for (const float st : steps) m.stalls += st < 1e-4f ? 1 : 0;
        m.worstRatio = std::max(m.worstRatio, mx / (sum / float(steps.size())));
    }
    return m;
}

bool followUntil(Game& g, int watcher, int target) {
    for (int i = 0; i < 16 && g.host.mpFollowing(watcher) != target; ++i) g.host.mpFollowCycle(watcher, 1);
    return g.host.mpFollowing(watcher) == target;
}

void report(const char* what, const std::vector<Sample>& s, const Smoothness& m) {
    std::cout << what << ": " << s.size() << " render frames, " << m.moving << " while the view moved, " << m.stalls
              << " of them stood still; largest step " << m.worstRatio << " times its window's mean\n";
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    Game g(vfs);
    g.host.mpAutoJoin(0);
    if (!g.server.open(0)) {
        std::cerr << "no server socket\n";
        return 1;
    }
    const int watcher = g.connect("watcher");
    const int walker = g.connect("walker");
    CHECK(watcher > 0 && walker > 0 && watcher != walker);
    if (watcher <= 0 || walker <= 0) return 1;
    g.host.mpMenuResponse(watcher, g.host.vm().game()->get("menu_team").toString(), "spectator");
    g.host.mpAutoJoin(walker);
    (void)g.host.mpNav(); // the bots' navigation graph (from the cache, or made now)
    const int bot = g.host.mpAddBot();
    CHECK(bot >= 0);
    g.run(80);
    g.cmds[1].forwardmove = 127;

    // The bot walks to the host's player, far away from its own spawn, without stopping to fight.
    g.host.mpBotSetCombat(bot, false);
    const game::Entity* botEnt = g.host.mpClientEntity(bot);
    const script::Vec3 botStart = botEnt ? botEnt->obj->get("origin").asVector() : script::Vec3{0, 0, 0};
    if (const game::Entity* h = g.host.mpClientEntity(0)) g.host.mpBotSetGoal(bot, h->obj->get("origin").asVector(), 32.0f);
    // The watcher's drawn time while a follow starts, ends and starts again, polls 10 ms of real time apart: the
    // snapshot rate stays (as the 1.3 server's one snapshot per frame stays), so the clock runs on with the real time
    // through the cuts, without standing or leaping.
    double minStep = 1e9, maxStep = 0, lastDrawn = -1;
    int uneven = 0;
    const auto clock = [&](int frames) {
        for (int f = 0; f < frames; ++f)
            g.frame([&](int64_t now) {
                const double t = g.clients[0]->drawTime(now);
                if (lastDrawn >= 0) minStep = std::min(minStep, t - lastDrawn), maxStep = std::max(maxStep, t - lastDrawn);
                if (lastDrawn >= 0 && (t - lastDrawn < 2.0 || t - lastDrawn > 25.0)) ++uneven;
                lastDrawn = t;
            });
    };
    clock(10);
    CHECK(followUntil(g, watcher, bot));
    clock(40);
    g.host.mpStopFollow(watcher);
    clock(40);
    CHECK(followUntil(g, watcher, bot));
    clock(40);
    std::cout << "drawn time per 10 ms poll across the follow's start and end: " << minStep << " to " << maxStep << " ms, "
              << uneven << " polls off the real time\n";
    CHECK(minStep > 2.0 && maxStep < 25.0);
    CHECK(uneven == 0);
    const auto botView = sampleFollow(g, 120, 0.0f);
    const Smoothness mb = measure(botView);
    report("following the bot", botView, mb);

    CHECK(followUntil(g, watcher, walker));
    g.run(10);
    const auto walkerView = sampleFollow(g, 120, 3.0f);
    const Smoothness mw = measure(walkerView);
    report("following the network walker", walkerView, mw);

    // The host's own follow view (no snapshots: the last two server frames' views on the render fraction), of the bot
    // and of the network walker.
    g.host.mpBotSetGoal(bot, botStart, 32.0f); // back to where it came from
    const auto hostBot = sampleHostFollow(g, bot, 120, 0.0f);
    const Smoothness hb = measure(hostBot);
    report("the host's view of the bot", hostBot, hb);
    const auto hostWalker = sampleHostFollow(g, walker, 120, 3.0f);
    const Smoothness hw = measure(hostWalker);
    report("the host's view of the network walker", hostWalker, hw);

    // The followed player state carries the walker's movement events with their parameters (the whole ring of its player
    // state, 0x80f6916): his jumps' landings reach the network follower's copy and the host's follow view state, and so
    // do his bob cycle and his lean (docs/spec/mp-spectate.md "Interpolation of the followed view").
    {
        int netLandings = 0, hostLandings = 0, netSeq = -1, hostSeq = -1, bobChanges = 0, lastBob = -1;
        float maxLean = 0;
        for (int round = 0; round < 6; ++round) {
            g.cmds[1].buttons = int32_t(game::Button::Jump);
            for (int f = 0; f < 30; ++f) {
                if (f == 2) g.cmds[1].buttons = round % 2 ? int32_t(game::Button::LeanLeft) : 0;
                g.frame([&](int64_t) {
                    if (const net::ClientSnapshot* s = g.clients[0]->latest(); s && netgame::RemoteView::following(*s)) {
                        int32_t seq = 0, ev = 0, parm = 0;
                        std::memcpy(&seq, s->ps.data() + 164, 4);
                        seq &= 0xff;
                        if (netSeq >= 0)
                            for (int q = netSeq; q != seq; q = (q + 1) & 0xff) {
                                std::memcpy(&ev, s->ps.data() + 168 + 4 * (q & 3), 4);
                                std::memcpy(&parm, s->ps.data() + 184 + 4 * (q & 3), 4);
                                if (ev >= 0x5d && ev < 0x74 && parm > 0) ++netLandings;
                            }
                        netSeq = seq;
                    }
                    game::MpViewState vs;
                    game::MpEventRing ring;
                    if (g.host.mpClientViewStateLerp(walker, 0.5f, vs, ring)) {
                        if (hostSeq >= 0)
                            for (int q = hostSeq; q != ring.sequence; q = (q + 1) & 0xff)
                                if (const int ev = ring.events[size_t(q & 3)]; ev >= 0x5d && ev < 0x74 && ring.parms[size_t(q & 3)] > 0) ++hostLandings;
                        hostSeq = ring.sequence;
                        if (lastBob >= 0 && vs.bobCycle != lastBob) ++bobChanges;
                        lastBob = vs.bobCycle;
                        maxLean = std::max(maxLean, std::fabs(vs.lean));
                    }
                });
            }
        }
        g.cmds[1].buttons = 0;
        std::cout << "the walker's jumps: " << netLandings << " landings in the network follower's player state, " << hostLandings
                  << " in the host's follow view state; bob cycle changes " << bobChanges << ", largest lean " << maxLean << "\n";
        CHECK(netLandings >= 3);
        CHECK(hostLandings >= 3);
        CHECK(bobChanges > 10); // it stands still in the air
        CHECK(maxLean > 0.1f);
    }

    // The watcher keeps its three snapshots per game frame while it follows (docs/spec/net.md section 10 "Snapshot rate").
    CHECK(g.clients[0]->snapshotIntervalMs() < 20);
    for (const auto* m : {&mb, &mw, &hb, &hw}) {
        CHECK(m->moving > 200);
        CHECK(m->stalls * 50 <= m->moving); // at most 2 % (a frame that lands on a snapshot's exact time)
        CHECK(m->worstRatio < 6.0f); // a stand-and-jump view had 10 here
    }
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "mpfollowsmooth: ok\n";
    return failures ? 1 : 0;
}
