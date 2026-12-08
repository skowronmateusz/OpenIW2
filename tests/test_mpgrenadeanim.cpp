// Another player's grenade throw as the others see it (docs/spec/mp-players.md "Grenade throws"): while the client holds an
// offhand grenade the conditions read the grenade (its weaponclass grenade: the hold animations), and the throw event plays
// the grenade's fireweapon item (the throw animations of mp/playeranim.script). The puppet of a network client's world
// does the same from the entity events. Needs the game files (IW2_MAIN).
#include "fs/vfs.h"
#include "game/mpkillcam.h"
#include "game/mpplayers.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "netgame/remoteview.h"
#include "netgame/worldgame.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>
#include <span>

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
using game::World;

constexpr const char* kGrenade = "frag_grenade_american_mp";

void inputTests() {
    game::MpPlayerInput in;
    game::mpNoteOffhandEvent(in, game::mpev::kPrepOffhand, kGrenade);
    CHECK(in.offhand == kGrenade && in.thrown.empty());
    game::mpNoteOffhandEvent(in, game::mpev::kUseOffhand, "");
    CHECK(in.offhand.empty() && in.thrown == kGrenade); // a throw without a weapon name throws the held one
    game::mpNoteOffhandEvent(in, game::mpev::kReload, kGrenade);
    CHECK(in.offhand.empty() && in.thrown == kGrenade);
}

void worldTests(const fs::Vfs& vfs) {
    World host(vfs, "mp_toujane", true);
    host.vm().setLoopGuardIterations(200000u);
    host.cvars["mapname"] = "mp_toujane";
    host.cvars["scr_dm_timelimit"] = "0";
    host.mpStart("dm");
    const int local = host.mpConnect("host");
    host.mpBegin(local);
    host.frame();
    host.mpAutoJoin(local);
    const int c = host.mpConnect("thrower");
    host.frame();
    host.mpBegin(c);
    host.frame();
    host.mpAutoJoin(c);
    for (int i = 0; i < 20; ++i) host.frame();
    const game::MpClient& cl = host.mpState().clients[size_t(c)];
    CHECK(cl.ent && cl.ent->obj->get("sessionstate").toString() == "playing" && cl.ent->anim);
    if (!cl.ent || !cl.ent->anim) return;
    const game::AnimTree& tree = cl.ent->anim->tree();
    auto name = [&](int n) { return n > 0 && size_t(n) < tree.nodes().size() ? tree.nodes()[size_t(n)].name : std::string(); };
    auto setView = [&](const game::MpViewState& v, int frames) {
        for (int i = 0; i < frames; ++i) {
            host.mpSetViewState(c, v);
            host.frame();
        }
    };
    game::MpViewState vs;
    vs.onGround = true;
    vs.weapon = cl.ent->obj->get("$weapon").toString();
    setView(vs, 4);
    const std::string idle = name(cl.anim.legsNode);
    std::cout << "idle with " << vs.weapon << ": " << idle << "\n";
    CHECK(idle.find("grenade") == std::string::npos);
    // The pull-back: the prepare event and the offhand states; standing still the hold of a pineapple grenade.
    vs.weaponState = 13;
    vs.viewWeapon = kGrenade;
    host.mpPushClientEvent(c, game::mpev::kPrepOffhand, kGrenade);
    setView(vs, 3);
    const std::string hold = name(cl.anim.legsNode);
    std::cout << "holding the grenade: " << hold << "\n";
    CHECK(hold.find("grenade") != std::string::npos);
    // The throw: the fireweapon item of the grenade (standing still: both, pb_stand_grenade_throw).
    vs.weaponState = 15;
    host.mpPushClientEvent(c, game::mpev::kUseOffhand, kGrenade);
    setView(vs, 1);
    const std::string thrown = name(cl.anim.legsNode);
    std::cout << "the throw: " << thrown << "\n";
    CHECK(thrown.find("grenade_throw") != std::string::npos);
    // Back in hand: the weapon's idle again once the throw's hold ran out.
    vs.weaponState = 0;
    vs.viewWeapon = vs.weapon;
    setView(vs, 40);
    std::cout << "after the throw: " << name(cl.anim.legsNode) << "\n";
    CHECK(name(cl.anim.legsNode) == idle);
    // A pull-back left without a throw (the weapon state machine leaves the offhand states): the hold ends.
    vs.weaponState = 13;
    host.mpPushClientEvent(c, game::mpev::kPrepOffhand, kGrenade);
    setView(vs, 3);
    CHECK(name(cl.anim.legsNode).find("grenade") != std::string::npos);
    vs.weaponState = 0;
    setView(vs, 3);
    CHECK(cl.animInput.offhand.empty() && name(cl.anim.legsNode) == idle);
}

// Every stance and movement of the grenade items (playeranim.script EVENTS, GRENADES): the server's body and the puppet of a
// network client's world, whose events come through the snapshots' entity event rings (RemoteView::playerEvents).
void stanceTests(const fs::Vfs& vfs) {
    World host(vfs, "mp_toujane", true);
    host.vm().setLoopGuardIterations(200000u);
    host.cvars["mapname"] = "mp_toujane";
    host.cvars["scr_dm_timelimit"] = "0";
    host.mpStart("dm");
    const int local = host.mpConnect("host");
    host.mpBegin(local);
    host.frame();
    host.mpAutoJoin(local);
    netgame::WorldGame game(&host, "mp_toujane", "dm", 7, 8);
    game.worldOwnedByHost = true;
    CHECK(game.clientConnect(1, "\\name\\watcher"));
    const int watcher = game.clientNumber(1);
    host.mpBegin(watcher);
    host.frame();
    host.mpAutoJoin(watcher);
    const int c = host.mpConnect("thrower");
    host.frame();
    host.mpBegin(c);
    host.frame();
    host.mpAutoJoin(c);
    for (int i = 0; i < 20; ++i) host.frame();
    const game::MpClient& cl = host.mpState().clients[size_t(c)];
    CHECK(cl.ent && cl.ent->anim);
    if (!cl.ent || !cl.ent->anim) return;
    const game::AnimTree& tree = cl.ent->anim->tree();
    auto name = [&](int n) { return n > 0 && size_t(n) < tree.nodes().size() ? tree.nodes()[size_t(n)].name : std::string(); };

    World view(vfs, "mp_toujane", true);
    view.mpStartRemote();
    netgame::RemoteView rv;
    net::ClientSnapshot snap;
    snap.valid = true;
    auto step = [&](int frames, const game::PaMovement& mv, int weaponState) {
        for (int i = 0; i < frames; ++i) {
            game::MpViewState vs;
            vs.onGround = true;
            vs.weaponState = weaponState;
            vs.viewHeightTarget = mv.viewHeightTarget;
            host.mpSetViewState(c, vs);
            if (game::MpPlayerInput* in = host.mpPlayerInput(c)) {
                in->valid = true;
                in->move = mv;
            }
            host.frame();
            game.forwardToClients(); // the host's and the bots' event rings into the entity states
            const auto cs = game.configstrings();
            const net::SnapshotView v = game.snapshot(1);
            snap.serverTime = v.serverTime;
            snap.ps = v.ps;
            snap.entities = v.entities;
            snap.clients = v.clients;
            ++snap.messageNum;
            rv.playerEvents(view, snap, cs, watcher);
            view.mpSetRemotePlayers(netgame::RemoteView::players(snap, snap, 0.0f, watcher, cs));
            view.frame();
        }
    };
    const game::PaMovement still{};
    step(6, still, 0);
    const int slot = netgame::RemoteView::worldSlot(c, watcher);
    const game::MpClient& pc = view.mpState().clients[size_t(slot)];
    CHECK(pc.ent && pc.ent->anim);
    if (!pc.ent || !pc.ent->anim) return;
    struct Case { const char* what; int height; float speed; const char* anim; };
    const Case cases[] = {{"standing still", 60, 0, "pb_stand_grenade_throw"}, {"running", 60, 190, "pt_stand_grenade_throw"},
                          {"crouched still", 40, 0, "pb_crouch_grenade_throw"}, {"crouch running", 40, 120, "pt_crouch_grenade_throw"},
                          {"prone", 11, 0, "pt_prone_grenade_throw"}, {"crawling", 11, 30, "pt_prone_grenade_throw"}};
    auto playing = [&](const game::MpClient& m, const char* anim) {
        return name(m.anim.legsNode) == anim || (m.anim.torsoActive && name(m.anim.torsoNode) == anim);
    };
    for (const Case& k : cases) {
        game::PaMovement mv;
        mv.viewHeightTarget = k.height;
        mv.xySpeed = k.speed;
        mv.forwardMove = k.speed > 0 ? 1.0f : 0.0f;
        step(30, mv, 0); // settle into the stance
        host.mpPushClientEvent(c, game::mpev::kPrepOffhand, kGrenade);
        step(8, mv, 13);
        host.mpPushClientEvent(c, game::mpev::kUseOffhand, kGrenade);
        step(1, mv, 15);
        const bool server = playing(cl, k.anim);
        step(1, mv, 15); // the snapshot of the throw reaches the watcher
        // The puppet moves only as its entity does (here it stands): the throw of its own stance.
        const bool puppet = name(pc.anim.legsNode).find("grenade_throw") != std::string::npos ||
                            (pc.anim.torsoActive && name(pc.anim.torsoNode).find("grenade_throw") != std::string::npos);
        std::cout << k.what << ": server " << name(cl.anim.legsNode) << " / " << (cl.anim.torsoActive ? name(cl.anim.torsoNode) : "-") << ", puppet "
                  << name(pc.anim.legsNode) << " / " << (pc.anim.torsoActive ? name(pc.anim.torsoNode) : "-") << "\n";
        CHECK(server);
        CHECK(puppet);
        step(40, mv, 0);
    }

    // The killcam: the watcher watches the host's archived frames (2 s back); the thrower's throw of that time plays on its
    // puppet when the replay reaches it (the archived event rings), not live.
    {
        script::Thread t;
        std::vector<script::Value> args{script::Value(true)};
        script::CallContext cc{host.vm(), t, script::Value(), std::span<script::Value>(args)};
        host.vm().builtin("setarchive")(cc);
    }
    step(60, still, 0);
    host.mpPushClientEvent(c, game::mpev::kPrepOffhand, kGrenade);
    step(8, still, 13);
    host.mpPushClientEvent(c, game::mpev::kUseOffhand, kGrenade);
    step(1, still, 15);
    step(10, still, 0); // 0.5 s after the throw the killcam starts 2 s back
    game::Entity* w = host.mpClientEntity(watcher);
    game::Entity* followed = host.mpClientEntity(local);
    CHECK(w && followed);
    if (!w || !followed) return;
    w->obj->set("sessionstate", script::Value("spectator"));
    w->obj->set("spectatorclient", script::Value(int32_t(followed->number)));
    w->obj->set("archivetime", script::Value(2.0f));
    // The frames of the replay in which the puppet starts the throw (the live one still playing at the start is not one).
    std::string frames;
    int started = -1;
    bool was = true;
    for (int i = 0; i < 50; ++i) {
        step(1, still, 0);
        const bool now = playing(pc, "pb_stand_grenade_throw");
        if (now && !was) {
            frames += " " + std::to_string(i);
            if (started < 0) started = i;
        }
        was = now;
    }
    std::cout << "killcam: the puppet starts the throw at replay frame(s)" << (frames.empty() ? " none" : frames) << "\n";
    const int seen = started;
    CHECK(seen >= 20 && seen <= 40); // the throw was 1.5 s before the start of the shown span's end
}

} // namespace

int main() {
    inputTests();
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    worldTests(vfs);
    stanceTests(vfs);
    std::cout << (failures ? "mpgrenadeanim: FAILED\n" : "mpgrenadeanim: ok\n");
    return failures ? 1 : 0;
}
