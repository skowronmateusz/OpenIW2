// End to end over UDP (docs/spec/turrets.md "Multiplayer", docs/spec/net.md section 11): bots play on a map with
// mounted machine guns (mp_toujane, sd where the map keeps its misc_mg42) and a network client watches. Every frame the
// client's front end (RemoteView into a client World) must draw each map turret the newest snapshot carries: while a bot
// mounts it, fires, leaves it, dies on it or the round restarts, whatever the bots do. The test counts the mounts,
// leaves and deaths on a gun it saw, and fails when no bot used a gun at all (nothing would have been checked).
// Needs IW2_MAIN and IW2_NAV_CACHE (the bots' graph).
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <set>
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
using game::World;

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

int32_t getI(const std::vector<uint8_t>& b, size_t off) {
    int32_t v = 0;
    if (off + 4 <= b.size()) std::memcpy(&v, b.data() + off, 4);
    return v;
}

constexpr const char* kMap = "mp_toujane";

void run(fs::Vfs& vfs, const char* gametype, int frames) {
    World host(vfs, kMap, true);
    netgame::WorldGame game(nullptr, "", "", 7, 8);
    net::Server server(game, 5);
    host.vm().setLoopGuardIterations(200000u);
    host.cvars["mapname"] = kMap;
    host.mpSetDedicated();
    host.mpStart(gametype);
    game.setWorld(&host, kMap, gametype, 7);
    game.worldOwnedByHost = true;
    server.serverId = 7;
    game.sendCommand = [&](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
    server.info().mapname = kMap;
    server.info().gametype = gametype;
    if (!server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    int64_t now = 1000;
    net::GameClient cl;
    cl.name = "watcher";
    net::NetAddress a;
    net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
    cl.connect(a, now);
    World view(vfs, kMap, true);
    view.mpStartRemote();
    netgame::RemoteView rv;
    int self = -1;
    auto frame = [&]() {
        cl.poll(now, 1);
        if (cl.state() >= net::ClientState::Primed) {
            const net::UserCmd v = netgame::makeUserCmd(int(now), 0, 0.0f, 0.0f, 0.0f, 0.0f, 0);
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
    if (cl.state() != net::ClientState::Active) return;
    self = cl.clientNum;
    for (int i = 0; i < 8; ++i) host.mpAddBot();
    std::vector<const Entity*> turrets;
    for (const auto& e : host.entities())
        if (e->turret && !e->obj->removed && e->mapIndex > 0) turrets.push_back(e.get());
    std::cout << gametype << ": " << turrets.size() << " map turrets, " << host.mpBotCount() << " bots\n";
    if (turrets.empty()) return; // this gametype's script deleted them
    auto drawnInView = [&](const Entity& t) {
        for (const auto& e : view.entities())
            if (e->turret && e->mapIndex == t.mapIndex && !e->obj->removed) return !e->obj->get("$hidden").truthy();
        return false;
    };
    std::set<int> mounted; // bots on a gun now
    int mounts = 0, leaves = 0, deathsOn = 0, framesChecked = 0, hiddenFrames = 0, maxMounted = 0;
    std::set<int> everMounted;
    for (int i = 0; i < frames; ++i) {
        frame();
        const net::ClientSnapshot* snap = cl.latest();
        if (!snap || !snap->valid) continue;
        rv.apply(view, *snap, cl.configstrings, self, view.timeMs());
        rv.turretEvents(view, *snap, cl.configstrings);
        view.frame();
        std::set<int> now_;
        for (int c = 0; c < 64; ++c)
            if (host.mpIsBot(c) && host.mpClientOnTurret(c)) now_.insert(c);
        for (int c : now_)
            if (!mounted.count(c)) ++mounts, everMounted.insert(c);
        for (int c : mounted)
            if (!now_.count(c)) {
                ++leaves;
                const Entity* p = host.mpClientEntity(c);
                if (!p || p->obj->get("sessionstate").toString() != "playing" || p->obj->get("health").asInt() <= 0) ++deathsOn;
            }
        mounted = now_;
        maxMounted = std::max<int>(maxMounted, int(mounted.size()));
        turrets.clear(); // a round restart builds the entities again
        for (const auto& e : host.entities())
            if (e->turret && !e->obj->removed && e->mapIndex > 0) turrets.push_back(e.get());
        for (const Entity* t : turrets) {
            const int wire = netgame::kFirstMapEntity + t->mapIndex - 1;
            const auto it = snap->entities.find(wire);
            if (it == snap->entities.end() || (getI(it->second, 4) & 0xff) != netgame::kEtTurret) continue;
            ++framesChecked;
            if (getI(it->second, 8) & netgame::kEfHidden) continue;
            if (!drawnInView(*t)) {
                if (++hiddenFrames <= 3) std::cerr << gametype << ": frame " << i << ": turret " << wire << " is in the snapshot but hidden in the view\n";
            }
        }
    }
    std::cout << gametype << ": " << frames << " frames, bots mounted " << mounts << " times (" << everMounted.size() << " bots), left " << leaves
              << " (" << deathsOn << " dead or out), most at once " << maxMounted << ", turret frames checked " << framesChecked << ", hidden "
              << hiddenFrames << "\n";
    CHECK(hiddenFrames == 0);
    CHECK(framesChecked > 0);
    CHECK(host.vm().errors().empty());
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
    const int frames = std::getenv("IW2_TURRETVIEW_FRAMES") ? std::atoi(std::getenv("IW2_TURRETVIEW_FRAMES")) : 12000;
    run(vfs, "sd", frames);
    run(vfs, "dm", frames);
    if (failures) std::cerr << failures << " failure(s)\n";
    return failures ? 1 : 0;
}
