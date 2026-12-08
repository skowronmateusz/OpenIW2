// End to end, headless (docs/spec/mp-hud.md "Crosshair names"): a network client of a team deathmatch that aims at a teammate has the
// teammate in its crosshair trace and the name is shown; an enemy is never named. Needs IW2_MAIN.
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/mphud.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/server.h"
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
        host.mpStart("tdm");
        const int local = host.mpConnect("host");
        host.mpBegin(local);
        host.frame();
        game.setWorld(&host, kMap, "tdm", 7);
        game.worldOwnedByHost = true;
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = kMap;
        server.info().gametype = "tdm";
    }
    void step() {
        for (auto& c : clients) {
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

void run(fs::Vfs& vfs) {
    Game g(vfs);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    Client* alpha = g.connect("alpha");
    Client* bravo = g.connect("bravo");
    CHECK(alpha && bravo);
    if (!alpha || !bravo) return;
    const int hostClient = g.host.mpLocalClient();
    g.host.mpAutoJoin(alpha->self, "", "allies");
    g.host.mpAutoJoin(bravo->self, "", "allies");
    g.host.mpAutoJoin(hostClient, "", "axis");
    g.run(60);
    Entity* ea = g.host.mpClientEntity(alpha->self);
    Entity* eb = g.host.mpClientEntity(bravo->self);
    Entity* eh = g.host.mpClientEntity(hostClient);
    CHECK(ea && eb && eh);
    if (!ea || !eb || !eh) return;
    CHECK(ea->obj->get("sessionteam").toString() == "allies" && eb->obj->get("sessionteam").toString() == "allies");
    CHECK(eh->obj->get("sessionteam").toString() == "axis");

    World view(vfs, kMap, true);
    view.mpStartRemote();
    netgame::RemoteView rv;
    const int me = alpha->self;
    const auto sync = [&] {
        g.run(6);
        const net::ClientSnapshot* snap = alpha->net->latest();
        CHECK(snap != nullptr);
        if (!snap) return false;
        rv.apply(view, *snap, alpha->net->configstrings, me, view.timeMs());
        // The front end puts the local player entity at the predicted origin each frame (main_loop_world).
        view.setPlayerOrigin({psFloat(*snap, 20), psFloat(*snap, 24), psFloat(*snap, 28)}, {0, 0, 0});
        view.mpSetRemotePlayers(netgame::RemoteView::players(*snap, *snap, 1.0f, me, alpha->net->configstrings));
        return true;
    };
    // The teammate stands in front of the local player; the enemy stands a little to the other side.
    const auto o = ea->obj->get("origin").asVector();
    if (!sync()) return; // the puppets are placed (and linked) where the spawns are
    eb->obj->set("origin", Value(script::Vec3{o[0], o[1] + 120.0f, o[2]}));
    eh->obj->set("origin", Value(script::Vec3{o[0] + 120.0f, o[1], o[2]}));
    if (!sync()) return;
    const auto traced = [&](const Entity* target) {
        const auto t = target->obj->get("origin").asVector();
        const net::ClientSnapshot* snap = alpha->net->latest();
        const float eye[3] = {psFloat(*snap, 20), psFloat(*snap, 24), psFloat(*snap, 28) + 60.0f};
        const float d[3] = {t[0] - eye[0], t[1] - eye[1], t[2] + 40.0f - eye[2]};
        const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        return view.mpCrosshairClient({eye[0], eye[1], eye[2]}, {d[0] / len, d[1] / len, d[2] / len});
    };
    const int slotB = netgame::RemoteView::worldSlot(bravo->self, me);
    const int slotH = netgame::RemoteView::worldSlot(hostClient, me);
    CHECK(view.mpLocalTeam() == 2);
    CHECK(view.mpTeamOf(view.mpClientEntity(slotB)) == 2 && view.mpTeamOf(view.mpClientEntity(slotH)) == 1);
    // The trace finds the teammate in front of the crosshair, and it is a name to draw.
    CHECK(traced(eb) == slotB);
    CHECK(game::mpCrosshairNameVisible(view.mpLocalTeam(), view.mpTeamOf(view.mpClientEntity(slotB))));
    // The enemy is traced as well but never named.
    CHECK(!game::mpCrosshairNameVisible(view.mpLocalTeam(), view.mpTeamOf(view.mpClientEntity(slotH))));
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
    else std::cout << "mpcrosshair_names: ok\n";
    return failures ? 1 : 0;
}
