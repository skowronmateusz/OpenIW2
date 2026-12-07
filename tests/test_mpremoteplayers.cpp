// End to end, headless (docs/spec/mp-players.md "Aiming and the walk of a puppet", docs/spec/net.md section 13): what a
// network client's front end shows of another player. Two network clients on a listen server (mp_toujane, dm): alpha
// aims down the sights, bravo's world shows alpha's puppet walking and holding the aim position, and a puppet that is
// prone does not slow down. Needs IW2_MAIN.
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <set>
#include <memory>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/mpplayers.h"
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
using script::Value;

float getF(const std::vector<uint8_t>& b, int off) {
    float v = 0;
    std::memcpy(&v, b.data() + off, 4);
    return v;
}
int32_t angleShort(float deg) { return int32_t(std::lround(deg * 65536.0f / 360.0f)) & 0xffff; }
float dist3(const game::Vec3& a, const game::Vec3& b) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

int getI(const std::vector<uint8_t>& b, int off) {
    int32_t v = 0;
    std::memcpy(&v, b.data() + off, 4);
    return v;
}

struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::vector<std::unique_ptr<net::GameClient>> clients;
    std::vector<net::UserCmd> cmds;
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
    int connect(const std::string& name) {
        auto c = std::make_unique<net::GameClient>();
        c->name = name;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        c->connect(a, now);
        clients.push_back(std::move(c));
        cmds.emplace_back();
        for (int i = 0; i < 200 && clients.back()->state() != net::ClientState::Active; ++i) frame();
        return clients.back()->state() == net::ClientState::Active ? clients.back()->clientNum : -1;
    }
    void frame() {
        for (size_t i = 0; i < clients.size(); ++i) {
            clients[i]->poll(now, 1);
            if (clients[i]->state() >= net::ClientState::Primed) {
                net::UserCmd c = cmds[i];
                c.serverTime = int(now);
                clients[i]->sendCommand(c, now);
            }
            (void)clients[i]->takeServerCommands();
        }
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
        now += 50;
    }
    // Client i looks along (yaw, pitch) in degrees (the server adds the client's delta_angles to the command).
    void look(size_t i, float yaw, float pitch) {
        cmds[i].angles[1] = angleShort(yaw);
        cmds[i].angles[0] = angleShort(pitch);
        if (const net::ClientSnapshot* s = clients[i]->latest()) {
            const netgame::PsFields f = netgame::readPs(s->ps);
            for (int k = 0; k < 2; ++k) cmds[i].angles[k] = (cmds[i].angles[k] - f.deltaAngles[k]) & 0xffff;
        }
    }
};

// The bullet impact events of a snapshot (eType 10 + 0xb5..0xba): event number -> {shooter, origin, surface}.
struct HitEvent {
    int event = 0, shooter = -1, surface = -1, number = 0, time = 0;
    game::Vec3 at{};
};
std::vector<HitEvent> hitEvents(const net::ClientSnapshot& snap) {
    std::vector<HitEvent> out;
    for (const auto& [number, es] : snap.entities) {
        const int ev = (getI(es, 4) & 0xff) - netgame::kEtEvents;
        if (ev < 0xb5 || ev > 0xba || ev == 0xb8) continue;
        out.push_back({ev, getI(es, 116) & 1023, getI(es, 136) & 0xff, number, getI(es, 84), {getF(es, 24), getF(es, 28), getF(es, 32)}});
    }
    return out;
}

// What bravo's world shows of alpha after the newest snapshot: the puppet's animation input.
const game::MpPlayerInput* puppetInput(Game& g, World& view, netgame::RemoteView& rv, int alpha, int bravo, int& eFlags) {
    const net::ClientSnapshot* snap = g.clients[1]->latest();
    eFlags = -1;
    if (!snap) return nullptr;
    const auto it = snap->entities.find(alpha);
    if (it != snap->entities.end()) eFlags = getI(it->second, 8);
    view.mpSetRemotePlayers(netgame::RemoteView::players(*snap, *snap, 1.0f, bravo));
    rv.playerEvents(view, *snap, g.clients[1]->configstrings, bravo);
    return view.mpPlayerInput(netgame::RemoteView::worldSlot(alpha, bravo));
}

// Alpha shoots at a wall, bravo watches: the impacts, tracers and the shooter's spread arrive as the server's hit events
// (docs/spec/net.md section 13), not from a trace of the client's own along the view.
void shots(fs::Vfs& vfs, Game& g, World& view, netgame::RemoteView& rv, int a, int b) {
    Entity* alpha = g.host.mpClientEntity(a);
    CHECK(alpha != nullptr);
    if (!alpha) return;
    const game::Vec3 o = alpha->obj->get("origin").asVector();
    // A direction with a wall in range: the best of eight yaws.
    float yaw = 0, best = 0;
    for (int k = 0; k < 8; ++k) {
        const float y = float(k) * 45.0f, r = y * float(M_PI) / 180.0f;
        const auto tr = g.host.collision().traceWorld({o[0], o[1], o[2] + 60}, {o[0] + std::cos(r) * 2000, o[1] + std::sin(r) * 2000, o[2] + 60},
                                                      {0, 0, 0}, {0, 0, 0}, game::Contents::BulletMask);
        if (tr.fraction * 2000.0f > best && tr.fraction < 1.0f) {
            best = tr.fraction * 2000.0f;
            yaw = y;
        }
    }
    CHECK(best > 100.0f);
    const float r = yaw * float(M_PI) / 180.0f;
    const game::Vec3 eye{o[0], o[1], o[2] + 60}, ideal = [&] {
        const auto tr = g.host.collision().traceWorld(eye, {eye[0] + std::cos(r) * 8192, eye[1] + std::sin(r) * 8192, eye[2]}, {0, 0, 0}, {0, 0, 0},
                                                      game::Contents::BulletMask);
        return game::Vec3{tr.endPos[0], tr.endPos[1], tr.endPos[2]};
    }();
    g.look(0, yaw, 0.0f);
    for (int i = 0; i < 6; ++i) g.frame();
    // Alpha's own front end: it must not play these events (its prediction made its shots).
    World own(vfs, "mp_toujane", true);
    own.mpStartRemote();
    netgame::RemoteView ownRv;

    std::map<std::pair<int, int>, HitEvent> sent;  // events alpha's shots made, as bravo's snapshots carried them
    std::vector<game::Vec3> impacts;                 // where bravo's world put an impact effect
    int tracers = 0, ownEffects = 0;
    for (int i = 0; i < 120; ++i) {
        g.cmds[0].buttons = int32_t((i / 2) % 2 == 0 ? game::Button::Attack : 0);  // semi-automatic weapons need presses
        g.frame();
        if (const net::ClientSnapshot* s = g.clients[1]->latest(); s && s->valid) {
            for (const HitEvent& h : hitEvents(*s))
                if (h.shooter == a) sent[{h.number, h.time}] = h;
            view.mpSetRemotePlayers(netgame::RemoteView::players(*s, *s, 1.0f, b));
            rv.apply(view, *s, g.clients[1]->configstrings, b, view.timeMs());
            rv.playerEvents(view, *s, g.clients[1]->configstrings, b);
            for (const auto& fx : view.takeFxEvents())
                if (fx.entity < 0 && !fx.looped) impacts.push_back(fx.origin);  // (not the map's looped effects) the impact effects and marks (the muzzle flash is bolted to the shooter)
            for (const auto& t : view.takeTracerEvents()) {
                ++tracers;
                // The tracer ends on the impact and starts at the shooter's muzzle, near its body.
                CHECK(dist3(t.from, alpha->obj->get("origin").asVector()) < 100.0f);
            }
        }
        if (const net::ClientSnapshot* s = g.clients[0]->latest(); s && s->valid) {
            ownRv.apply(own, *s, g.clients[0]->configstrings, a, own.timeMs());
            ownRv.playerEvents(own, *s, g.clients[0]->configstrings, a);
            // The map's looped effects (dust, smoke plumes) are the world's, not an event's: the client's own world plays them too.
            for (const auto& fx : own.takeFxEvents()) ownEffects += !fx.looped;
            ownEffects += int(own.takeTracerEvents().size());
        }
    }
    g.cmds[0].buttons = 0;
    std::cout << "alpha shots made " << sent.size() << " hit events, bravo's world " << impacts.size() << " effects " << tracers << " tracers\n";
    CHECK(sent.size() >= 3);
    CHECK(!impacts.empty());
    CHECK(tracers > 0);
    CHECK(ownEffects == 0);  // alpha's own events are skipped
    // Every effect of bravo's world is at an event's point (the hit events place them), and the shots' spread moved them off the
    // ideal line of the view: at least one impact is more than a unit away from the unspread trace.
    int atEvent = 0, offIdeal = 0;
    for (const game::Vec3& p : impacts) {
        bool match = false;
        for (const auto& [k, h] : sent) match |= dist3(p, h.at) < 0.01f;
        atEvent += match;
    }
    for (const auto& [k, h] : sent) offIdeal += dist3(h.at, ideal) > 1.0f;
    CHECK(atEvent == int(impacts.size()));
    CHECK(offIdeal > 0);
    // The event kind follows the weapon: a bullet that is not a rifle bullet is 0xb6, a rifle bullet 0xb7, a spread weapon 0xb5.
    for (const auto& [k, h] : sent) CHECK(h.event == 0xb5 || h.event == 0xb6 || h.event == 0xb7);
    CHECK(sent.begin() == sent.end() || sent.begin()->second.surface >= 0);
}

// Alpha shoots bravo, charlie watches: everybody but the victim gets the flesh impact (0xb6 / 0xb7 with surface type 7), the victim gets the
// hit event of its own (0xb9 / 0xba) and not the flesh one (the damage code's two events, MP server 0x80fb55d).
void fleshHits(Game& g, int a, int b, int c) {
    Entity* alpha = g.host.mpClientEntity(a);
    Entity* bravo = g.host.mpClientEntity(b);
    CHECK(alpha && bravo);
    if (!alpha || !bravo) return;
    const game::Vec3 o = alpha->obj->get("origin").asVector();
    float yaw = -1;
    for (int k = 0; k < 16 && yaw < 0; ++k) {
        const float y = float(k) * 22.5f, r = y * float(M_PI) / 180.0f;
        const game::Vec3 at{o[0] + std::cos(r) * 100.0f, o[1] + std::sin(r) * 100.0f, o[2]};
        const auto tr = g.host.collision().trace({o[0], o[1], o[2] + 40}, {at[0], at[1], at[2] + 40}, {-16, -16, -16}, {16, 16, 16},
                                                 game::Contents::PlayerClipMask, alpha->number);
        if (tr.fraction < 1 || tr.startSolid) continue;
        bravo->obj->set("origin", Value(at));
        yaw = y;
    }
    CHECK(yaw >= 0);
    if (yaw < 0) return;
    g.look(0, yaw, 0.0f);
    int seenByCharlie = 0, seenByBravo = 0, bravoFlesh = 0, charlieVictimEvents = 0, alphaVictimEvents = 0;
    std::set<std::pair<int, int>> counted;
    for (int i = 0; i < 60 && seenByCharlie < 2; ++i) {
        g.cmds[0].buttons = int32_t((i / 2) % 2 == 0 ? game::Button::Attack : 0);
        g.frame();
        for (size_t who = 0; who < 3; ++who) {
            const net::ClientSnapshot* s = g.clients[who]->latest();
            if (!s || !s->valid) continue;
            for (const HitEvent& h : hitEvents(*s)) {
                if (h.shooter != a || h.surface != 7 || !counted.insert({int(who) * 100000 + h.number, h.time}).second) continue;
                const bool flesh = h.event == 0xb6 || h.event == 0xb7, victimEvent = h.event == 0xb9 || h.event == 0xba;
                if (who == 2) { seenByCharlie += flesh; charlieVictimEvents += victimEvent; }
                if (who == 1) { seenByBravo += victimEvent; bravoFlesh += flesh; }
                if (who == 0) alphaVictimEvents += victimEvent;
            }
        }
    }
    g.cmds[0].buttons = 0;
    std::cout << "flesh: charlie saw " << seenByCharlie << " flesh events, bravo " << seenByBravo << " hit events\n";
    (void)c;
    CHECK(seenByCharlie >= 1);
    CHECK(seenByBravo >= 1);
    CHECK(bravoFlesh == 0);
    CHECK(charlieVictimEvents == 0 && alphaVictimEvents == 0);
}

void run(fs::Vfs& vfs) {
    Game g(vfs);
    g.host.mpAutoJoin(0);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int a = g.connect("alpha");
    const int b = g.connect("bravo");
    const int c = g.connect("charlie");
    CHECK(a > 0 && b > 0 && c > 0 && a != b && b != c);
    if (a <= 0 || b <= 0 || c <= 0) return;
    g.host.mpAutoJoin(a);
    g.host.mpAutoJoin(b);
    g.host.mpAutoJoin(c);
    for (int i = 0; i < 100; ++i) g.frame();

    World view(vfs, "mp_toujane", true);
    view.mpStartRemote();
    netgame::RemoteView rv;
    int flags = 0;

    // Standing and not aiming: the puppet runs and holds the hip position.
    for (int i = 0; i < 6; ++i) g.frame();
    const game::MpPlayerInput* pi = puppetInput(g, view, rv, a, b, flags);
    CHECK(pi != nullptr);
    if (!pi) return;
    CHECK((flags & netgame::kEfAiming) == 0);
    CHECK(!pi->ads && !pi->move.slow);

    // Alpha holds the aim: eFlags 0x40000 (pm_flags 0x40) on its entity, the puppet walks and aims.
    g.cmds[0].buttons = int32_t(game::Button::Ads);
    for (int i = 0; i < 30; ++i) g.frame();
    pi = puppetInput(g, view, rv, a, b, flags);
    CHECK(pi != nullptr);
    CHECK((flags & netgame::kEfAiming) != 0);
    if (pi) CHECK(pi->ads && pi->move.slow);
    // The player state of the server's client agrees (the rule is the server's pm_flags 0x40).
    CHECK(g.host.mpState().clients[size_t(a)].view.adsHeld);

    // The aim released: back to running at the hip.
    g.cmds[0].buttons = 0;
    for (int i = 0; i < 30; ++i) g.frame();
    pi = puppetInput(g, view, rv, a, b, flags);
    CHECK((flags & netgame::kEfAiming) == 0);
    if (pi) CHECK(!pi->ads && !pi->move.slow);

    shots(vfs, g, view, rv, a, b);
    fleshHits(g, a, b, c);
}

} // namespace

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    run(vfs);
    if (failures) std::cerr << failures << " check(s) failed\n";
    return failures ? 1 : 0;
}
