// Map entities placed late in a long map entity list (docs/spec/net.md section 11, "Map entities late in the map list"), end to
// end. A map entity is numbered 71 + its place in the map's entity list while that stays below the first event entity; later
// ones take a free number. A network client has to find its own copy of such an entity from the snapshot all the same: the
// copy is shown and solid at the place the snapshot says, not hidden and replaced by a second, loose model that has no
// collision. Maps and gametypes are started as a dedicated server with a UDP client; for each script model and script brush
// model past the range that the server sends, the client's world must have the map's own entity bound to it. Needs IW2_MAIN
// and IW2_NAV_CACHE.
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "fs/vfs.h"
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

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

int getI(const std::vector<uint8_t>& v, int off) {
    int x;
    std::memcpy(&x, v.data() + off, 4);
    return x;
}
float getF(const std::vector<uint8_t>& v, int off) {
    float x;
    std::memcpy(&x, v.data() + off, 4);
    return x;
}

struct Counts {
    int past = 0, sent = 0, bound = 0, unbound = 0, solidLost = 0;
};

// One map and gametype: the entities past the range that the server sends, and whether the client's world binds them.
Counts run(fs::Vfs& vfs, const char* map, const char* gametype) {
    Counts out;
    game::World host(vfs, map, true), view(vfs, map, true);
    host.vm().setLoopGuardIterations(200000u);
    host.cvars["mapname"] = map;
    host.mpSetDedicated();
    host.mpStart(gametype);
    netgame::WorldGame game(nullptr, "", "", 7, 8);
    net::Server server(game, 5);
    game.setWorld(&host, map, gametype, 7);
    game.worldOwnedByHost = true;
    server.commandPlayout = false;
    server.serverId = 7;
    game.sendCommand = [&](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
    server.info().mapname = map;
    server.info().gametype = gametype;
    if (!server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return out;
    }
    view.mpStartRemote();
    net::GameClient cl;
    cl.name = "watcher";
    net::NetAddress a;
    net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
    int64_t now = 1000;
    cl.connect(a, now);
    netgame::RemoteView rv;
    auto frame = [&]() {
        cl.poll(now, 1);
        if (cl.state() >= net::ClientState::Primed) {
            const net::UserCmd v = netgame::makeUserCmd(cl.commandTime(now), 0, 0.0f, 0.0f, 0.0f, 0.0f, 0);
            const net::ClientSnapshot* ls = cl.latest();
            cl.sendCommand(ls ? netgame::viewCommand(v, ls->ps) : v, now);
        }
        (void)cl.takeServerCommands();
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
        now += 50;
    };
    for (int i = 0; i < 200 && cl.state() != net::ClientState::Active; ++i) frame();
    CHECK(cl.state() == net::ClientState::Active);
    if (cl.state() != net::ClientState::Active) return out;
    host.mpAutoJoin(cl.clientNum);
    for (int i = 0; i < 60; ++i) frame();
    const net::ClientSnapshot* snap = cl.latest();
    CHECK(snap && snap->valid);
    if (!snap || !snap->valid) return out;
    rv.apply(view, *snap, cl.configstrings, cl.clientNum, view.timeMs());
    view.frame();
    for (const auto& se : host.entities()) {
        if (se->mapIndex <= 0 || se->obj->removed || se->isPlayer) continue;
        if (netgame::kFirstMapEntity + se->mapIndex - 1 < netgame::kFirstEventEntity) continue;
        if (se->classname != "script_model" && se->classname != "script_brushmodel") continue;
        const script::Value mo = se->obj->get("model"), ov = se->obj->get("origin");
        if (!mo.isString() || mo.asString().empty() || !ov.isVector()) continue;
        ++out.past;
        const bool brush = mo.asString()[0] == '*';
        // Is it in the snapshot? Found by what it is and where it stands (its wire number is the server's business).
        bool sent = false;
        for (const auto& [wire, es] : snap->entities) {
            if (wire < netgame::kFirstMapEntity || wire >= 1022) continue;
            if (brush ? getI(es, 156) != 0xffffff || getI(es, 140) != std::atoi(mo.asString().c_str() + 1) : getI(es, 140) <= 0) continue;
            if (!brush) {
                const auto it = cl.configstrings.find(netgame::kModelConfigstrings + getI(es, 140) - 1);
                if (it == cl.configstrings.end() || it->second != mo.asString()) continue;
            }
            const auto o = ov.asVector();
            if (std::fabs(getF(es, 24) - o[0]) < 1.0f && std::fabs(getF(es, 28) - o[1]) < 1.0f && std::fabs(getF(es, 32) - o[2]) < 1.0f) sent = true;
        }
        if (!sent) continue;
        ++out.sent;
        // The client's copy of the same map entity.
        Entity* ce = nullptr;
        for (const auto& e : view.entities())
            if (e->mapIndex == se->mapIndex && !e->obj->removed) ce = e.get();
        CHECK(ce != nullptr);
        if (!ce) continue;
        if (ce->obj->get("$netabsent").truthy()) {
            ++out.unbound;
            std::cerr << map << " " << gametype << ": " << se->classname << " " << mo.asString() << " place " << se->mapIndex
                      << " is sent but the client's copy is hidden as absent\n";
        } else {
            ++out.bound;
            const script::Value co = ce->obj->get("origin");
            const auto o = ov.asVector();
            CHECK(co.isVector());
            if (co.isVector()) CHECK(std::fabs(co.asVector()[0] - o[0]) < 1.0f && std::fabs(co.asVector()[1] - o[1]) < 1.0f && std::fabs(co.asVector()[2] - o[2]) < 1.0f);
            if (brush && ce->obj->get("$notsolid").truthy()) ++out.solidLost;
        }
    }
    return out;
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
    // All 15 multiplayer maps with every gametype that keeps map objects: a census of the entity lists showed entities past the
    // range on mp_brecourt, mp_burgundy, mp_farmhouse and mp_rhine (what the gametype script deletes depends on the gametype).
    const struct {
        const char* map;
        std::vector<const char*> gts;
    } cases[] = {{"mp_brecourt", {"dm", "tdm", "ctf", "sd", "hq"}}, {"mp_burgundy", {"dm", "sd", "hq"}}, {"mp_farmhouse", {"dm", "tdm", "sd", "ctf"}},
                 {"mp_rhine", {"dm", "sd", "ctf"}}, {"mp_breakout", {"dm"}}, {"mp_carentan", {"dm"}}, {"mp_trainstation", {"dm", "ctf"}},
                 {"mp_toujane", {"dm"}}, {"mp_matmata", {"dm"}}, {"mp_dawnville", {"dm"}}, {"mp_decoy", {"dm"}}, {"mp_downtown", {"dm"}},
                 {"mp_harbor", {"dm"}}, {"mp_leningrad", {"dm"}}, {"mp_railyard", {"dm"}}};
    int sentTotal = 0;
    for (const auto& c : cases)
        for (const char* g : c.gts) {
            const Counts n = run(vfs, c.map, g);
            std::cout << c.map << " " << g << ": past the range " << n.past << ", sent " << n.sent << ", bound " << n.bound << ", unbound " << n.unbound
                      << ", brush models not solid " << n.solidLost << "\n";
            CHECK(n.unbound == 0);
            CHECK(n.solidLost == 0);
            sentTotal += n.sent;
        }
    // The maps do have such entities in the snapshots: the test would pass vacuously otherwise.
    CHECK(sentTotal >= 40);
    std::cout << (failures ? "FAILED" : "all passed") << ", " << sentTotal << " entities past the range checked\n";
    return failures ? 1 : 0;
}
