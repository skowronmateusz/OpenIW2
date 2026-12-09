// End to end, headless (docs/spec/mp-hud.md "The live world and the killcam"): a killcam shows and plays what happened in the
// replayed moment and nothing of the live world. The replayed span is quiet here (nobody moves, fires or dies in it), and while the
// killcam runs the live world is loud: a grenade bounces and explodes, a player fires, a script plays a sound and an effect, a
// player dies (obituary, body, death icon). The viewer must then hear and see none of it, and what the archive keeps of it must
// not come late after the killcam either. The server commands are the exception, as in the original: a print and a
// playLocalSound reach the viewer while it watches. Both for a network client (the whole client side of the front end is run:
// server commands, the snapshot, the trajectories and missile events, the players' events, the followed view's events) and for
// the listen server's own player. Needs IW2_MAIN.
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <algorithm>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/mpkillcam.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/oob.h"
#include "net/server.h"
#include "netgame/netmove.h"
#include "netgame/remoteview.h"
#include "netgame/worldgame.h"
#include "script/vm.h"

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

constexpr const char* kMap = "mp_carentan";
constexpr const char* kGrenade = "frag_grenade_american_mp";

game::Vec3 origin(const Entity* e) { return e ? e->obj->get("origin").asVector() : game::Vec3{0, 0, 0}; }
Value call(World& w, const std::string& fn, std::vector<Value> args, Value self = Value()) {
    script::Thread t;
    script::CallContext c{w.vm(), t, self, std::span<Value>(args)};
    return w.vm().builtin(fn)(c);
}

// What one viewer (a world with a front end's ears and eyes) was given.
struct Seen {
    std::vector<std::string> sounds;     // every alias played
    std::vector<std::pair<std::string, int>> started; // ... with its voice handle
    std::vector<int> stopped;            // the voices stopped
    bool wasStopped(int h) const { return std::find(stopped.begin(), stopped.end(), h) != stopped.end(); }
    std::vector<std::string> effects;    // every effect of an event (not the map's looped ones, not a seed)
    std::vector<std::string> seeds;      // the effects of a killcam's seed (aged)
    int tracers = 0, obituaries = 0, shakes = 0, resets = 0;
    std::vector<std::string> prints, localSounds; // the server commands (a network client)
    void clear() { *this = Seen{}; }
    int count(const std::string& part) const {
        int n = 0;
        for (const std::string& s : sounds) n += s.find(part) != std::string::npos;
        return n;
    }
    int fxCount(const std::string& part) const {
        int n = 0;
        for (const std::string& s : effects) n += s.find(part) != std::string::npos;
        return n;
    }
    void take(World& w) {
        if (w.takeFxReset()) ++resets;
        for (const auto& fx : w.takeFxEvents()) {
            if (fx.looped) continue;
            (fx.ageMs > 0 || fx.marksOnly ? seeds : effects).push_back(fx.path);
        }
        tracers += int(w.takeTracerEvents().size());
        shakes += int(w.takeShakeEvents().size());
        obituaries += int(w.takeMpObituaries().size());
    }
    void print(const char* label) const {
        std::cout << label << ": " << sounds.size() << " sounds [";
        for (const std::string& s : sounds) std::cout << s << " ";
        std::cout << "], " << effects.size() << " effects, " << seeds.size() << " seeded, " << tracers << " tracers, " << obituaries << " obituaries, " << shakes << " shakes, "
                  << resets << " resets, prints " << prints.size() << ", local sounds " << localSounds.size() << "\n";
    }
};

// A network client with the client side of the front end (apps/iw2view: the server commands, the newest snapshot, the
// trajectories and missile events of the drawn time, the players' and turrets' events of the drawn pair, the followed view's).
struct Client {
    std::unique_ptr<net::GameClient> net;
    std::unique_ptr<World> view;
    netgame::RemoteView rv;
    Seen seen;
    int self = -1;
    bool following = false;
    std::vector<script::ObjectPtr> hud; // the HUD elements of the newest snapshot
    std::vector<World::RemotePlayer> players; // the puppets of the drawn pair

    void frame(int64_t now) {
        for (const std::string& sc : net->takeServerCommands()) {
            const auto tok = net::tokenize(sc);
            if (tok.empty() || tok[0].size() != 1 || !view) continue;
            const char letter = tok[0][0];
            if (letter == 's' && tok.size() >= 2) {
                const auto cs = net->configstrings.find(netgame::kSoundConfigstrings - 1 + std::atoi(tok[1].c_str()));
                if (cs != net->configstrings.end()) {
                    seen.localSounds.push_back(cs->second);
                    view->mpRemoteLocalSound(cs->second);
                }
            } else if ((letter == 'e' || letter == 'f' || letter == 'c' || letter == 'g') && tok.size() >= 2) {
                seen.prints.push_back(tok[1]);
            }
        }
        if (!view) return;
        const net::ClientSnapshot *a = nullptr, *b = nullptr;
        float frac = 0;
        const bool pair = net->interpolation(net->renderTime(now), a, b, frac);
        if (pair) {
            players = netgame::RemoteView::players(*a, *b, frac, self, net->configstrings);
            view->mpSetRemotePlayers(players);
        }
        if (const net::ClientSnapshot* last = net->latest(); last && last->valid) {
            following = netgame::RemoteView::following(*last);
            rv.apply(*view, *last, net->configstrings, self, view->timeMs());
            if (pair) {
                const int t = net->renderTime(now) - netgame::RemoteView::trajectoryDelayMs(net->snapshotIntervalMs());
                const auto snaps = net->snapshotsFrom(t);
                netgame::RemoteView::placeTrajectories(*view, snaps, t);
                rv.missileEvents(*view, snaps);
                rv.turretEvents(*view, *b, net->configstrings);
                rv.playerEvents(*view, *b, net->configstrings, self);
            }
            rv.followEvents(*view, *last, net->configstrings, view->timeMs());
            hud = view->hudElems();
        }
        view->frame();
        seen.take(*view);
    }
    // The compass ping bit of server client `client`'s puppet (-1: no such puppet).
    int pinged(int client) const {
        for (const World::RemotePlayer& p : players)
            if (p.client == netgame::RemoteView::worldSlot(client, self)) return p.pinged ? 1 : 0;
        return -1;
    }
    int bodies() const {
        int n = 0;
        for (const auto& e : view->entities()) n += !e->obj->removed && e->obj->get("$deathanim").isDefined();
        return n;
    }
    int hudShaders(const std::string& shader) const {
        int n = 0;
        for (const auto& h : hud) n += h->get("$shader").toString() == shader;
        return n;
    }
};

struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::vector<std::unique_ptr<Client>> clients;
    Seen hostSeen;
    int nextHandle = 1;
    int64_t now = 1000;
    fs::Vfs& vfs;

    Game(fs::Vfs& v, const char* gametype) : host(v, kMap, true), game(nullptr, "", "", 7, 8), server(game, 5), vfs(v) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = kMap;
        host.mpStart(gametype);
        const int local = host.mpConnect("host");
        host.mpBegin(local);
        host.frame();
        host.playSound = [this](const std::string& alias, const game::Vec3*, float*, int) {
            hostSeen.sounds.push_back(alias);
            hostSeen.started.push_back({alias, nextHandle});
            return nextHandle++;
        };
        host.stopSound = [this](int h) { hostSeen.stopped.push_back(h); };
        game.setWorld(&host, kMap, gametype, 7);
        game.worldOwnedByHost = true;
        server.serverId = 7;
        game.sendCommand = [this](int slot, const std::string& text) { server.sendServerCommand(slot, text); };
        server.info().mapname = kMap;
        server.info().gametype = gametype;
    }
    void step() {
        for (auto& c : clients) {
            c->net->poll(now, 1);
            if (c->net->state() >= net::ClientState::Primed) {
                net::UserCmd cmd;
                cmd.serverTime = c->net->commandTime(now);
                c->net->sendCommand(cmd, now);
            }
            c->frame(now);
        }
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
        hostSeen.take(host);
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
        cl->view = std::make_unique<World>(vfs, kMap, true);
        cl->view->mpStartRemote();
        cl->view->playSound = [this, cl](const std::string& alias, const game::Vec3*, float*, int) {
            cl->seen.sounds.push_back(alias);
            cl->seen.started.push_back({alias, nextHandle});
            return nextHandle++;
        };
        cl->view->stopSound = [cl](int h) { cl->seen.stopped.push_back(h); };
        return cl;
    }
    void clearSeen() {
        hostSeen.clear();
        for (auto& c : clients) c->seen.clear();
    }
};

void startKillcam(Entity& victim, Entity& killer, float seconds) {
    victim.obj->set("sessionstate", Value("spectator"));
    victim.obj->set("spectatorclient", Value(int32_t(killer.number)));
    victim.obj->set("archivetime", Value(seconds));
}
void endKillcam(Entity& victim) {
    victim.obj->set("sessionstate", Value("playing"));
    victim.obj->set("spectatorclient", Value(int32_t(-1)));
    victim.obj->set("archivetime", Value(0.0f));
}

Entity* liveGrenade(World& w) {
    for (const auto& e : w.entities())
        if (!e->obj->removed && e->grenade) return e.get();
    return nullptr;
}

// The loud live world: `actor` throws a grenade that bounces and explodes, takes a step, fires, a script plays a sound, an effect
// and an earthquake on it, it "kills" `other` (obituary, body, a death icon for everybody and a HUD element that is not archived),
// and the server prints and plays a local sound to `viewer`. Runs `frames` server frames.
struct Loud {
    int bounces = 0;
    bool exploded = false;
    int64_t startMs = 0;
    script::ObjectPtr icon, plain; // the death icon (archived, the default) and the element with archived false
};
// The sound categories of the loud span: the explosion, the grenade's bounce, a step, the shot, a script sound.
const std::vector<std::string> kCategories = {"grenade_explode", "grenade_bounce", "step_run", "_fire", "weap_m1garand_ping", "bullet_small", "gear_rattle"};
constexpr int kStepEvent = 6; // a run step on concrete (src/game/playerevents.cpp)

Loud loudLive(Game& g, Entity& actor, int actorClient, Entity& other, Entity& viewer, int frames) {
    Loud out;
    World& w = g.host;
    out.startMs = w.timeMs();
    for (Entity* e : {&actor, &other, &viewer}) e->obj->set("health", Value(int32_t(1000000))); // the grenade kills nobody here
    const game::Vec3 o = origin(&actor);
    const game::Vec3 eye{o[0], o[1], o[2] + 60.0f};
    // A grenade thrown up a little, with a short fuse: it lands, bounces and explodes within the run.
    w.clientThrowGrenade(actor, kGrenade, eye, {-30.0f, actor.obj->get("angles").asVector()[1], 0.0f}, {0, 0, 0}, 1500);
    Entity* gren = liveGrenade(w);
    CHECK(gren != nullptr);
    for (int i = 0; i < frames; ++i) {
        if (i == 2) { // a step, as a mover raises it: into the entity's event ring and to the listen host's ears
            w.mpPushClientEvent(actorClient, kStepEvent, std::string());
            w.otherPlayerMoveEventSound(actor, kStepEvent);
        }
        if (i == 4) w.clientFire(actor, eye, {0, 0, -1}); // into the ground: fire sound, impact, tracer
        if (i == 6) {
            call(w, "playsound", {Value("weap_m1garand_ping")}, Value(actor.obj));
            call(w, "playfx", {call(w, "loadfx", {Value("fx/explosions/large_vehicle_explosion.efx")}), Value(o)});
            call(w, "earthquake", {Value(0.5f), Value(1.0f), Value(o), Value(100000.0f)});
        }
        if (i == 8) {
            call(w, "obituary", {Value(other.obj), Value(actor.obj), Value(kGrenade), Value("MOD_GRENADE_SPLASH")});
            call(w, "cloneplayer", {Value(int32_t(2000))}, Value(other.obj));
            for (const bool archived : {true, false}) {
                const Value icon = call(w, "newhudelem", {});
                icon.asObject()->set("x", Value(100.0f));
                icon.asObject()->set("y", Value(100.0f));
                if (!archived) icon.asObject()->set("archived", Value(false));
                call(w, "setshader", {Value("headicon_dead"), Value(int32_t(7)), Value(int32_t(7))}, icon);
                (archived ? out.icon : out.plain) = icon.asObject();
            }
            call(w, "iprintln", {Value("live print")}, Value(viewer.obj));
            call(w, "playlocalsound", {Value("MP_hit_alert")}, Value(viewer.obj));
        }
        if (i == 10) w.clientMelee(actor, eye, {89.0f, 0.0f, 0.0f}); // a blow into the ground
        if (i == 12) { // a grenade goes off in the hand (without its damage: nobody dies here)
            actor.obj->set("$godmode", Value(true));
            w.clientGrenadeInHand(actor, eye, std::string());
            actor.obj->set("$godmode", Value(false));
        }
        if (gren && !gren->obj->removed && gren->grenade) out.bounces = int(gren->grenade->bounceEvents.size());
        g.step();
        if (gren && gren->obj->removed) out.exploded = true;
    }
    return out;
}

// Nothing of the live world: every sound heard was a server command's (`allowed`), every effect one of the map's own (`mapFx`),
// no tracer, no kill feed line, no shake.
void checkNothingLive(const char* label, const Seen& s, const std::set<std::string>& allowed, const std::set<std::string>& mapFx) {
    for (const std::string& a : s.sounds)
        if (!allowed.count(a)) {
            std::cerr << label << ": a live sound in the killcam: " << a << "\n";
            ++failures;
        }
    for (const std::string& e : s.effects)
        if (!mapFx.count(e)) {
            std::cerr << label << ": a live effect in the killcam: " << e << "\n";
            ++failures;
        }
    CHECK(s.tracers == 0);
    CHECK(s.obituaries == 0);
    CHECK(s.shakes == 0);
}

// The replay of the loud span: each of its events once, and still no kill feed line. `local`: the listen host's own killcam,
// which also has the melee blow's sound and the grenade that went off in a hand (a network client gets neither, live or
// replayed: docs/spec/mp-hud.md "The live world and the killcam", open points).
void checkReplay(const char* label, const Seen& s, const Loud& l, bool local = false) {
    std::cout << label << ": the replay plays " << s.count("grenade_explode") << " explosion(s), " << s.count("grenade_bounce") << " of " << l.bounces
              << " bounce(s), " << s.count("weap_m1garand_ping") << " script sound(s), " << s.count("step_run") << " step(s), " << s.count("_fire")
              << " shot(s), " << s.fxCount("large_vehicle_explosion") << " script effect(s), " << s.obituaries << " obituaries\n";
    CHECK(s.count("grenade_explode") == (local ? 2 : 1));
    if (local) {
        CHECK(s.count("grenade_explode_default") >= 1); // the one in the hand
        CHECK(s.count("melee_hit") == 1);
    }
    CHECK(s.count("grenade_bounce") == l.bounces);
    CHECK(s.count("weap_m1garand_ping") == 1);
    CHECK(s.count("step_run") == 1);
    CHECK(s.count("_fire") == 1);
    CHECK(s.count("_plr") == 0); // nobody but the followed client is heard as the own view (and it does nothing here)
    CHECK(s.fxCount("large_vehicle_explosion") == 1);
    CHECK(s.obituaries == 0);
}

// The replay's voices end with the killcam (docs/spec/mp-hud.md "Script sounds in the killcam"): every sound of each category the
// replay started (`replayed`, taken before the killcam ended) is stopped in `after` (the time from the end on), and nothing else is.
void checkVoicesStopped(const char* label, const Seen& replayed, const Seen& after, const std::vector<std::string>& categories) {
    std::set<int> replayHandles;
    for (const auto& [alias, h] : replayed.started) replayHandles.insert(h);
    for (const std::string& cat : categories) {
        int n = 0;
        for (const auto& [alias, h] : replayed.started)
            if (alias.find(cat) != std::string::npos) {
                ++n;
                if (!after.wasStopped(h)) {
                    std::cerr << label << ": " << alias << " (" << cat << ") keeps sounding after the killcam\n";
                    ++failures;
                }
            }
        if (n == 0) {
            std::cerr << label << ": the replay played no " << cat << "\n";
            ++failures;
        }
    }
    for (const int h : after.stopped)
        if (!replayHandles.count(h)) {
            std::cerr << label << ": a voice that was not the replay's was stopped (" << h << ")\n";
            ++failures;
        }
}

bool drawn(const World& w, const script::ObjectPtr& elem) {
    for (const auto& h : w.mpHudElemsLocal())
        if (h->id == elem->id) return true;
    return false;
}

void run(fs::Vfs& vfs) {
    Game g(vfs, "dm");
    g.host.mpAutoJoin(0);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    Client* alpha = g.connect("alpha");
    Client* bravo = g.connect("bravo");
    CHECK(alpha && bravo);
    if (!alpha || !bravo) return;
    g.host.mpAutoJoin(alpha->self);
    g.host.mpAutoJoin(bravo->self);
    g.run(60);
    call(g.host, "setarchive", {Value(true)});
    call(g.host, "precacheshader", {Value("headicon_dead")});
    Entity* a = g.host.mpClientEntity(alpha->self);
    Entity* b = g.host.mpClientEntity(bravo->self);
    Entity* h = g.host.player();
    CHECK(a && b && h);
    if (!a || !b || !h) return;
    const int hostClient = g.host.mpLocalClient();
    const std::string hostWeapon = h->obj->get("$weapon").toString();
    CHECK(!hostWeapon.empty());
    // An icon that is there in every shown frame (made before the replayed span).
    const Value oldIcon = call(g.host, "newhudelem", {});
    call(g.host, "setshader", {Value("headicon_dead"), Value(int32_t(7)), Value(int32_t(7))}, oldIcon);

    // --- A network client's killcam: alpha watches bravo's quiet seconds while the host is loud. ---
    {
        g.clearSeen();
        g.run(200); // 10 quiet seconds: the replayed span
        const std::set<std::string> mapFx(alpha->seen.effects.begin(), alpha->seen.effects.end());
        g.clearSeen();
        g.run(20);
        CHECK(alpha->seen.sounds.empty());
        startKillcam(*a, *b, 6.0f);
        g.run(6);
        CHECK(alpha->following);
        CHECK(alpha->hudShaders("headicon_dead") == 1);
        const int bodiesBefore = alpha->bodies();
        g.clearSeen();
        const Loud l = loudLive(g, *h, hostClient, *b, *a, 60); // 3 s of the killcam
        CHECK(l.exploded);
        CHECK(l.bounces >= 1);
        CHECK(alpha->following);
        alpha->seen.print("net, in the killcam");
        // The live client next to it got all of it (the scenario is loud).
        CHECK(bravo->seen.count("grenade_explode") == 1 && bravo->seen.count("grenade_bounce") == l.bounces && bravo->seen.count("step_run") == 1);
        CHECK(bravo->seen.count("weap_m1garand_ping") == 1 && bravo->seen.obituaries == 1 && bravo->seen.tracers >= 1);
        checkNothingLive("net", alpha->seen, {alpha->seen.localSounds.begin(), alpha->seen.localSounds.end()}, mapFx);
        // The server commands are live: the print and the local sound reached the viewer.
        CHECK(alpha->seen.prints.size() == 1);
        CHECK(std::count(alpha->seen.localSounds.begin(), alpha->seen.localSounds.end(), "MP_hit_alert") == 1);
        // The body of the live kill is not in the replay; of the HUD elements made now the archived one (a death icon) is not
        // drawn, the one that is not archived (the viewer's own current part) is.
        CHECK(alpha->bodies() == bodiesBefore);
        CHECK(alpha->hudShaders("headicon_dead") == 2);
        // A compass ping now (pingPlayer, the quick messages' ping): the live client sees it on the host's puppet, the puppet
        // of the replayed frame has none.
        call(g.host, "pingplayer", {}, Value(h->obj));
        g.run(4);
        CHECK(bravo->pinged(hostClient) == 1);
        CHECK(alpha->pinged(hostClient) == 0);
        // A second grenade that still lives when the killcam ends: its bounces of the killcam's time are not heard late.
        const game::Vec3 ho = origin(h);
        g.host.clientThrowGrenade(*h, kGrenade, {ho[0], ho[1], ho[2] + 60.0f}, {60.0f, 0.0f, 0.0f}, {0, 0, 0}, 6000);
        Entity* second = liveGrenade(g.host);
        CHECK(second != nullptr);
        g.run(30);
        const int bouncesInKillcam = second && second->grenade ? int(second->grenade->bounceEvents.size()) : 0;
        CHECK(bouncesInKillcam >= 1);
        CHECK(alpha->seen.count("grenade_bounce") == 0);
        {
            // The live sounds of the killcam's time (the viewer's own local sound, a server command) are not the replay's: not stopped.
            const Seen live = alpha->seen;
            CHECK(live.count("MP_hit_alert") == 1);
            g.clearSeen();
            endKillcam(*a);
            g.run(20);
            for (const auto& [alias, h] : live.started) CHECK(!alpha->seen.wasStopped(h));
            CHECK(alpha->seen.stopped.empty());
        }
        CHECK(!alpha->following);
        const int bouncesAfter = second && second->grenade && !second->obj->removed ? int(second->grenade->bounceEvents.size()) : bouncesInKillcam;
        alpha->seen.print("net, after the killcam");
        CHECK(alpha->seen.count("grenade_bounce") == bouncesAfter - bouncesInKillcam);
        CHECK(alpha->seen.count("grenade_explode") == 0 && alpha->seen.count("weap_m1garand_ping") == 0 && alpha->seen.count("step_run") == 0);
        CHECK(alpha->seen.obituaries == 0);
        g.run(120); // the second grenade is gone

        // The other way round: a killcam over the loud span plays each of its events once.
        const float back = float(g.host.timeMs() - l.startMs) * 0.001f + 0.5f;
        startKillcam(*a, *b, back);
        g.run(4);
        g.clearSeen();
        g.run(52); // up to the end of the loud span (the second grenade is thrown after it)
        CHECK(alpha->following);
        checkReplay("net", alpha->seen, l);
        CHECK(alpha->seen.tracers >= 1);
        CHECK(alpha->hudShaders("headicon_dead") == 3); // the death icon exists in the shown frames by now
        {
            const Seen replayed = alpha->seen;
            alpha->seen.stopped.clear();
            endKillcam(*a);
            g.run(40);
            checkVoicesStopped("net", replayed, alpha->seen, kCategories);
        }

        // The viewer's own seconds in its own killcam (the usual case: the killer looked at it): its body is a puppet of the replay
        // like the others, so its shot, its step and its grenade play there (live, its own client predicts them).
        g.run(60);
        const Loud own = loudLive(g, *a, alpha->self, *b, *a, 60);
        CHECK(own.exploded && own.bounces >= 1);
        g.run(20);
        startKillcam(*a, *b, float(g.host.timeMs() - own.startMs) * 0.001f + 0.5f);
        g.run(4);
        g.clearSeen();
        g.run(52);
        CHECK(alpha->following);
        checkReplay("net, the own body", alpha->seen, own);
        CHECK(alpha->seen.tracers >= 1);
        {
            const Seen replayed = alpha->seen;
            alpha->seen.stopped.clear();
            endKillcam(*a);
            g.run(40);
            checkVoicesStopped("net, the own body", replayed, alpha->seen, kCategories);
        }
    }
    // --- The listen server's own player: the host watches bravo's quiet seconds while alpha is loud. ---
    {
        g.clearSeen();
        g.run(200);
        const std::set<std::string> mapFx(g.hostSeen.effects.begin(), g.hostSeen.effects.end());
        g.clearSeen();
        g.run(20);
        CHECK(g.hostSeen.sounds.empty());
        startKillcam(*h, *b, 6.0f);
        g.run(6);
        CHECK(g.host.mpLocalInKillcam());
        g.clearSeen();
        const Loud l = loudLive(g, *a, alpha->self, *b, *h, 60);
        CHECK(l.exploded);
        CHECK(l.bounces >= 1);
        CHECK(g.host.mpLocalInKillcam());
        g.hostSeen.print("local, in the killcam");
        checkNothingLive("local", g.hostSeen, {"MP_hit_alert"}, mapFx);
        CHECK(g.hostSeen.count("MP_hit_alert") == 1); // playLocalSound is a server command: live
        CHECK(l.icon && !drawn(g.host, l.icon));
        CHECK(l.plain && drawn(g.host, l.plain));
        {
            const Seen live = g.hostSeen;
            g.hostSeen.stopped.clear();
            endKillcam(*h);
            g.run(20);
            for (const auto& [alias, hd] : live.started) CHECK(!g.hostSeen.wasStopped(hd)); // the live sounds of the killcam's time sound on
            g.clearSeen();
        }
        CHECK(g.hostSeen.count("grenade_explode") == 0 && g.hostSeen.count("grenade_bounce") == 0 && g.hostSeen.count("weap_m1garand_ping") == 0);
        CHECK(g.hostSeen.obituaries == 0);
        g.run(100);

        const float back = float(g.host.timeMs() - l.startMs) * 0.001f + 0.5f;
        startKillcam(*h, *b, back);
        g.run(4);
        g.clearSeen();
        g.run(70);
        CHECK(g.host.mpLocalInKillcam());
        checkReplay("local", g.hostSeen, l, true);
        CHECK(g.hostSeen.tracers >= 1);
        CHECK(drawn(g.host, l.icon)); // the record of the shown frame, whatever became of the element since
        {
            const Seen replayed = g.hostSeen;
            g.hostSeen.stopped.clear();
            endKillcam(*h);
            g.run(10);
            std::vector<std::string> cats = kCategories;
            cats.push_back("melee_hit");
            checkVoicesStopped("local", replayed, g.hostSeen, cats);
        }

        // The host's own seconds in its own killcam.
        g.run(60);
        h->obj->set("$weapon", Value(hostWeapon)); // the faked spectator state took it out of the hand
        const Loud own = loudLive(g, *h, hostClient, *b, *h, 60);
        CHECK(own.exploded && own.bounces >= 1);
        g.run(20);
        startKillcam(*h, *b, float(g.host.timeMs() - own.startMs) * 0.001f + 0.5f);
        g.run(4);
        g.clearSeen();
        g.run(52);
        CHECK(g.host.mpLocalInKillcam());
        checkReplay("local, the own body", g.hostSeen, own, true);
        CHECK(g.hostSeen.tracers >= 1);
        {
            const Seen replayed = g.hostSeen;
            g.hostSeen.stopped.clear();
            endKillcam(*h);
            g.run(10);
            checkVoicesStopped("local, the own body", replayed, g.hostSeen, kCategories);
        }
    }
    // A spawn starts the recorded view state afresh (docs/spec/mp-hud.md "The recorded view state"): the frame of the spawn is
    // archived before the client's mover records again, and must not carry the weapon state of the last life (a throw).
    {
        game::MpViewState vs;
        vs.weaponState = 15;
        vs.animKey = "fireAnim";
        vs.viewWeapon = kGrenade;
        g.host.mpSetViewState(bravo->self, vs);
        CHECK(g.host.mpState().clients[size_t(bravo->self)].view.weaponState == 15);
        call(g.host, "spawn", {Value(origin(b)), Value(script::Vec3{0, 0, 0})}, Value(b->obj));
        const game::MpViewState& now = g.host.mpState().clients[size_t(bravo->self)].view;
        CHECK(now.weaponState == 0 && now.animKey.empty() && now.viewWeapon.empty());
    }
    for (auto& c : g.clients) c->net->disconnect();
}

// The whole flow with the gametype's own scripts (team deathmatch), as it was reported: alpha throws a grenade at the host's feet
// and is shot by bravo (the host's team mate) a moment later; two seconds after its death the script starts alpha's killcam of
// bravo. With `fuseMs` 3500 the live grenade explodes while the killcam runs and kills the host: alpha hears no explosion, gets no
// kill feed line and no death icon of that kill (the hit sound, a playLocalSound of the damage feedback script, is a server command
// and is heard). With 2000 it explodes before the killcam starts: heard once live, and once more when the replay reaches its frame.
void realFlow(fs::Vfs& vfs, int fuseMs) {
    Game g(vfs, "tdm");
    g.host.mpAutoJoin(0, {}, "axis");
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    Client* alpha = g.connect("alpha");
    Client* bravo = g.connect("bravo");
    CHECK(alpha && bravo);
    if (!alpha || !bravo) return;
    g.host.mpAutoJoin(alpha->self, {}, "allies");
    g.host.mpAutoJoin(bravo->self, {}, "axis");
    g.run(260);
    Entity* a = g.host.mpClientEntity(alpha->self);
    Entity* b = g.host.mpClientEntity(bravo->self);
    Entity* h = g.host.player();
    CHECK(a && b && h);
    if (!a || !b || !h) return;
    CHECK(a->obj->get("sessionstate").toString() == "playing" && h->obj->get("sessionstate").toString() == "playing");
    g.clearSeen();
    const game::Vec3 ho = origin(h);
    g.host.clientThrowGrenade(*a, kGrenade, {ho[0], ho[1], ho[2] + 40.0f}, {89.0f, 0.0f, 0.0f}, {0, 0, 0}, fuseMs);
    Entity* gren = liveGrenade(g.host);
    CHECK(gren != nullptr);
    g.run(10);
    call(g.host, "finishplayerdamage",
         {Value(b->obj), Value(b->obj), Value(int32_t(100000)), Value(int32_t(0)), Value("MOD_RIFLE_BULLET"), Value("kar98k_mp"), Value(script::Vec3{0, 0, 0}),
          Value(script::Vec3{0, 0, 0}), Value("none"), Value(int32_t(0))},
         Value(a->obj));
    const int64_t deathMs = g.host.timeMs();
    int64_t explodedMs = -1, followFrom = -1, followTo = -1;
    int explosionsBefore = 0, explosionsIn = 0, obituariesIn = 0, iconsIn = 0, hitAlertsIn = 0;
    // The host's own killcam (it dies by the grenade): its compass shows its team mate bravo where the shown frame has it, not
    // where a teleport puts it meanwhile.
    int hostKillcamFrames = 0, compassOld = 0, compassNew = 0;
    game::Vec3 bravoOld{}, bravoNew{};
    const auto markerAt = [&](const game::Vec3& p) {
        for (const World::CompassMarker& m : g.host.compassFriendlies())
            if (std::abs(m.pos[0] - p[0]) < 8.0f && std::abs(m.pos[1] - p[1]) < 8.0f) return true;
        return false;
    };
    for (int i = 0; i < 300; ++i) {
        const int e0 = alpha->seen.count("grenade_explode"), o0 = alpha->seen.obituaries, a0 = alpha->seen.count("MP_hit_alert");
        g.step();
        const int64_t t = g.host.timeMs() - deathMs;
        if (gren && gren->obj->removed && explodedMs < 0) explodedMs = t;
        if (alpha->following && followFrom < 0) followFrom = t;
        if (!alpha->following && followFrom >= 0 && followTo < 0) followTo = t;
        const int heard = alpha->seen.count("grenade_explode") - e0;
        if (alpha->following) {
            explosionsIn += heard;
            obituariesIn += alpha->seen.obituaries - o0;
            hitAlertsIn += alpha->seen.count("MP_hit_alert") - a0;
            iconsIn = std::max(iconsIn, alpha->hudShaders("headicon_dead"));
        } else if (followFrom < 0) {
            explosionsBefore += heard;
        }
        if (g.host.mpLocalInKillcam()) {
            if (++hostKillcamFrames == 1) {
                bravoOld = origin(b);
                bravoNew = {bravoOld[0] + 600.0f, bravoOld[1], bravoOld[2]};
                CHECK(markerAt(bravoOld));
                call(g.host, "setorigin", {Value(bravoNew)}, Value(b->obj));
            } else if (hostKillcamFrames > 4 && hostKillcamFrames <= 20) {
                compassOld += markerAt(bravoOld);
                compassNew += markerAt(bravoNew);
            }
        }
        if (followTo >= 0) break;
    }
    if (hostKillcamFrames > 20) {
        const game::Vec3 now = origin(b);
        std::cout << "tdm, fuse " << fuseMs << ": in the host's killcam its team mate is on the compass at the archived place in " << compassOld
                  << " of 16 frames, at the live one in " << compassNew << "\n";
        CHECK(std::abs(now[0] - bravoNew[0]) < 64.0f); // the teleport took place
        CHECK(compassOld == 16 && compassNew == 0);
    }
    std::cout << "tdm, fuse " << fuseMs << ": the grenade exploded " << explodedMs << " ms after the death (the host is "
              << h->obj->get("sessionstate").toString() << "), killcam " << followFrom << ".." << followTo << " ms; explosions heard " << explosionsBefore
              << " before and " << explosionsIn << " in the killcam, in it " << obituariesIn << " obituaries, " << iconsIn << " death icon(s), "
              << hitAlertsIn << " hit sound(s)\n";
    CHECK(explodedMs > 0 && followFrom > 1900 && followTo > followFrom + 8000);
    CHECK(h->obj->get("sessionstate").toString() != "playing"); // the grenade killed the host
    if (explodedMs > followFrom) CHECK(hostKillcamFrames > 20);         // and it got its own killcam meanwhile
    CHECK(obituariesIn == 0);
    if (explodedMs > followFrom) { // the grenade exploded during the killcam: nothing of it
        CHECK(explosionsBefore == 0 && explosionsIn == 0);
        CHECK(iconsIn == 0);
        CHECK(hitAlertsIn == 1);
    } else { // before it: heard live, and once more when the replay reaches the frame
        CHECK(explosionsBefore == 1 && explosionsIn == 1);
    }
    for (auto& c : g.clients) c->net->disconnect();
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
    realFlow(vfs, 3500);
    realFlow(vfs, 2000);
    std::cout << (failures ? "mpkillcam_live_e2e: FAILED\n" : "mpkillcam_live_e2e: ok\n");
    return failures ? 1 : 0;
}
