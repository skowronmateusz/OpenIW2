// End to end, headless (docs/spec/mp-spectate.md "Controls of a spectator"): a spectator looks around with the mouse, flies and
// cycles through the players it follows with the fire buttons, as the listen host's own client and as a network client.
// Needs IW2_MAIN.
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
#include "net/netfields.h"
#include "net/playerstate.h"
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
using game::Entity;
using game::World;
using script::Value;

constexpr const char* kMap = "mp_toujane";

float psFloat(const net::ClientSnapshot& s, size_t off) {
    float f = 0;
    std::memcpy(&f, s.ps.data() + off, 4);
    return f;
}
int psInt(const net::ClientSnapshot& s, size_t off) {
    int32_t v = 0;
    std::memcpy(&v, s.ps.data() + off, 4);
    return v;
}

struct Client {
    std::unique_ptr<net::GameClient> net;
    int self = -1;
    net::UserCmd cmd;
};

struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::vector<std::unique_ptr<Client>> clients;
    int64_t now = 1000;

    explicit Game(fs::Vfs& v) : host(v, kMap, true), game(nullptr, "", "", 7, 8), server(game, 5) {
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
    void step() {
        for (auto& c : clients) {
            // The command goes first: poll's keep-alive would send an idle one with the same time, which the server runs instead.
            if (c->net->state() >= net::ClientState::Primed) {
                net::UserCmd cmd = c->cmd;
                cmd.serverTime = c->net->commandTime(now);
                c->net->sendCommand(cmd, now);
            }
            c->net->poll(now, 1);
            (void)c->net->takeServerCommands();
        }
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
        now += 50;
    }
    void run(int frames) {
        for (int i = 0; i < frames; ++i) step();
    }
    Client* connect(const std::string& name) {
        auto c = std::make_unique<Client>();
        c->net = std::make_unique<net::GameClient>();
        c->net->name = name;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        c->net->connect(a, now);
        clients.push_back(std::move(c));
        Client* cl = clients.back().get();
        for (int i = 0; i < 200 && cl->net->state() != net::ClientState::Active; ++i) step();
        if (cl->net->state() != net::ClientState::Active) return nullptr;
        cl->self = cl->net->clientNum;
        return cl;
    }
};

void joinSpectator(World& w, int client) {
    w.mpMenuResponse(client, w.vm().game()->get("menu_team").toString(), "spectator");
}

constexpr int kPmfFollow = 0x400000;
constexpr int32_t kAds = int32_t(game::Button::Ads);
constexpr int32_t kMelee = int32_t(game::Button::Melee);
int angle16(float deg) { return int(std::lround(deg * 65536.0f / 360.0f)) & 0xffff; }

// What the spectator's newest snapshot shows.
struct Shown {
    int pmType = -1, pmFlags = 0, clientNum = -1, health = -1;
    float origin[3] = {0, 0, 0};
};
Shown shown(Client& c) {
    Shown s;
    if (const net::ClientSnapshot* snap = c.net->latest()) {
        s.pmType = psInt(*snap, 4);
        s.pmFlags = psInt(*snap, 12);
        s.clientNum = psInt(*snap, 204);
        s.health = psInt(*snap, 300);
        for (int k = 0; k < 3; ++k) s.origin[k] = psFloat(*snap, 20 + 4 * size_t(k));
    }
    return s;
}
// The command angles that show the view (pitch, yaw) once the server adds the player state's delta_angles, as the front end sends them.
void look(Client& c, float pitch, float yaw) {
    int delta[3] = {0, 0, 0};
    if (const net::ClientSnapshot* snap = c.net->latest()) {
        const netgame::PsFields f = netgame::readPs(snap->ps);
        for (int k = 0; k < 3; ++k) delta[k] = f.deltaAngles[k];
    }
    c.cmd.angles[0] = (angle16(pitch) - delta[0]) & 0xffff;
    c.cmd.angles[1] = (angle16(yaw) - delta[1]) & 0xffff;
}
// One press of `buttons` (down for three server frames, up for three).
Shown press(Game& g, Client& c, int32_t buttons) {
    c.cmd.buttons = buttons;
    g.run(3);
    c.cmd.buttons = 0;
    g.run(3);
    return shown(c);
}

// A newClientHudElem of client `owner`, told apart by its x.
script::ObjectPtr clientElem(World& w, int owner, float x, bool archived) {
    script::Thread t;
    std::vector<Value> args{Value(w.mpClientEntity(owner)->obj)};
    script::CallContext cc{w.vm(), t, Value(), std::span<Value>(args)};
    const Value h = w.vm().builtin("newclienthudelem")(cc);
    h.asObject()->set("x", Value(x));
    h.asObject()->set("archived", Value(int32_t(archived ? 1 : 0)));
    return h.asObject();
}

void run(fs::Vfs& vfs) {
    Game g(vfs);
    g.host.mpAutoJoin(0);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    Client* alpha = g.connect("alpha");
    Client* bravo = g.connect("bravo");
    Client* carol = g.connect("carol");
    CHECK(alpha && bravo && carol);
    if (!alpha || !bravo || !carol) return;
    g.host.mpAutoJoin(alpha->self);
    g.host.mpAutoJoin(bravo->self);
    g.host.mpAutoJoin(carol->self);
    g.run(60);
    const int hostClient = g.host.mpLocalClient();

    // A network spectator: the server's state for it is a spectator's (movement type 4, health 0), which the front end must not
    // take for a dead player (netViewDead), and it looks around with the mouse and flies with the keys.
    joinSpectator(g.host, alpha->self);
    g.run(10);
    {
        const Shown s = press(g, *alpha, 0);
        CHECK(s.pmType == 4 && s.clientNum == alpha->self);
        CHECK(!netgame::netViewDead(s.health, s.pmType, s.pmFlags));
        CHECK(netgame::netViewDead(0, 6, 0) && netgame::netViewDead(0, 0, 0)); // a dead player still is
        // Mouse look: the command's angles are the view the server keeps.
        for (const float yaw : {90.0f, 200.0f}) {
            look(*alpha, 20.0f, yaw);
            g.run(4);
            const net::ClientSnapshot* snap = alpha->net->latest();
            CHECK(snap != nullptr);
            if (!snap) continue;
            const float py = psFloat(*snap, 236), pp = psFloat(*snap, 232);
            CHECK(std::fabs(std::remainder(py - yaw, 360.0f)) < 0.1f && std::fabs(pp - 20.0f) < 0.1f);
        }
        // Free fly along the view: forward at pitch 0 moves the spectator in the yaw's direction.
        look(*alpha, 0.0f, 90.0f);
        const Shown a0 = press(g, *alpha, 0);
        alpha->cmd.forwardmove = 127;
        g.run(10);
        alpha->cmd.forwardmove = 0;
        g.run(2);
        const Shown a1 = shown(*alpha);
        const float dy = a1.origin[1] - a0.origin[1], dx = a1.origin[0] - a0.origin[0];
        CHECK(dy > 100.0f && std::fabs(dx) < dy * 0.2f);
    }

    // Attack cycles forward through the players, the aim button back; the snapshot carries the followed client's state.
    {
        std::vector<int> seen;
        for (int i = 0; i < 4; ++i) {
            const Shown s = press(g, *alpha, int32_t(game::Button::Attack));
            std::cout << "attack " << i << ": follows " << g.host.mpFollowing(alpha->self) << " pmType " << s.pmType << " flags " << s.pmFlags
                      << " client " << s.clientNum << " health " << s.health << "\n";
            CHECK(g.host.mpFollowing(alpha->self) >= 0);
            CHECK(s.pmType == 0 && (s.pmFlags & kPmfFollow) && s.clientNum == g.host.mpFollowing(alpha->self) && s.clientNum != alpha->self);
            CHECK(s.health > 0 && !netgame::netViewDead(s.health, s.pmType, s.pmFlags));
            if (const Entity* t = g.host.mpClientEntity(s.clientNum)) {
                const auto o = t->obj->get("origin").asVector();
                CHECK(std::fabs(s.origin[0] - o[0]) < 1.0f && std::fabs(s.origin[1] - o[1]) < 1.0f);
            }
            // The followed client's own body is not drawn: its first-person view is the camera (the same rule as the local player's
            // body). The other players still are.
            if (const net::ClientSnapshot* snap = alpha->net->latest()) {
                const auto players = netgame::RemoteView::players(*snap, *snap, 1.0f, alpha->self, alpha->net->configstrings);
                int followedBodies = 0, others = 0;
                for (const auto& p : players) {
                    if (p.client == netgame::RemoteView::worldSlot(s.clientNum, alpha->self)) ++followedBodies;
                    else ++others;
                }
                CHECK(followedBodies == 0);
                CHECK(others >= 2);
                // A live follow is not a killcam (docs/spec/mp-hud.md "How the client knows it is in a killcam"): the sent
                // frameDeltaTime is 0, and the followed view is not a replay.
                int32_t delta = -1;
                if (snap->ps.size() >= size_t(netgame::kPsFrameDeltaTime) + 4) std::memcpy(&delta, snap->ps.data() + netgame::kPsFrameDeltaTime, 4);
                CHECK(delta == 0 && netgame::RemoteView::following(*snap) && !netgame::RemoteView::killcam(*snap));
                const auto view = netgame::RemoteView{}.killcamView(*snap, *snap, 1.0f, alpha->net->configstrings, 0);
                CHECK(view.active && !view.replay);
            }
            seen.push_back(s.clientNum);
        }
        // The other three players in turn (the spectator itself is skipped), a full round returning to the first.
        CHECK(seen[0] != seen[1] && seen[1] != seen[2] && seen[0] != seen[2] && seen[3] == seen[0]);
        const Shown back = press(g, *alpha, kAds);
        CHECK(back.clientNum == seen[2] && (back.pmFlags & kPmfFollow));
        // Following, the spectator's own commands do not fly it.
        const int follow = g.host.mpFollowing(alpha->self);
        alpha->cmd.forwardmove = 127;
        g.run(10);
        alpha->cmd.forwardmove = 0;
        CHECK(g.host.mpFollowing(alpha->self) == follow);
        // The HUD elements of a follower (docs/spec/mp-hud.md "What a follower sees of the HUD elements"): the followed client's
        // archived ones (in the part at +0x1728), and the spectator's own ones that have `archived` false (at +0x7a8).
        {
            const auto theirs = clientElem(g.host, follow, 4001.0f, true), mine = clientElem(g.host, alpha->self, 4002.0f, true),
                       plain = clientElem(g.host, alpha->self, 4003.0f, false);
            g.run(3);
            auto has = [&](int base, float x) {
                const net::ClientSnapshot* snap = alpha->net->latest();
                for (int i = 0; snap && i < net::kPsHudElemCount; ++i) {
                    const size_t at = size_t(base + i * net::kHudElemSize);
                    if (psInt(*snap, at) != 0 && psFloat(*snap, at + 4) == x) return true;
                }
                return false;
            };
            CHECK(has(net::kPsArchivalHudElemsOffset, 4001.0f));
            CHECK(!has(net::kPsArchivalHudElemsOffset, 4002.0f) && !has(net::kPsHudElemsOffset, 4002.0f));
            CHECK(has(net::kPsHudElemsOffset, 4003.0f));
            for (const auto& h : {theirs, mine, plain}) h->set("$owner", script::Value(int32_t(-2))); // nobody's from here on
        }
        // Leaving the follow (button 4): the spectator is free again, near the followed client's eye.
        const Shown free = press(g, *alpha, kMelee);
        CHECK(g.host.mpFollowing(alpha->self) == -1);
        CHECK(free.pmType == 4 && free.clientNum == alpha->self && !(free.pmFlags & kPmfFollow));
        if (const Entity* t = g.host.mpClientEntity(follow)) {
            const auto o = t->obj->get("origin").asVector();
            const float dx = free.origin[0] - o[0], dy = free.origin[1] - o[1];
            CHECK(std::sqrt(dx * dx + dy * dy) < 41.0f);
        }
    }

    // The listen host's own client: a fire press cycles, as the front end's command carries it.
    joinSpectator(g.host, hostClient);
    g.run(10);
    CHECK(g.host.mpSessionState(hostClient) == 2);
    {
        std::vector<int> seen;
        for (int i = 0; i < 3; ++i) {
            World::PlayerCommand pc;
            pc.buttons = game::Button::Attack;
            g.host.setPlayerCommand(pc);
            g.step();
            pc.buttons = 0;
            g.host.setPlayerCommand(pc);
            g.step();
            seen.push_back(g.host.mpFollowing(hostClient));
        }
        CHECK(seen[0] >= 0 && seen[1] >= 0 && seen[2] >= 0 && seen[0] != seen[1] && seen[1] != seen[2]);
        World::PlayerCommand pc;
        pc.buttons = kAds;
        g.host.setPlayerCommand(pc);
        g.step();
        CHECK(g.host.mpFollowing(hostClient) == seen[1]);
        // The host draws the same elements as a network follower is sent: the followed client's archived ones, its own
        // others (World::mpHudElemsLocal).
        const auto theirs = clientElem(g.host, seen[1], 4001.0f, true), mine = clientElem(g.host, hostClient, 4002.0f, true),
                   plain = clientElem(g.host, hostClient, 4003.0f, false);
        const auto drawn = g.host.mpHudElemsLocal();
        auto has = [&](const script::ObjectPtr& h) { return std::find(drawn.begin(), drawn.end(), h) != drawn.end(); };
        CHECK(has(theirs));
        CHECK(!has(mine));
        CHECK(has(plain));
    }
    for (const auto& e : g.host.vm().errors()) std::cerr << "script error: " << e << "\n";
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
    run(vfs);
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "mpspectate_follow: ok\n";
    return failures ? 1 : 0;
}
