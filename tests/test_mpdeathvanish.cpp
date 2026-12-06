// End to end, headless: a network client never loses sight of a dying player (docs/spec/net.md section 11, "Entities",
// bodies). In the snapshots a player who dies is followed at once by his body; and once the body queue of eight wraps,
// the client's entity of a reused slot is reset for the new body (MP 0x4df100), so the front end does not draw it between
// the old body's place and the new one for the rest of a server frame. Needs IW2_MAIN.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <span>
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
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                                \
        }                                                                              \
    } while (0)

using namespace iw2;
using game::Entity;
using game::World;
using script::Value;

int getI(const std::vector<uint8_t>& es, int off) {
    int32_t v = 0;
    std::memcpy(&v, es.data() + off, 4);
    return v;
}

struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::unique_ptr<net::GameClient> client;
    int64_t now = 1000;

    explicit Game(fs::Vfs& vfs) : host(vfs, "mp_toujane", true), game(nullptr, "", "", 7, 8), server(game, 5) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = "mp_toujane";
        host.mpStart("dm");
        const int local = host.mpConnect("host");
        host.mpBegin(local);
        host.frame();
        game.setWorld(&host, "mp_toujane", "dm", 7);
        game.worldOwnedByHost = true;
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = "mp_toujane";
        server.info().gametype = "dm";
    }
    void frame() {
        if (client) {
            client->poll(now, 1);
            if (client->state() >= net::ClientState::Primed) {
                net::UserCmd c{};
                c.serverTime = int(now);
                client->sendCommand(c, now);
            }
            (void)client->takeServerCommands();
        }
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
        now += 50;
    }
};

// What a snapshot shows of client `who`: 0 nothing, 1 his live entity, 2 his entity flagged dead, 4 a body of his.
int seen(const net::ClientSnapshot& s, int who) {
    int r = 0;
    if (const auto it = s.entities.find(who); it != s.entities.end() && (getI(it->second, 4) & 0xff) == netgame::kEtPlayer)
        r |= (getI(it->second, 8) & netgame::kEfDead) ? 2 : 1;
    for (int n = 64; n < 72; ++n)
        if (const auto it = s.entities.find(n); it != s.entities.end() && (getI(it->second, 4) & 0xff) == netgame::kEtCorpse &&
                                                 (getI(it->second, 144) & 0xff) == who)
            r |= 4;
    return r;
}

void run(fs::Vfs& vfs) {
    auto game = std::make_unique<Game>(vfs);
    std::cerr << "B\n"; // two worlds: on the heap
    Game& g = *game;
    g.host.mpAutoJoin(0);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int bot = g.host.mpAddBot("bot1");
    g.frame();
    g.host.mpBotSetCombat(bot, false);
    g.client = std::make_unique<net::GameClient>();
    g.client->name = "watcher";
    net::NetAddress a;
    net::NetAddress::parse("127.0.0.1:" + std::to_string(g.server.port()), a, 28960);
    g.client->connect(a, g.now);
    for (int i = 0; i < 200 && g.client->state() != net::ClientState::Active; ++i) g.frame();
    CHECK(g.client->state() == net::ClientState::Active);
    if (g.client->state() != net::ClientState::Active) return;

    // The watcher's front end, drawn a few times per server frame as iw2view does: the players from the drawn pair, the
    // bodies from the newest snapshot.
    auto viewWorld = std::make_unique<World>(vfs, "mp_toujane", true);
    World& view = *viewWorld;
    view.mpStartRemote();
    netgame::RemoteView rv;
    const int self = g.client->clientNum;
    int deaths = 0, gaps = 0, reused = 0, sinceDeath = 0, lastMsg = -1;
    std::map<int, std::string> bodyKey; // view entity -> its death animation key ($deathanim)
    bool aliveSeen = false;
    for (int i = 0; i < 1200 && deaths < 11; ++i) {
        // The bot dies (suicide, as any death: CodeCallback_PlayerKilled clones the body), ten times and more, so that the
        // body queue of eight wraps and new bodies take the slots of old ones.
        Entity* b = g.host.mpClientEntity(bot);
        if (b && b->obj->get("sessionstate").toString() == "playing" && ++sinceDeath > 20) {
            script::Thread th;
            std::vector<Value> args;
            script::CallContext cc{g.host.vm(), th, Value(b->obj), std::span<Value>(args)};
            g.host.vm().builtin("suicide")(cc);
            sinceDeath = 0;
            ++deaths;
        }
        g.frame();
        // In the snapshots the dying bot is followed at once by his body: never neither, never only a dead-flagged entity.
        if (const net::ClientSnapshot* s = g.client->latest(); s && s->messageNum != lastMsg) {
            lastMsg = s->messageNum;
            const int v = seen(*s, bot);
            if (aliveSeen && !(v & (1 | 4))) ++gaps;
            CHECK(!((v & 2) && !(v & 4)));
            aliveSeen = aliveSeen || (v & 1);
        }
        for (int k = 0; k < 50; k += 10) {
            const double t = g.client->drawTime(g.now - 50 + k);
            const net::ClientSnapshot *sa = nullptr, *sb = nullptr;
            float frac = 0;
            if (g.client->interpolation(t, sa, sb, frac))
                view.mpSetRemotePlayers(netgame::RemoteView::players(*sa, *sb, frac, self, g.client->configstrings));
            if (const net::ClientSnapshot* l = g.client->latest()) rv.apply(view, *l, g.client->configstrings, self, view.timeMs());
            const std::vector<int> resets = view.takeMpRemoteResets();
            // A body entity of the view that now holds another body (the slot reused) must be reset: the front end then
            // draws it where the new body lies, not between the old body's place and pose and the new one's for the rest
            // of the server frame (the bot vanished at its death there and reappeared).
            for (const auto& e : view.entities()) {
                if (e->obj->removed || e->isPlayer) continue;
                const Value da = e->obj->get("$deathanim");
                if (!da.isDefined()) continue;
                auto [it, fresh] = bodyKey.try_emplace(e->number, da.toString());
                if (!fresh && it->second != da.toString()) {
                    ++reused;
                    CHECK(std::find(resets.begin(), resets.end(), e->number) != resets.end());
                    it->second = da.toString();
                } else if (fresh) {
                    CHECK(std::find(resets.begin(), resets.end(), e->number) == resets.end()); // a new entity has no past
                }
            }
            if (k == 0) view.frame();
        }
    }
    CHECK(deaths >= 11);
    CHECK(gaps == 0);
    CHECK(reused >= 2); // the queue wrapped: the case of the report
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
    else std::cout << "mpdeathvanish: ok\n";
    return failures ? 1 : 0;
}
