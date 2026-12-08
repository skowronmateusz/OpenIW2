// End to end, headless (docs/spec/mp-chat.md "Quick messages", docs/spec/net.md section 13 "Script sound events"): a network client
// sends a quick message (the V menu's script menu response "mr <serverId> quickcommands 1") on a tdm server, and the gametype script
// plays the voice with playSound on the speaker. The server turns that into a script sound event (a temporary event entity, event
// 0xb3) in every client's snapshots: the speaker's own front end, a team mate's and the other team's play the alias of the speaker's
// nation at the speaker's position, once each, and the listen host plays it too. The alias was never played before, so it is not in the
// gamestate: the event also carries the sound configstring change. A message inside the 2 s spam delay is silent. Listen and
// dedicated server. Needs IW2_MAIN.
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "fs/vfs.h"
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
using game::Entity;
using game::World;

constexpr const char* kMap = "mp_toujane";

game::Vec3 origin(const Entity* e) { return e ? e->obj->get("origin").asVector() : game::Vec3{0, 0, 0}; }

struct Heard {
    std::string alias;
    bool positional = false;
    game::Vec3 at{};
};

// One network client with the front end's pieces: a remote World, its RemoteView and what its World played.
struct Client {
    std::unique_ptr<net::GameClient> net;
    std::unique_ptr<World> view;
    netgame::RemoteView rv;
    std::vector<Heard> heard;
    int self = -1;
};

struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::vector<std::unique_ptr<Client>> clients;
    std::vector<Heard> hostHeard;
    int64_t now = 1000;
    fs::Vfs& vfs;

    Game(fs::Vfs& v, bool listen) : host(v, kMap, true), game(nullptr, "", "", 7, 8), server(game, 5), vfs(v) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = kMap;
        if (!listen) host.mpSetDedicated();
        host.mpStart("tdm");
        if (listen) {
            const int local = host.mpConnect("host");
            host.mpBegin(local);
            host.frame();
            host.mpAutoJoin(local, {}, "axis");
        }
        host.playSound = [this](const std::string& played, const game::Vec3* at, float*, int) {
            const std::string alias = played.substr(0, played.find('#')); // without the variant stamp (audio::soundVariantName)
            hostHeard.push_back({alias, at != nullptr, at ? *at : game::Vec3{0, 0, 0}});
            return 0;
        };
        game.setWorld(&host, kMap, "tdm", 7);
        game.worldOwnedByHost = true;
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = kMap;
        server.info().gametype = "tdm";
    }
    int connect(const std::string& name) {
        auto c = std::make_unique<Client>();
        c->net = std::make_unique<net::GameClient>();
        c->net->name = name;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        c->net->connect(a, now);
        clients.push_back(std::move(c));
        Client& cl = *clients.back();
        for (int i = 0; i < 200 && cl.net->state() != net::ClientState::Active; ++i) frame();
        if (cl.net->state() != net::ClientState::Active) return -1;
        cl.self = cl.net->clientNum;
        cl.view = std::make_unique<World>(vfs, kMap, true);
        cl.view->mpStartRemote();
        Client* p = &cl;
        cl.view->playSound = [p](const std::string& played, const game::Vec3* at, float*, int) {
            const std::string alias = played.substr(0, played.find('#')); // without the variant stamp (audio::soundVariantName)
            p->heard.push_back({alias, at != nullptr, at ? *at : game::Vec3{0, 0, 0}});
            return 0;
        };
        return cl.self;
    }
    // One server frame (50 ms) with the clients' commands and their front ends applying the newest snapshot.
    void frame() {
        for (auto& c : clients) {
            c->net->poll(now, 1);
            if (c->net->state() >= net::ClientState::Primed) {
                const net::UserCmd v = netgame::makeUserCmd(int(now), 0, 0.0f, 0.0f, 0.0f, 0.0f, 0);
                const net::ClientSnapshot* ls = c->net->latest();
                c->net->sendCommand(ls ? netgame::viewCommand(v, ls->ps) : v, now);
            }
            (void)c->net->takeServerCommands();
        }
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
        for (auto& c : clients)
            if (c->view && c->net->latest() && c->net->latest()->valid)
                c->rv.apply(*c->view, *c->net->latest(), c->net->configstrings, c->self, c->view->timeMs());
        now += 50;
    }
};

std::string tagOf(const std::string& nation) {
    return nation == "german" ? "GE" : nation == "russian" ? "RU" : nation == "british" ? "UK" : "US";
}

bool inGamestate(const Client& c, const std::string& alias) {
    for (int i = 0; i < netgame::kSoundConfigstringCount; ++i) {
        const auto it = c.net->configstrings.find(netgame::kSoundConfigstrings + i);
        if (it != c.net->configstrings.end() && it->second == alias) return true;
    }
    return false;
}

void run(fs::Vfs& vfs, bool listen) {
    const char* label = listen ? "listen" : "dedicated";
    std::cout << "-- " << label << "\n";
    Game g(vfs, listen);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int a = g.connect("alpha"), b = g.connect("beta"), d = g.connect("delta");
    CHECK(a >= 0 && b >= 0 && d >= 0);
    if (a < 0 || b < 0 || d < 0) return;
    g.host.mpAutoJoin(a, {}, "axis");
    g.host.mpAutoJoin(b, {}, "axis");
    g.host.mpAutoJoin(d, {}, "allies");
    for (int i = 0; i < 40; ++i) g.frame();
    Entity* alpha = g.host.mpClientEntity(a);
    CHECK(alpha && alpha->obj->get("sessionstate").toString() == "playing");
    if (!alpha || alpha->obj->get("sessionstate").toString() != "playing") return;
    const std::string alias = tagOf(g.host.vm().game()->get("axis").toString()) + "_mp_cmd_followme";
    CHECK(!inGamestate(*g.clients[0], alias));

    for (auto& c : g.clients) c->heard.clear();
    g.hostHeard.clear();
    g.clients[0]->net->addReliableCommand("mr 7 quickcommands 1");
    for (int i = 0; i < 12; ++i) g.frame();
    const game::Vec3 at = origin(alpha);

    // Every client, the speaker's own and the other team's included, plays the alias once, at the speaker's (truncated) position.
    for (size_t i = 0; i < g.clients.size(); ++i) {
        const auto& h = g.clients[i]->heard;
        std::cout << label << ": client " << i << " heard " << h.size() << (h.empty() ? "" : " " + h[0].alias) << "\n";
        CHECK(h.size() == 1);
        if (h.size() != 1) continue;
        CHECK(h[0].alias == alias);
        CHECK(h[0].positional);
        CHECK(std::fabs(h[0].at[0] - std::trunc(at[0])) < 1.0f && std::fabs(h[0].at[1] - std::trunc(at[1])) < 1.0f &&
              std::fabs(h[0].at[2] - std::trunc(at[2])) < 1.0f);
        CHECK(inGamestate(*g.clients[i], alias)); // the configstring change came with the event
    }
    // The listen host (the local client of the server's process) plays it as well; a dedicated server has no client of its own but runs
    // the same playSound call (its front end plays nothing).
    CHECK(g.hostHeard.size() == 1 && g.hostHeard[0].alias == alias);

    // A second message inside the 2 s spam delay is silent; after it the statement is heard by all.
    for (auto& c : g.clients) c->heard.clear();
    g.clients[0]->net->addReliableCommand("mr 7 quickstatements 1");
    for (int i = 0; i < 6; ++i) g.frame();
    for (const auto& c : g.clients) CHECK(c->heard.empty());
    for (int i = 0; i < 40; ++i) g.frame();
    g.clients[0]->net->addReliableCommand("mr 7 quickstatements 1");
    for (int i = 0; i < 12; ++i) g.frame();
    for (const auto& c : g.clients) {
        CHECK(c->heard.size() == 1);
        if (c->heard.size() == 1) CHECK(c->heard[0].alias.rfind(tagOf(g.host.vm().game()->get("axis").toString()) + "_mp_stm_", 0) == 0);
    }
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
    run(vfs, true);
    run(vfs, false);
    return failures ? 1 : 0;
}
