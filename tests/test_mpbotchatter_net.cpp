// End to end, headless (docs/spec/mp-bots.md "Battle chatter", docs/spec/net.md section 13 "Script sound events"): a bot's line
// on a server with network clients. The line is a script sound event (a temporary event entity, event 0xb3) in every client's
// snapshots: each client's front end plays the alias once at the speaker's place, and the server's own World plays it once (the
// listen host's ears). An enemy call with a direction is two events, the second after the first one's bound. With bot_chatter 0
// nothing is sent. A client that watches a killcam hears the lines of the replayed frames, not the live ones, and not the live ones
// late after it (docs/spec/mp-hud.md "Script sounds in the killcam"); so does the listen host's own player. The
// alias takes a sound configstring when it is first said, but not one of the last 32. Listen and dedicated server. Needs IW2_MAIN.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/mpbots.h"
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
using game::BotLine;
using game::Entity;
using game::World;
using script::Value;

constexpr const char* kMap = "mp_toujane";

game::Vec3 origin(const Entity* e) { return e ? e->obj->get("origin").asVector() : game::Vec3{0, 0, 0}; }

struct Heard {
    int64_t ms = 0;
    std::string alias;
    bool positional = false;
    game::Vec3 at{};
    std::string played; // with its variant stamp: the same line sounds the same live and in the killcam
    int handle = 0;     // the voice's handle (unique over every world of the game)
};

// A bot's voice line (<nation>_<voice>_...): the worlds play other sounds too (steps, a spawn).
bool isVoice(const std::string& alias) { return alias.size() > 5 && alias[2] == '_' && alias[4] == '_' && alias[3] >= '0' && alias[3] <= '3'; }

struct Client {
    std::unique_ptr<net::GameClient> net;
    std::unique_ptr<World> view;
    netgame::RemoteView rv;
    std::vector<Heard> heard;
    std::vector<int> speakers; // otherEntityNum (+116) of every script sound event entity seen in a snapshot, once per event
    std::vector<std::pair<int, int>> seenSounds;
    int self = -1;
};

struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::vector<std::unique_ptr<Client>> clients;
    std::vector<Heard> hostHeard;
    std::vector<int> bots;
    int nextHandle = 1;
    std::vector<int> stopped; // handles any world stopped
    bool wasStopped(int h) const { return std::find(stopped.begin(), stopped.end(), h) != stopped.end(); }
    int64_t now = 1000;
    fs::Vfs& vfs;

    // `fillers`: sound names the level has precached before the game starts (the configstring budget).
    Game(fs::Vfs& v, bool listen, int fillers = 0) : host(v, kMap, true), game(nullptr, "", "", 7, 12), server(game, 5), vfs(v) {
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = kMap;
        if (!listen) host.mpSetDedicated();
        host.mpStart("tdm");
        (void)host.mpNav();
        if (listen) {
            const int local = host.mpConnect("host");
            host.mpBegin(local);
            host.frame();
            host.mpAutoJoin(local, {}, "axis");
        }
        host.playSound = [this](const std::string& played, const game::Vec3* at, float*, int) {
            const std::string alias = played.substr(0, played.find('#')); // without the variant stamp (audio::soundVariantName)
            if (isVoice(alias)) hostHeard.push_back({now, alias, at != nullptr, at ? *at : game::Vec3{0, 0, 0}, played, nextHandle});
            return nextHandle++;
        };
        host.stopSound = [this](int h) { stopped.push_back(h); };
        for (int i = 0; i < fillers; ++i) host.noteSound("chatter_test_filler_" + std::to_string(i));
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
        cl.view->playSound = [this, p](const std::string& played, const game::Vec3* at, float* seconds, int) {
            const std::string alias = played.substr(0, played.find('#')); // without the variant stamp (audio::soundVariantName)
            if (isVoice(alias)) p->heard.push_back({now, alias, at != nullptr, at ? *at : game::Vec3{0, 0, 0}, played, nextHandle});
            if (seconds) *seconds = 2.0f; // every sound of a view lasts 2 s (the talking faces)
            return nextHandle++;
        };
        cl.view->stopSound = [this](int h) { stopped.push_back(h); };
        return cl.self;
    }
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
            if (c->view && c->net->latest() && c->net->latest()->valid) {
                for (const auto& [number, es] : c->net->latest()->entities) {
                    auto i32 = [&](size_t o) { return int(uint32_t(es[o]) | uint32_t(es[o + 1]) << 8 | uint32_t(es[o + 2]) << 16 | uint32_t(es[o + 3]) << 24); };
                    if (es.size() < 164 || i32(4) != netgame::kEtEvents + netgame::kEventScriptSound) continue;
                    const std::pair<int, int> key{number, i32(84)};
                    if (std::find(c->seenSounds.begin(), c->seenSounds.end(), key) != c->seenSounds.end()) continue;
                    c->seenSounds.push_back(key);
                    c->speakers.push_back(i32(116));
                }
                c->rv.apply(*c->view, *c->net->latest(), c->net->configstrings, c->self, c->view->timeMs());
            }
        now += 50;
    }
    void run(int frames) {
        for (int i = 0; i < frames; ++i) frame();
    }
    bool botPlaying(int c) {
        Entity* e = host.mpClientEntity(c);
        return e && e->obj->get("sessionstate").toString() == "playing";
    }
    // Two bots that do not fight (nothing is said on its own), both in the game.
    bool addBots() {
        for (int i = 0; i < 2; ++i) {
            const int c = host.mpAddBot();
            if (c < 0) return false;
            bots.push_back(c);
            host.mpBotSetCombat(c, false);
            frame();
        }
        for (int i = 0; i < 400 && !(botPlaying(bots[0]) && botPlaying(bots[1])); ++i) frame();
        return botPlaying(bots[0]) && botPlaying(bots[1]);
    }
    void clearHeard() {
        for (auto& c : clients) c->heard.clear(), c->speakers.clear();
        hostHeard.clear();
    }
    int soundNames(const std::string* find = nullptr, bool* found = nullptr) {
        int n = 0;
        for (const auto& [i, s] : game.configstrings())
            if (i >= netgame::kSoundConfigstrings && i < netgame::kSoundConfigstrings + netgame::kSoundConfigstringCount && !s.empty()) {
                ++n;
                if (find && found && s == *find) *found = true;
            }
        return n;
    }
};

bool inGamestate(const Client& c, const std::string& alias) {
    for (int i = 0; i < netgame::kSoundConfigstringCount; ++i) {
        const auto it = c.net->configstrings.find(netgame::kSoundConfigstrings + i);
        if (it != c.net->configstrings.end() && it->second == alias) return true;
    }
    return false;
}

std::string aliasOf(World& w, int bot, BotLine line) {
    const game::MpBot* b = w.mpBot(bot);
    return b ? game::botChatterAlias(b->chatter.nation, b->chatter.voice, line) : std::string();
}

void startKillcam(Entity& victim, Entity& killer, float seconds) {
    victim.obj->set("sessionstate", Value("spectator"));
    victim.obj->set("spectatorclient", Value(int32_t(killer.number)));
    victim.obj->set("archivetime", Value(seconds));
}
void endKillcam(Entity& victim) {
    victim.obj->set("spectatorclient", Value(int32_t(-1)));
    victim.obj->set("archivetime", Value(0.0f));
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
    const int a = g.connect("alpha"), d = g.connect("delta");
    CHECK(a >= 0 && d >= 0);
    if (a < 0 || d < 0) return;
    g.host.mpAutoJoin(a, {}, "axis");
    g.host.mpAutoJoin(d, {}, "allies");
    CHECK(g.addBots());
    if (g.bots.size() != 2) return;
    g.run(60);
    const int b0 = g.bots[0], b1 = g.bots[1];

    // A line: every client plays it once at the speaker's (whole unit) place, the server's own World once.
    g.clearHeard();
    const game::Vec3 at = origin(g.host.mpClientEntity(b0));
    g.host.mpBotSay(b0, BotLine::FragOut);
    g.run(12);
    const std::string alias = aliasOf(g.host, b0, BotLine::FragOut);
    CHECK(!alias.empty());
    for (size_t i = 0; i < g.clients.size(); ++i) {
        const auto& h = g.clients[i]->heard;
        std::cout << label << ": client " << i << " heard " << h.size() << (h.empty() ? "" : " " + h[0].alias) << "\n";
        CHECK(h.size() == 1);
        if (h.size() != 1) continue;
        CHECK(h[0].alias == alias);
        CHECK(h[0].positional);
        CHECK(std::fabs(h[0].at[0] - std::trunc(at[0])) < 24.0f && std::fabs(h[0].at[1] - std::trunc(at[1])) < 24.0f && std::fabs(h[0].at[2] - std::trunc(at[2])) < 24.0f);
        CHECK(h[0].at[0] == std::trunc(h[0].at[0]));
        CHECK(inGamestate(*g.clients[i], alias)); // the name came with the event
    }
    CHECK(g.hostHeard.size() == 1);
    if (g.hostHeard.size() == 1) CHECK(g.hostHeard[0].alias == alias && g.hostHeard[0].positional);
    // OpenIW2 extension (docs/spec/net.md "Script sound events", docs/spec/facial.md): the event names the speaking client + 1 in
    // otherEntityNum, so a client knows whose mouth moves.
    for (const auto& c : g.clients) CHECK(c->speakers.size() == 1 && c->speakers[0] == b0 + 1);
    // Nothing more follows (the event lives for several snapshots; it is played once).
    g.run(60);
    for (const auto& c : g.clients) CHECK(c->heard.size() == 1);
    CHECK(g.hostHeard.size() == 1);
    // A quick message of a network client (the shipped script on its entity): the event names that client, on its own
    // connection too, and its own view gives the line to the local player, who is not drawn: no other face moves.
    {
        for (auto& c : g.clients) c->speakers.clear();
        for (auto& c : g.clients) c->view->soundIsVoice = [](const std::string&) { return true; };
        Entity* speaker = g.host.mpClientEntity(a);
        CHECK(speaker != nullptr);
        if (speaker) {
            g.host.vm().start("maps/mp/gametypes/_quickmessages.gsc", "quickcommands", {Value(std::string("1"))}, Value(speaker->obj));
            g.run(12);
            for (size_t i = 0; i < g.clients.size(); ++i) {
                Client& c = *g.clients[i];
                std::cout << label << ": quick message of client " << a << ", client " << i << " got speaker field " << (c.speakers.empty() ? -1 : c.speakers[0]) << "\n";
                CHECK(c.speakers.size() == 1 && c.speakers[0] == a + 1);
                int holders = 0, own = 0;
                for (const auto& e : c.view->entities()) {
                    if (!e->isPlayer) continue;
                    for (int64_t ms = c.view->timeMs() - 700; ms <= c.view->timeMs() + 1500; ms += 50) // whatever the view's clock did since
                        if (c.view->debugMpTalking(e->number, ms)) { ++holders, own += e.get() == c.view->player(); break; }
                    CHECK(c.view->mpTalkWeight(*e, c.view->timeMs()) == 0 || e.get() != c.view->player());
                }
                if (c.self == a) CHECK(holders == 1 && own == 1); // the speaker's own view: the line is the local player's
                else CHECK(own == 0);                             // elsewhere it is never the local player's
            }
        }
        g.run(60);
    }

    // An enemy call with its direction (bot_chatter 2): two sounds, the direction after the first part's bound, once each.
    g.host.mpBotChatterSetAuto(false); // only the lines the test asks for (with bot_chatter 2 the bots call out each other)
    g.host.cvars["bot_chatter"] = "2";
    g.run(200);
    g.clearHeard();
    g.host.mpBotSay(b1, BotLine::Spotted, 2);
    g.run(80);
    const game::MpBot* bot1 = g.host.mpBot(b1);
    CHECK(bot1 != nullptr);
    if (!bot1) return;
    const std::string first = game::botChatterAlias(bot1->chatter.nation, bot1->chatter.voice, BotLine::Spotted);
    const std::string second = game::botChatterDirectionAlias(bot1->chatter.nation, bot1->chatter.voice, 2);
    const int firstMs = game::botChatterLineMs(bot1->chatter.nation, BotLine::Spotted);
    CHECK(!first.empty() && !second.empty());
    auto twoParts = [&](const std::vector<Heard>& h, const char* who) {
        std::cout << label << ": " << who << " heard " << h.size() << " part(s)\n";
        CHECK(h.size() == 2);
        if (h.size() != 2) return;
        CHECK(h[0].alias == first && h[1].alias == second);
        CHECK(h[1].ms - h[0].ms >= firstMs && h[1].ms - h[0].ms <= firstMs + game::kChatterPartGapMs + 150);
    };
    for (const auto& c : g.clients) twoParts(c->heard, "a client");
    twoParts(g.hostHeard, "the host");

    // bot_chatter 0: nothing is sent, nothing is played.
    g.host.cvars["bot_chatter"] = "0";
    g.run(200);
    g.clearHeard();
    g.host.mpBotSay(b0, BotLine::FragOut);
    g.host.mpBotSay(b1, BotLine::EnemyDown);
    g.run(40);
    for (const auto& c : g.clients) CHECK(c->heard.empty());
    CHECK(g.hostHeard.empty());
    g.host.cvars["bot_chatter"] = "1";

    // A client in a killcam: it hears the line of the replayed time (said before the killcam), not the one said live while it runs,
    // and that one not late after it either; everybody else hears the live line once.
    Entity* alpha = g.host.mpClientEntity(a);
    Entity* killer = g.host.mpClientEntity(b1);
    CHECK(alpha && killer);
    if (!alpha || !killer) return;
    {
        script::Thread t;
        std::vector<Value> args{Value(true)};
        script::CallContext c{g.host.vm(), t, Value(), std::span<Value>(args)};
        g.host.vm().builtin("setarchive")(c); // the frame archive the killcam replays from
    }
    g.run(80);
    const auto killcamCase = [&](Entity& viewer, const std::function<std::vector<Heard>()>& viewerHeard,
                                 const std::function<std::vector<std::vector<Heard>>()>& othersHeard, const char* who, BotLine before,
                                 BotLine during) {
        g.clearHeard();
        g.host.mpBotSay(b0, before); // 1 s before the killcam starts: in its replayed span (2 s back)
        g.run(20);
        const std::vector<Heard> liveHeard = viewerHeard();
        const std::string livePlayed = liveHeard.empty() ? std::string() : liveHeard.back().played;
        CHECK(livePlayed.find('#') != std::string::npos); // the event carries a variant stamp
        g.clearHeard();
        startKillcam(viewer, *killer, 2.0f);
        g.run(5);
        g.host.mpBotSay(b1, during); // live, while the killcam runs (its replay would come 2 s later)
        g.run(30);
        const std::string down = aliasOf(g.host, b0, before), frag = aliasOf(g.host, b1, during);
        CHECK(!down.empty() && !frag.empty());
        const std::vector<Heard> v = viewerHeard();
        std::cout << label << ": " << who << " in the killcam heard " << v.size() << (v.empty() ? "" : " " + v[0].alias) << "\n";
        CHECK(v.size() == 1);
        if (v.size() == 1) CHECK(v[0].alias == down && v[0].positional);
        if (v.size() == 1) CHECK(v[0].played == livePlayed); // the same variant as live
        for (const auto& h : othersHeard()) {
            CHECK(h.size() == 1);
            if (h.size() == 1) CHECK(h[0].alias == frag);
        }
        // The replayed line is still sounding while the killcam runs; it stops the moment the killcam ends. The live lines of the
        // others (and anything started after) are not touched.
        const int replayedHandle = v.size() == 1 ? v[0].handle : -1;
        CHECK(replayedHandle > 0 && !g.wasStopped(replayedHandle));
        endKillcam(viewer);
        g.run(40);
        CHECK(replayedHandle > 0 && g.wasStopped(replayedHandle)); // docs/spec/mp-hud.md "Script sounds in the killcam": the replay's voices end with it
        for (const auto& h : othersHeard())
            for (const Heard& o : h) CHECK(!g.wasStopped(o.handle));
        CHECK(viewerHeard().size() == 1); // the live line is not heard late after the killcam
    };
    killcamCase(*alpha, [&] { return g.clients[0]->heard; }, [&] {
        std::vector<std::vector<Heard>> o{g.clients[1]->heard};
        if (listen) o.push_back(g.hostHeard);
        return o;
    }, "client 0", BotLine::EnemyDown, BotLine::FragOut);
    CHECK(g.clients[0]->view->mpKillcamShownMs(1000000) == -1);
    // A voice sound on an entity that is no client (a script model at a client's feet): the event says so (1023) and no view
    // gives the line to a player, although one stands at its place.
    {
        g.run(100);
        for (auto& cl : g.clients) cl->speakers.clear();
        const std::string line = aliasOf(g.host, b0, BotLine::EnemyDown);
        Entity* at = g.host.mpClientEntity(d);
        CHECK(at != nullptr && !line.empty());
        if (at && !line.empty()) {
            Entity& model = g.host.debugSpawn("script_model");
            // at the place client d's own view has its local player (within the 48 units of the fallback, checked below)
            const Entity* vp = g.clients[1]->view->player();
            CHECK(vp != nullptr);
            if (!vp) return;
            model.obj->set("origin", vp->obj->get("origin"));
            script::Thread th;
            std::vector<Value> args{Value(line)};
            script::CallContext cc{g.host.vm(), th, Value(model.obj), std::span<Value>(args)};
            (void)g.host.vm().builtin("playsound")(cc);
            g.run(12);
            for (const auto& cl : g.clients) {
                CHECK(cl->speakers.size() == 1 && cl->speakers[0] == netgame::kSoundSpeakerNone);
                // nobody's line, although this view's own player stands at the event's place
                if (cl->self == d) CHECK(cl->view->player() && !cl->view->debugMpTalking(cl->view->player()->number, cl->view->timeMs() + 500));
            }
            // The same event without the field (a 1.3 server) would be the nearest player's, here this view's own: the place is in reach.
            Client& cd = *g.clients[1];
            cd.view->mpRemoteEntitySound(line, vp->obj->get("origin").asVector(), 1);
            CHECK(cd.view->debugMpTalking(vp->number, cd.view->timeMs() + 500));
            cd.view->debugMpTalk(vp->number, 0, 0);
        }
    }
    // The talking faces in a replay (docs/spec/facial.md "Speaker"): the other client's own quick message 4 s before his killcam. Live
    // it is the local player's (no face); replayed, the event names him again and his own body, a puppet of the replay, talks.
    {
        g.run(100);
        Client& c = *g.clients[1];
        Entity* delta = g.host.mpClientEntity(d);
        CHECK(delta && c.self == d && delta->obj->get("sessionstate").toString() == "playing");
        if (!delta) return;
        const auto holders = [&] { // "<own body> <local player>": who holds a line around now
            const Entity* body = c.view->mpClientEntity(netgame::RemoteView::kOwnBodySlot);
            bool b = false, l = false;
            for (int64_t ms = c.view->timeMs() - 1500; ms <= c.view->timeMs() + 1500; ms += 50) {
                b = b || (body && c.view->debugMpTalking(body->number, ms));
                l = l || (c.view->player() && c.view->debugMpTalking(c.view->player()->number, ms));
            }
            return std::string(b ? "body" : "-") + " " + (l ? "local" : "-");
        };
        for (auto& cl : g.clients) cl->speakers.clear();
        g.host.vm().start("maps/mp/gametypes/_quickmessages.gsc", "quickcommands", {Value(std::string("3"))}, Value(delta->obj));
        g.run(20);
        CHECK(c.speakers.size() == 1 && c.speakers[0] == d + 1);
        CHECK(holders() == "- local");
        g.run(60);
        c.speakers.clear();
        startKillcam(*delta, *killer, 5.0f); // the replay starts 5 s back: the line of 4 s ago is in it again
        for (int i = 0; i < 40; ++i) { // the view's players as the viewer places them from every snapshot
            g.run(1);
            if (const auto* snap = c.net->latest(); snap && snap->valid)
                c.view->mpSetRemotePlayers(netgame::RemoteView::players(*snap, *snap, 1.0f, c.self, c.net->configstrings));
        }
        std::cout << label << ": own line in the killcam, speaker fields " << c.speakers.size() << ", holders " << holders() << "\n";
        CHECK(c.speakers.size() == 1 && c.speakers[0] == d + 1);
        CHECK(holders() == "body local"); // the view's clock stands still in this test: the live line is still held too
        // The replay's own body is drawn and its mouth moves; the local player's never does.
        const Entity* body = c.view->mpClientEntity(netgame::RemoteView::kOwnBodySlot);
        CHECK(body && c.view->mpTalkWeight(*body, c.view->timeMs() + 500) == 1);
        CHECK(c.view->player() && c.view->mpTalkWeight(*c.view->player(), c.view->timeMs() + 500) == 0);
        endKillcam(*delta);
        g.run(100);
    }
    if (listen && g.host.player()) {
        g.run(400); // past the chatter's own rest for the team

        killcamCase(*g.host.player(), [&] { return g.hostHeard; }, [&] { return std::vector<std::vector<Heard>>{g.clients[0]->heard, g.clients[1]->heard}; },
                    "the listen host", BotLine::Reloading, BotLine::CoverMe);
    }
}

// The sound names: a line's alias is added when first said while 32 names stay free after it, and not beyond that; an alias
// already known is still sent.
void budget(fs::Vfs& vfs) {
    std::cout << "-- sound names\n";
    int own = 0;
    {
        Game probe(vfs, false);
        if (!probe.server.open(0)) return;
        CHECK(probe.connect("alpha") >= 0);
        CHECK(probe.addBots());
        probe.run(60);
        own = probe.soundNames();
    }
    const int limit = netgame::kSoundConfigstringCount - netgame::kOptionalSoundMargin; // 223 names at most with a new chatter alias
    Game g(vfs, false, limit - 1 - own);
    if (!g.server.open(0)) {
        ++failures;
        return;
    }
    const int a = g.connect("alpha");
    CHECK(a >= 0);
    if (a < 0) return;
    g.host.mpAutoJoin(a, {}, "axis");
    CHECK(g.addBots());
    if (g.bots.size() != 2) return;
    g.run(60);
    std::cout << "sound names: " << own << " of the level, " << g.soundNames() << " with the fillers\n";
    CHECK(g.soundNames() == limit - 1);
    // The last name the margin allows.
    g.clearHeard();
    g.host.mpBotSay(g.bots[0], BotLine::FragOut);
    g.run(12);
    const std::string first = aliasOf(g.host, g.bots[0], BotLine::FragOut);
    bool known = false;
    CHECK(g.soundNames(&first, &known) == limit && known);
    CHECK(g.clients[0]->heard.size() == 1);
    // The next new alias is not sent: no name, no event, no overflow. The server's own World still plays it.
    g.run(200); // past the team's wait, should the two bots be of one team
    g.clearHeard();
    g.host.mpBotSay(g.bots[1], BotLine::EnemyDown);
    g.run(12);
    const std::string refused = aliasOf(g.host, g.bots[1], BotLine::EnemyDown);
    known = false;
    CHECK(g.soundNames(&refused, &known) == limit && !known);
    CHECK(g.clients[0]->heard.empty());
    CHECK(g.hostHeard.size() == 1);
    // The alias that has its name is sent as before.
    g.run(500);
    g.clearHeard();
    g.host.mpBotSay(g.bots[0], BotLine::FragOut);
    g.run(12);
    CHECK(g.clients[0]->heard.size() == 1);
    if (g.clients[0]->heard.size() == 1) CHECK(g.clients[0]->heard[0].alias == first);
    CHECK(g.soundNames() == limit);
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
    budget(vfs);
    return failures ? 1 : 0;
}
