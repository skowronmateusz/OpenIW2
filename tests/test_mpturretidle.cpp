// A gunner on a map machine gun does not shake while his gun stands still (docs/spec/mp-players.md "On a turret"), end to end:
// clients play over UDP on maps with mounted guns, a network client watches, and the listen host's own world is measured the
// same way. The body is measured as the window draws it: the animation state of the frame before the world stepped, advanced
// by the drawn frame's part of the frame (game::clientAnimState), four drawn frames per world frame, head and both wrists
// against the body's origin. While the gun stands still (its goal weights do not change from one world frame to the next) the
// drawn body must not move, in particular not at the edge of a world frame. The turret animation changes when a burst of fire
// starts and ends and never otherwise. Needs IW2_MAIN and IW2_NAV_CACHE (the bots' graph).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/animtree.h"
#include "game/clientinput.h"
#include "game/mpbots.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/netfields.h"
#include "net/server.h"
#include "netgame/netmove.h"
#include "netgame/remoteview.h"
#include "netgame/worldgame.h"

namespace {

using namespace iw2;
using game::Entity;
using game::Vec3;
using game::World;

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

// How far the yaw moved since the last call for the client, degrees (it is remembered).
float it_yaw(std::map<int, float>& m, int c, float yaw) {
    const auto it = m.find(c);
    const float d = it == m.end() ? 0.0f : std::fabs(std::remainder(yaw - it->second, 360.0f));
    m[c] = yaw;
    return d;
}

// The drawn body of the gunners of one world.
struct Meter {
    std::map<int, std::array<float, 9>> last;
    std::map<int, float> lastYaw;
    std::map<int, int> poseOf, settled;
    std::vector<double> easeOut; // the same while the weights still ease in to goals that have stopped
    std::vector<double> still; // jumps of the drawn body between two drawn frames while the gun stands still
    int mountedFrames = 0, restarts = 0;
    int aimPose = 0; // the turret animation the gunner started with (aiming): the fire animation moves by itself and is not measured
    bool sweeping = false;              // the aim is being turned: the step at a world frame's edge against the steps inside it
    std::vector<double> sweepDev;
    std::map<int, std::vector<float>> drawnWeights;
    float weightEdgeMax = 0, weightInnerMax = 0; // the largest step of a drawn node weight into a world frame and inside one
    std::vector<double> transitionJumps; // the drawn step at a change of the turret animation (a burst of fire starting or ending)
    std::map<int, double> edgeJump;
    std::map<int, std::vector<double>> innerJumps;

    // One drawn frame of client c (slot in the measured world): `before` is its animation state before the world frame, r the
    // drawn frame in the world frame. `server` tells whether the client is on a gun.
    void sample(World& w, const World& server, int slot, int c, const game::AnimState& before, int r) {
        Entity* p = w.mpClientEntity(slot);
        const int pose = w.mpTurretPoseNode(slot);
        if (!p || !p->anim || pose <= 0 || !server.mpClientOnTurret(c)) {
            last.erase(c);
            return;
        }
        ++mountedFrames;
        if (aimPose == 0) aimPose = pose;
        std::unique_ptr<game::AnimState> drawn = std::make_unique<game::AnimState>(game::clientAnimStateBetween(before, *p->anim, float(r) * 0.25f));
        // The weights as drawn: from one drawn frame to the next they move by the same steps at the edge of a world frame as inside it.
        {
            std::vector<float> wv;
            for (const auto& n : drawn->nodeStates()) wv.push_back(n.weight);
            if (const auto pw = drawnWeights.find(c); pw != drawnWeights.end() && pw->second.size() == wv.size()) {
                float step = 0;
                for (size_t k = 0; k < wv.size(); ++k) step = std::max(step, std::fabs(wv[k] - pw->second[k]));
                (r == 0 ? weightEdgeMax : weightInnerMax) = std::max(r == 0 ? weightEdgeMax : weightInnerMax, step);
            }
            drawnWeights[c] = std::move(wv);
        }
        std::swap(drawn, p->anim);
        Vec3 h{}, l{}, rr{};
        const bool ok = w.entityTagPosition(p->number, "j_head", h) && w.entityTagPosition(p->number, "j_wrist_le", l) &&
                        w.entityTagPosition(p->number, "j_wrist_ri", rr);
        std::swap(drawn, p->anim);
        if (!ok) return;
        const script::Value ov = p->obj->get("origin");
        const Vec3 o = ov.isVector() ? ov.asVector() : Vec3{0, 0, 0};
        std::array<float, 9> d{};
        for (size_t k = 0; k < 3; ++k) d[k] = h[k] - o[k], d[3 + k] = l[k] - o[k], d[6 + k] = rr[k] - o[k];
        float goalMove = 0;
        for (size_t k = 0; k < p->anim->nodeStates().size() && k < before.nodeStates().size(); ++k)
            goalMove = std::max(goalMove, std::fabs(p->anim->nodeStates()[k].goalWeight - before.nodeStates()[k].goalWeight));
        float behind = 0; // how far the weights are from their goals after the frame: they still ease in after the goals have stopped
        for (const auto& n : p->anim->nodeStates()) behind = std::max(behind, std::fabs(n.weight - n.goalWeight));
        const script::Value av = p->obj->get("angles");
        const float yaw = av.isVector() ? av.asVector()[1] : 0.0f;
        const bool turned = it_yaw(lastYaw, c, yaw) > 0.0005f; // the body turns with the gun: its places turn with it
        const auto it = last.find(c);
        if (it != last.end() && poseOf[c] != pose) ++restarts; // the turret animation changed under a gunner who stayed on the gun
        if (it != last.end() && poseOf[c] != pose) { // the step the drawn body makes at that frame: a fire pose that starts at once would pop
            double jump = 0;
            for (size_t k = 0; k < 9; ++k) jump = std::max(jump, double(std::fabs(d[k] - it->second[k])));
            transitionJumps.push_back(jump);
        }
        if (it == last.end() || poseOf[c] != pose) {
            settled[c] = 0;
        } else if (pose != aimPose) {
            ++settled[c];
        } else if (++settled[c] > 20 && sweeping) {
            double jump = 0;
            for (size_t k = 0; k < 9; ++k) jump = std::max(jump, double(std::fabs(d[k] - it->second[k])));
            if (r == 0) edgeJump[c] = jump, innerJumps[c].clear();
            else innerJumps[c].push_back(jump);
            if (r == 3 && innerJumps[c].size() == 3) sweepDev.push_back(std::fabs(edgeJump[c] - (innerJumps[c][0] + innerJumps[c][1] + innerJumps[c][2]) / 3.0));
        } else if (++settled[c] > 80 && goalMove < 1e-6f && !turned) {
            double jump = 0;
            for (size_t k = 0; k < 9; ++k) jump = std::max(jump, double(std::fabs(d[k] - it->second[k])));
            // The goals stand still: the body is at rest once the weights have reached them; until then it eases in (half the
            // distance in every world frame) and is not "still", but smooth.
            (behind < 0.001f ? still : easeOut).push_back(jump);
        }
        last[c] = d;
        poseOf[c] = pose;
    }
};

double maxOf(const std::vector<double>& v) { return v.empty() ? 0.0 : *std::max_element(v.begin(), v.end()); }
double p90(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    return v[size_t(0.9 * double(v.size() - 1))];
}

// A server world with network clients over UDP, and a world that watches as a network client does.
struct Setup {
    World host;
    netgame::WorldGame game;
    net::Server server;
    int64_t now = 1000;
    std::vector<std::unique_ptr<net::GameClient>> clients;
    std::vector<uint32_t> buttons;
    std::vector<float> pitch, yaw;
    World view;
    netgame::RemoteView rv;

    int local = -1; // the listen host's own client (-1: a dedicated server)
    Setup(fs::Vfs& vfs, const char* map, const char* gametype, bool listen = false)
        : host(vfs, map, true), game(nullptr, "", "", 7, 8), server(game, 5), view(vfs, map, true) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = map;
        if (!listen) host.mpSetDedicated();
        host.mpStart(gametype);
        if (listen) {
            local = host.mpConnect("host");
            host.mpBegin(local);
            host.frame();
            host.mpAutoJoin(local);
        }
        game.setWorld(&host, map, gametype, 7);
        game.worldOwnedByHost = true;
        server.commandPlayout = false; // this test runs on a simulated clock
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = map;
        server.info().gametype = gametype;
        if (!server.open(0)) std::cerr << "cannot open a UDP port\n";
        view.mpStartRemote();
    }
    // The index of the new client, or -1.
    int connect(const char* name) {
        auto c = std::make_unique<net::GameClient>();
        c->name = name;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        c->connect(a, now);
        clients.push_back(std::move(c));
        buttons.push_back(0);
        pitch.push_back(0);
        yaw.push_back(0);
        const size_t k = clients.size() - 1;
        for (int i = 0; i < 200 && clients[k]->state() != net::ClientState::Active; ++i) frame();
        return clients[k]->state() == net::ClientState::Active ? int(k) : -1;
    }
    void frame() {
        for (size_t k = 0; k < clients.size(); ++k) {
            net::GameClient& c = *clients[k];
            c.poll(now, 1);
            if (c.state() >= net::ClientState::Primed) {
                const net::UserCmd v = netgame::makeUserCmd(c.commandTime(now), buttons[k], 0.0f, 0.0f, pitch[k], yaw[k], 0);
                const net::ClientSnapshot* ls = c.latest();
                c.sendCommand(ls ? netgame::viewCommand(v, ls->ps) : v, now);
            }
            (void)c.takeServerCommands();
        }
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
        now += 50;
    }
};

// One world frame of everything: the server steps, the watcher (a client of the setup) draws four frames of it. `wanted` are
// the clients whose bodies are measured, in the listen host's world and in the watcher's.
void step(Setup& s, size_t watcher, const std::vector<int>& wanted, Meter& net, Meter& listen) {
    net::GameClient& cl = *s.clients[watcher];
    std::map<int, std::unique_ptr<game::AnimState>> hostBefore, before;
    for (const int c : wanted) {
        if (Entity* p = s.host.mpClientEntity(c); p && p->anim) hostBefore[c] = std::make_unique<game::AnimState>(*p->anim);
        if (Entity* p = s.view.mpClientEntity(netgame::RemoteView::worldSlot(c, cl.clientNum)); p && p->anim)
            before[c] = std::make_unique<game::AnimState>(*p->anim);
    }
    s.frame();
    for (int r = 0; r < 4; ++r)
        for (const int c : wanted)
            if (hostBefore.count(c)) listen.sample(s.host, s.host, c, c, *hostBefore[c], r);
    const net::ClientSnapshot* snap = cl.latest();
    if (!snap || !snap->valid) return;
    for (int r = 0; r < 4; ++r) {
        const net::ClientSnapshot *sa = nullptr, *sb = nullptr;
        float sf = 0;
        // The puppets stand at the drawn time in every drawn frame; the world steps once per 50 ms.
        if (cl.interpolation(cl.drawTime(s.now - 50 + r * 12, 0.0), sa, sb, sf))
            s.view.mpSetRemotePlayers(netgame::RemoteView::players(*sa, *sb, sf, cl.clientNum, cl.configstrings));
        if (r == 0) {
            s.rv.apply(s.view, *snap, cl.configstrings, cl.clientNum, s.view.timeMs());
            s.rv.turretEvents(s.view, *snap, cl.configstrings);
            s.view.frame();
        }
        for (const int c : wanted)
            if (before.count(c)) net.sample(s.view, s.host, netgame::RemoteView::worldSlot(c, cl.clientNum), c, *before[c], r);
    }
}

const char* const kStance[] = {"?", "prone", "crouch", "stand"};
int totalStillNet = 0, totalStillListen = 0, humanRuns = 0;
std::map<std::string, int> stances;

// Gets client `gi` (autojoined) onto gun `gun`, aimed at it, as a player does: walks to the use place and presses use. The gun and
// the gunner's body come back; false when it did not work.
bool mountGunner(Setup& s, int gi, size_t gun, int stanceOverride, Entity*& body, Entity*& t, uint32_t& bits, game::BotTurret& bt) {
    const int gunner = s.clients[size_t(gi)]->clientNum;
    const auto& turrets = s.host.mpBotTurrets();
    if (gun >= turrets.size()) return false; // this map has no such gun
    bt = turrets[gun];
    body = s.host.mpClientEntity(gunner);
    t = nullptr;
    for (const auto& e : s.host.entities())
        if (e->number == bt.entity) t = e.get();
    CHECK(body && t);
    if (!body || !t) return false;
    if (stanceOverride >= 0 && t->turret) t->turret->stance = stanceOverride; // the gun asks for another stance (the weapon's stance field: stand, duck, prone)
    const Vec3 to = t->obj->get("origin").asVector();
    body->obj->set("origin", script::Value(bt.usePos));
    const float dx = to[0] - bt.usePos[0], dy = to[1] - bt.usePos[1], dz = to[2] - (bt.usePos[2] + 60.0f);
    s.yaw[size_t(gi)] = std::atan2(dy, dx) * 180.0f / 3.14159265f;
    s.pitch[size_t(gi)] = -std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * 180.0f / 3.14159265f;
    for (int i = 0; i < 10; ++i) s.frame();
    for (int tries = 0; tries < 20 && !s.host.mpClientOnTurret(gunner); ++tries) {
        s.buttons[size_t(gi)] = game::Button::Activate;
        s.frame();
        s.buttons[size_t(gi)] = 0;
        for (int i = 0; i < 4; ++i) s.frame();
    }
    CHECK(s.host.mpClientOnTurret(gunner));
    if (!s.host.mpClientOnTurret(gunner)) return false;
    int lock = 0;
    s.host.mpClientTurretUse(gunner, bits, lock);
    return true;
}

// A human gunner: a client gets on a gun and holds his aim; idle, then a burst of fire, then idle again. Everything a network
// client and the listen host draw of him is measured.
void runHuman(fs::Vfs& vfs, const char* map, const char* gametype, size_t gun, int stanceOverride = -1) {
    Setup s(vfs, map, gametype);
    const int gi = s.connect("gunner"), wi = s.connect("watcher");
    CHECK(gi >= 0 && wi >= 0);
    if (gi < 0 || wi < 0) return;
    const int gunner = s.clients[size_t(gi)]->clientNum;
    s.host.mpAutoJoin(gunner);
    s.host.mpAutoJoin(s.clients[size_t(wi)]->clientNum);
    for (int i = 0; i < 40; ++i) s.frame();
    Entity *body = nullptr, *t = nullptr;
    uint32_t bits = 0;
    game::BotTurret bt;
    if (!mountGunner(s, gi, gun, stanceOverride, body, t, bits, bt)) return;
    Meter net, listen;
    const std::vector<int> wanted{gunner};
    const float yaw0 = s.yaw[size_t(gi)];
    // Idle, a burst of fire, idle again: the turret animation changes when the burst starts and when it ends, not otherwise.
    int idleRestartsNet = -1, idleRestartsListen = -1;
    for (int i = 0; i < 300; ++i) {
        // A burst of 12 world frames, then single taps right after it (the turret animation flips at once back and forth, the weights
        // of two animations change together), then three more short ones: the way a nervous gunner fires.
        const bool fire = (i >= 150 && i < 162) || i == 163 || i == 165 || i == 168 || i == 230 || i == 236 || (i >= 244 && i < 247);
        s.buttons[size_t(gi)] = fire ? game::Button::Attack : 0;
        if (i >= 226) s.yaw[size_t(gi)] = yaw0 + float(i - 226) * 0.4f; // the gun turns on through the short bursts, as a gunner follows a target
        step(s, size_t(wi), wanted, net, listen);
        if (i == 140) idleRestartsNet = net.restarts, idleRestartsListen = listen.restarts;
    }
    const std::string stance = kStance[(bits >> 8) & 3];
    std::cout << map << " gun " << gun << " (" << stance << ", human gunner): network client " << net.mountedFrames << " gunner frames, " << net.still.size()
              << " still, worst jump " << maxOf(net.still) << ", turret animation changes " << net.restarts << " (aim pose node " << net.aimPose << "/" << listen.aimPose << "); listen host " << listen.mountedFrames
              << " gunner frames, " << listen.still.size() << " still, worst jump " << maxOf(listen.still) << ", changes " << listen.restarts << "\n";
    ++humanRuns;
    ++stances[stance];
    totalStillNet += int(net.still.size());
    totalStillListen += int(listen.still.size());
    // The drawn body of a gunner whose gun stands still does not move (world units; the unfixed pose swung 0.26 at every world frame).
    CHECK(net.still.size() >= 100);
    CHECK(listen.still.size() >= 100);
    CHECK(maxOf(net.still) < 0.05);
    CHECK(maxOf(listen.still) < 0.05);
    // The weights ease in to goals that have stopped (half the way in every world frame): the body goes on moving for a few world
    // frames after the gun came to rest, slowly and without a step.
    CHECK(maxOf(net.easeOut) < 0.1);
    CHECK(maxOf(listen.easeOut) < 0.1);
    // The network client poses the gunner as the host does (the stance of the gun included: the override changes only the host's gun,
    // so the stance has to come over the wire), and the gun it draws is the gun the gunner is on.
    CHECK(net.aimPose == listen.aimPose);
    std::cout << "  at the changes of the turret animation: network client steps";
    for (const double j : net.transitionJumps) std::cout << " " << j;
    std::cout << "; listen host";
    for (const double j : listen.transitionJumps) std::cout << " " << j;
    std::cout << "\n";
    std::cout << "  drawn node weights, largest step into a world frame / inside one: network client " << net.weightEdgeMax << " / " << net.weightInnerMax
              << ", listen host " << listen.weightEdgeMax << " / " << listen.weightInnerMax << "\n";
    CHECK(net.weightEdgeMax <= net.weightInnerMax * 1.5f + 0.02f);
    CHECK(listen.weightEdgeMax <= listen.weightInnerMax * 1.5f + 0.02f);
    // Aim -> fire -> aim for the bursts and nothing else: none in the idle part before the first one, and in pairs. The one-frame taps
    // may merge or split with the frame the server's turn takes a command in (UDP), so their number is not exact.
    CHECK(idleRestartsNet == 0 && idleRestartsListen == 0);
    CHECK(net.restarts >= 8 && net.restarts % 2 == 0);
    CHECK(listen.restarts >= 8 && listen.restarts % 2 == 0);
    // The gunner turns his gun slowly (10 degrees a second) without firing: the body follows evenly, the step into a world frame
    // is like the steps inside it (it was 0.2..0.4 units off with the pose restarting at every world frame).
    Meter sweepNet, sweepListen;
    sweepNet.sweeping = sweepListen.sweeping = true;
    const float sweepYaw0 = s.yaw[size_t(gi)];
    for (int i = 0; i < 80; ++i) {
        s.yaw[size_t(gi)] = sweepYaw0 + float(i) * 0.5f;
        step(s, size_t(wi), wanted, sweepNet, sweepListen);
    }
    std::cout << "  turning the gun: network client " << sweepNet.sweepDev.size() << " frames, uneven by at most " << maxOf(sweepNet.sweepDev) << ", p90 "
              << p90(sweepNet.sweepDev) << "; listen host at most " << maxOf(sweepListen.sweepDev) << ", p90 " << p90(sweepListen.sweepDev) << "\n";
    CHECK(sweepNet.sweepDev.size() >= 40);
    CHECK(p90(sweepNet.sweepDev) < 0.15); // before the fix 0.2 to 0.5 on most guns; the commands reach the server a frame early or late now and then
    CHECK(p90(sweepListen.sweepDev) < 0.15);
    // The barrel the watcher draws points where the host's does.
    {
        const int vs = netgame::RemoteView::worldSlot(gunner, s.clients[size_t(wi)]->clientNum);
        const Entity* vt = s.view.mpTurretOf(vs);
        CHECK(vt && vt->turret && t->turret);
        if (vt && vt->turret && t->turret) {
            CHECK(vt->mapIndex == t->mapIndex);
            CHECK(std::fabs(std::remainder(vt->turret->yaw - t->turret->yaw, 360.0f)) < 1.5f);
        }
    }
    CHECK(s.host.vm().errors().empty());
}

// A bot gunner (not fighting, sweeping its arcs) on the same maps, watched the same way.
void runBot(fs::Vfs& vfs, const char* map, const char* gametype, int gun, int frames, bool fight = false) {
    Setup s(vfs, map, gametype);
    const int wi = s.connect("watcher");
    CHECK(wi >= 0);
    if (wi < 0) return;
    std::vector<int> others;
    for (int i = 0; i < 8; ++i) others.push_back(s.host.mpAddBot());
    Meter net, listen;
    int bot = -1;
    for (int i = 0; i < frames; ++i) {
        if (i == 60) {
            bot = s.host.mpDebugBotMount(gun, 0, fight); // the first bot gets on the gun, and fights or not
            if (bot < 0) return;                         // this map has no such gun
            // The other bots do not fight: shot at, the gunner gets off and may die, and whether one of them gets a line on it
            // in these seconds follows only their walks (on mp_carentan one did once bot lives began without the
            // single-player spawn slide). The gunner itself fights only in the fight run.
            if (!fight)
                for (const int c : others)
                    if (c != bot) s.host.mpBotSetCombat(c, false);
        }
        step(s, size_t(wi), bot < 0 ? std::vector<int>{} : std::vector<int>{bot}, net, listen);
    }
    std::cout << map << " gun " << gun << " (bot gunner): network client " << net.mountedFrames << " gunner frames, " << net.still.size()
              << " still, worst jump " << maxOf(net.still) << ", turret animation changes " << net.restarts << "; listen host " << listen.mountedFrames
              << " gunner frames, worst jump " << maxOf(listen.still) << ", changes " << listen.restarts << "; ease-in tail after the aim stopped: network client "
              << maxOf(net.easeOut) << ", listen host " << maxOf(listen.easeOut) << "\n";
    if (fight) {
        std::cout << "  fighting bot: " << net.restarts << " turret animation changes; steps at them: network client max " << maxOf(net.transitionJumps) << ", p50 "
                  << p90(net.transitionJumps) << " (p90); listen host max " << maxOf(listen.transitionJumps) << "\n";
        CHECK(net.restarts >= 4);
        CHECK(s.host.vm().errors().empty());
        return;
    }
    CHECK(net.mountedFrames > 200);
    CHECK(listen.mountedFrames > 200);
    // Sent by the debug mount: it holds the gun while watched, not for the 12..25 s quiet hold drawn at random.
    CHECK(s.host.mpBot(bot) && s.host.mpBot(bot)->turretHoldMs == 600000);
    CHECK(maxOf(net.easeOut) < 0.1); // the tail of the ease-in after its aim came to rest: smooth, at most a tenth of a unit
    CHECK(maxOf(listen.easeOut) < 0.1);
    CHECK(p90(net.still) < 0.01); // a bot's gun turns by itself: a lone step as its aim comes to rest is no shake
    CHECK(p90(listen.still) < 0.01);
    CHECK(net.restarts == 0);
    CHECK(listen.restarts == 0);
    CHECK(s.host.vm().errors().empty());
}

// A killcam: a client watches the replay of a kill (another client's eyes) while a gunner on a gun stands in the shown frames. The
// drawn body of that gunner in the replay is measured as in the live game, in the listen host's own killcam (the archived frame
// swapped into the world, the body advanced from the archived frame before it) and in a network client's (the server's archived
// entity states). Idle first, then a slow turn of the gun, as in runHuman.
void killStep(Setup& s, size_t watcher, int gunner, Meter& net, Meter& listen) {
    net::GameClient& cl = *s.clients[watcher];
    std::unique_ptr<game::AnimState> before;
    if (Entity* p = s.view.mpClientEntity(netgame::RemoteView::worldSlot(gunner, cl.clientNum)); p && p->anim) before = std::make_unique<game::AnimState>(*p->anim);
    s.frame();
    for (int r = 0; r < 4; ++r) {
        if (!s.host.mpKillcamView(float(r) * 0.25f).active) continue;
        if (!s.host.mpKillcamApply(float(r) * 0.25f)) continue;
        Entity* p = s.host.mpClientEntity(gunner);
        const game::AnimState* pa = p ? s.host.mpKillcamPrevAnim(p->number) : nullptr;
        if (pa) {
            const game::AnimState copy(*pa);
            listen.sample(s.host, s.host, gunner, gunner, copy, r);
        }
        s.host.mpKillcamRestore();
    }
    const net::ClientSnapshot* snap = cl.latest();
    if (!snap || !snap->valid) return;
    for (int r = 0; r < 4; ++r) {
        const net::ClientSnapshot *sa = nullptr, *sb = nullptr;
        float sf = 0;
        if (cl.interpolation(cl.drawTime(s.now - 50 + r * 12, 0.0), sa, sb, sf))
            s.view.mpSetRemotePlayers(netgame::RemoteView::players(*sa, *sb, sf, cl.clientNum, cl.configstrings));
        if (r == 0) {
            s.rv.apply(s.view, *snap, cl.configstrings, cl.clientNum, s.view.timeMs());
            s.rv.turretEvents(s.view, *snap, cl.configstrings);
            s.view.frame();
        }
        if (before) net.sample(s.view, s.host, netgame::RemoteView::worldSlot(gunner, cl.clientNum), gunner, *before, r);
    }
}

void runKillcam(fs::Vfs& vfs, const char* map, size_t gun) {
    Setup s(vfs, map, "dm", true);
    const int gi = s.connect("gunner"), ki = s.connect("killer"), wi = s.connect("viewer");
    CHECK(gi >= 0 && ki >= 0 && wi >= 0);
    if (gi < 0 || ki < 0 || wi < 0) return;
    const int gunner = s.clients[size_t(gi)]->clientNum;
    s.host.mpAutoJoin(gunner);
    s.host.mpAutoJoin(s.clients[size_t(ki)]->clientNum);
    s.host.mpAutoJoin(s.clients[size_t(wi)]->clientNum);
    for (int i = 0; i < 40; ++i) s.frame();
    {
        script::Thread th;
        std::vector<script::Value> args{script::Value(true)};
        script::CallContext c{s.host.vm(), th, script::Value(), std::span<script::Value>(args)};
        s.host.vm().builtin("setarchive")(c);
    }
    Entity *body = nullptr, *t = nullptr;
    uint32_t bits = 0;
    game::BotTurret bt;
    if (!mountGunner(s, gi, gun, -1, body, t, bits, bt)) return;
    const float yaw0 = s.yaw[size_t(gi)];
    // The shown window: 100 world frames idle, 60 turning the gun, all archived.
    const int64_t windowMs = s.host.timeMs();
    for (int i = 0; i < 160; ++i) {
        if (i >= 100) s.yaw[size_t(gi)] = yaw0 + float(i - 100) * 0.5f;
        s.frame();
    }
    Entity* local = s.host.player();
    Entity* killer = s.host.mpClientEntity(s.clients[size_t(ki)]->clientNum);
    Entity* viewer = s.host.mpClientEntity(s.clients[size_t(wi)]->clientNum);
    CHECK(local && killer && viewer);
    if (!local || !killer || !viewer) return;
    const float delay = float(s.host.timeMs() - windowMs + 100) * 0.001f;
    for (Entity* v : {local, viewer}) {
        v->obj->set("sessionstate", script::Value("spectator"));
        v->obj->set("spectatorclient", script::Value(int32_t(killer->number)));
        v->obj->set("archivetime", script::Value(delay));
    }
    Meter net, listen, netSweep, listenSweep;
    netSweep.sweeping = listenSweep.sweeping = true;
    int hostFrames = 0, netFrames = 0;
    for (int i = 0; i < 160; ++i) {
        const bool sweep = i >= 104; // the replay has its own idle: measured from the settled part
        killStep(s, size_t(wi), gunner, sweep ? netSweep : net, sweep ? listenSweep : listen);
        hostFrames += s.host.mpLocalInKillcam();
        const net::ClientSnapshot* sn = s.clients[size_t(wi)]->latest();
        netFrames += sn && sn->valid && (sn->ps.size() >= 252) && (netgame::RemoteView::following(*sn));
    }
    std::cout << map << " gun " << gun << " killcam: listen host " << hostFrames << " frames in it, " << listen.mountedFrames << " gunner frames, " << listen.still.size()
              << " still, worst jump " << maxOf(listen.still) << "; turning: " << listenSweep.sweepDev.size() << " frames, p90 " << p90(listenSweep.sweepDev)
              << "; network client " << netFrames << " snapshots in it, " << net.mountedFrames << " gunner frames, " << net.still.size() << " still, worst jump "
              << maxOf(net.still) << "; turning: " << netSweep.sweepDev.size() << " frames, p90 " << p90(netSweep.sweepDev) << "\n";
    CHECK(hostFrames > 100 && netFrames > 100);
    CHECK(listen.still.size() >= 300 && net.still.size() >= 300);
    CHECK(maxOf(listen.still) < 0.05);
    CHECK(maxOf(net.still) < 0.05);
    CHECK(listenSweep.sweepDev.size() >= 40 && netSweep.sweepDev.size() >= 40);
    CHECK(p90(listenSweep.sweepDev) < 0.1);
    CHECK(p90(netSweep.sweepDev) < 0.1);
    CHECK(s.host.vm().errors().empty());
}

// The guns of a map: how many, and what the map's weapon files make of them.
size_t listGuns(fs::Vfs& vfs, const char* map) {
    World w(vfs, map, true);
    w.mpSetDedicated();
    w.mpStart("dm");
    for (int i = 0; i < 5; ++i) w.frame();
    const auto& bts = w.mpBotTurrets();
    std::cout << map << ": " << bts.size() << " guns";
    for (const auto& bt : bts)
        for (const auto& e : w.entities())
            if (e->number == bt.entity && e->turret) std::cout << " [" << e->turret->weapon << " stance " << e->turret->stance << "]";
    std::cout << "\n";
    return bts.size();
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "IW2_MAIN not set, skipped\n";
        return 0;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    const int frames = std::getenv("IW2_TURRETIDLE_FRAMES") ? std::atoi(std::getenv("IW2_TURRETIDLE_FRAMES")) : 500;
    static const char* const kMaps[] = {"mp_breakout", "mp_brecourt", "mp_burgundy", "mp_carentan", "mp_dawnville", "mp_decoy", "mp_downtown", "mp_farmhouse",
                                        "mp_harbor",   "mp_leningrad", "mp_matmata",  "mp_railyard", "mp_rhine",     "mp_toujane", "mp_trainstation"};
    // Every gun of every map, as the map has it.
    const char* only = std::getenv("IW2_TURRETIDLE_MAP"); // a single map, for a quick look
    if (only && std::string(only) == "bot") { // just the bot run on mp_toujane
        runBot(vfs, "mp_carentan", "tdm", 0, 1200, true);
        runBot(vfs, "mp_toujane", "dm", 0, frames);
        return failures ? 1 : 0;
    }
    if (only && std::string(only) == "killcam") { // just the killcam run
        runKillcam(vfs, "mp_carentan", 0);
        return failures ? 1 : 0;
    }
    for (const char* map : kMaps) {
        if (only && std::string(only) != map) continue;
        const size_t guns = listGuns(vfs, map);
        for (size_t g = 0; g < guns; ++g) runHuman(vfs, map, "dm", g);
    }
    if (!only)
        for (int st = 1; st <= 2; ++st) runHuman(vfs, "mp_carentan", "dm", 0, st); // a duck gun and a prone gun
    if (!only) {
        runKillcam(vfs, "mp_carentan", 0);
        runBot(vfs, "mp_toujane", "dm", 0, frames);
        runBot(vfs, "mp_carentan", "dm", 0, frames);
    }
    std::cout << humanRuns << " human gunners: " << stances["stand"] << " stand, " << stances["crouch"] << " crouch, " << stances["prone"] << " prone guns\n";
    CHECK(humanRuns >= 2);
    if (failures) std::cerr << failures << " failure(s)\n";
    return failures ? 1 : 0;
}
