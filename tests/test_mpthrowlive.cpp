// Another player's grenade throw in live play (docs/spec/mp-players.md "The animation tree", "Blend times", "Jumps and
// landings", "Grenade throws"; docs/spec/mp-bots.md "After a throw"):
// - a torso throw over a legs animation moves the upper body as the throw alone does (the weights of the tree's `torso` and
//   `legs` nodes), and the legs as the legs' animation alone;
// - the blend times of the legs and the torso;
// - a landing and a throw of one server frame: the other clients see the throw, not the landing;
// - the torso's hold (docs/spec/mp-players.md "Events"): a forced "both" animation ends a held torso animation (a throw
//   standing still during a reload shows the throw, on the server and on a network client's puppet), and the move type's
//   torso animation waits for the hold (a hit's flinch does not replace a throw);
// - bots against each other: no throw animation of a living bot is replaced during its swing (its first three fifths) by
//   anything but a jump or a landing of the movement.
// Needs the game files (IW2_MAIN); the bots' graph cache goes to IW2_NAV_CACHE.
#include "assets/xmodel.h"
#include "fs/vfs.h"
#include "game/animtree.h"
#include "game/mpbots.h"
#include "game/mpkillcam.h"
#include "game/mpplayers.h"
#include "game/playeranimscript.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "netgame/remoteview.h"
#include "netgame/worldgame.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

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

void blendRuleTests() {
    using game::paBlendMs;
    // The animation's own blend time, raised only by a stance change under way.
    CHECK(paBlendMs(10, true, false, false, 0) == 10);
    CHECK(paBlendMs(10, true, true, true, 0) == 10);
    CHECK(paBlendMs(10, true, false, false, 300) == 300);
    // None of its own: 120 into a moving animation, 250 out of one, 170 else.
    CHECK(paBlendMs(-1, true, true, false, 0) == 120);
    CHECK(paBlendMs(-1, true, true, true, 0) == 120);
    CHECK(paBlendMs(-1, true, false, true, 0) == 250);
    CHECK(paBlendMs(-1, true, false, false, 0) == 170);
    CHECK(paBlendMs(0, true, false, false, 0) == 170);
    CHECK(paBlendMs(-1, true, true, false, 400) == 400);
    // A part that ends: 200, 250 out of a moving animation.
    CHECK(paBlendMs(-1, false, false, false, 0) == 200);
    CHECK(paBlendMs(-1, false, false, true, 0) == 250);
    CHECK(paBlendMs(-1, false, false, false, 320) == 320);
}

struct Fixture {
    fs::Vfs vfs;
    std::unique_ptr<game::AnimLibrary> lib;
    game::PlayerAnimScript script;
    assets::XModelParts parts;
    const game::AnimTree* tree = nullptr;
    bool ok = false;

    explicit Fixture(const char* main) {
        vfs.mountDirectory(main);
        lib = std::make_unique<game::AnimLibrary>(vfs);
        const auto bytes = vfs.read("mp/playeranim.script");
        if (!bytes || !script.parse(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()))) return;
        const auto md = vfs.read("xmodel/playerbody_american_normandy01");
        if (!md) return;
        const auto xm = assets::parseXModel(*md);
        const auto pd = vfs.read("xmodelparts/" + xm.lods.at(0).name);
        if (!pd) return;
        parts = assets::parseXModelParts(*pd);
        tree = lib->tree("multiplayer");
        ok = tree != nullptr;
    }
    int bone(const char* name) const {
        for (size_t i = 0; i < parts.bones.size(); ++i)
            if (parts.bones[i].name == name) return int(i);
        return -1;
    }
};

// A body of the multiplayer tree and its clock.
struct Body {
    Fixture& f;
    game::AnimState anim;
    game::MpPlayerAnim st;
    int64_t now = 10000;
    explicit Body(Fixture& fx) : f(fx), anim(*fx.tree, *fx.lib) {}
    // An event's command, and the command of the move type's step.
    int play(const game::PaCommand& cmd, bool forced = false) { return game::playPaCommand(anim, *f.lib, &st, cmd, true, now, forced); }
    int move(const game::PaCommand& cmd) { return game::playPaCommand(anim, *f.lib, &st, cmd, false, now); }
    void step(int ms) {
        for (int t = 0; t < ms; t += 50) {
            now += 50;
            if (st.torsoActive && now >= st.torsoHeldUntilMs) game::paEndTorso(anim, *f.lib, st, now);
            anim.update(0.05f, [](const std::string&, const std::string&) {});
        }
    }
    float weight(const char* node) const { return anim.weight(f.tree->find(node)); }
    float blendLeft(int node) const { return anim.nodeStates()[size_t(node)].blendLeft; }
    // How far the bone's rotation is from the other body's, in degrees.
    float angleTo(const Body& o, const char* boneName) const {
        const int b = f.bone(boneName);
        if (b < 0) return 999.0f;
        const auto p = anim.pose(f.parts), q = o.anim.pose(f.parts);
        const auto& x = p.rotation[size_t(b)];
        const auto& y = q.rotation[size_t(b)];
        const float nx = std::sqrt(x.x * x.x + x.y * x.y + x.z * x.z + x.w * x.w), ny = std::sqrt(y.x * y.x + y.y * y.y + y.z * y.z + y.w * y.w);
        const float d = std::fabs(x.x * y.x + x.y * y.y + x.z * y.z + x.w * y.w) / (nx * ny);
        return 2.0f * std::acos(std::min(d, 1.0f)) * 57.29578f;
    }
};

game::PaCommand command(game::PaBody body, const char* anim, int blendMs = -1) {
    game::PaCommand c;
    game::PaPart p;
    p.body = body, p.anim = anim, p.blendMs = blendMs;
    c.parts.push_back(p);
    return c;
}

// The torso's throw over the legs' run (the standing throw of a moving player, playeranim.script EVENTS, GRENADES).
void torsoOverLegsTests(Fixture& f) {
    const game::PaCommand run = command(game::PaBody::Both, "pb_combatrun_forward_loop");
    const game::PaCommand throwTorso = command(game::PaBody::Torso, "pt_stand_grenade_throw", 10);
    CHECK(f.tree->find("pb_combatrun_forward_loop") > 0 && f.tree->find("pt_stand_grenade_throw") > 0);
    Body mixed(f), legsOnly(f), torsoOnly(f);
    mixed.move(run), legsOnly.move(run);
    mixed.step(600), legsOnly.step(600);
    CHECK(std::fabs(mixed.weight("legs") - 1.0f) < 0.001f && mixed.weight("torso") == 0.0f);
    mixed.play(throwTorso, true), torsoOnly.play(throwTorso, true);
    CHECK(mixed.st.torsoActive);
    float worstArm = 0, worstLeg = 0, armFromRun = 0;
    for (int t = 100; t <= 1000; t += 100) {
        mixed.step(100), legsOnly.step(100), torsoOnly.step(100);
        if (t == 100) { // the nodes' weights once the blend (10 ms) is over
            std::cout << "torso throw over the run: torso node " << mixed.weight("torso") << ", legs node " << mixed.weight("legs") << "\n";
            CHECK(std::fabs(mixed.weight("torso") - 1.0f) < 0.001f);
            CHECK(std::fabs(mixed.weight("legs") - 0.01f) < 0.001f);
        }
        for (const char* b : {"j_shoulder_ri", "j_elbow_ri", "j_shoulder_le", "j_elbow_le", "j_spine4"}) {
            worstArm = std::max(worstArm, mixed.angleTo(torsoOnly, b));
            armFromRun = std::max(armFromRun, mixed.angleTo(legsOnly, b));
        }
        for (const char* b : {"j_hip_ri", "j_knee_ri", "j_hip_le", "j_knee_le"}) worstLeg = std::max(worstLeg, mixed.angleTo(legsOnly, b));
    }
    std::cout << "torso throw over the run: the arms are at most " << worstArm << " degrees from the throw alone (up to " << armFromRun
              << " from the run alone), the legs at most " << worstLeg << " from the run alone\n";
    CHECK(armFromRun > 30.0f);  // the throw is not the run's arm swing
    CHECK(worstArm < 2.0f);     // the upper body follows the throw (half way between the two before the node weights)
    CHECK(worstLeg < 0.5f);     // the legs keep running
    // The throw's hold ran out (1250 ms): the torso falls back to the legs' animation.
    mixed.step(600);
    CHECK(!mixed.st.torsoActive);
    CHECK(mixed.weight("torso") == 0.0f && std::fabs(mixed.weight("legs") - 1.0f) < 0.001f);
    legsOnly.step(600);
    CHECK(mixed.angleTo(legsOnly, "j_shoulder_ri") < 0.5f && mixed.angleTo(legsOnly, "j_elbow_ri") < 0.5f);
    // A "both" animation over a held torso animation leaves the torso; with none held it ends it.
    Body both(f);
    both.move(run);
    both.step(300);
    both.play(throwTorso, true);
    both.step(200);
    both.play(command(game::PaBody::Both, "pb_stand_grenade_throw", 10));
    CHECK(both.st.torsoActive && std::fabs(both.weight("legs") - 0.01f) < 0.001f);
    both.step(1300);
    both.play(command(game::PaBody::Both, "pb_stand_grenade_throw", 10));
    both.step(100);
    CHECK(!both.st.torsoActive && std::fabs(both.weight("legs") - 1.0f) < 0.001f && both.weight("torso") == 0.0f);
    // Forced, a "both" animation ends a held torso animation and holds the torso for its duration: the upper body is the
    // throw's. Meanwhile the torso takes no unforced animation (a flinch), 49 ms before the end it does.
    Body forced(f), alone(f);
    const game::PaCommand reload = command(game::PaBody::Torso, "pt_reload_stand_rifle");
    game::PaCommand standThrow = command(game::PaBody::Both, "pb_stand_grenade_throw", 10);
    standThrow.durationMs = 1250;
    const game::PaCommand flinch = command(game::PaBody::Torso, "pt_flinch_back");
    CHECK(f.tree->find("pt_reload_stand_rifle") > 0 && f.tree->find("pt_flinch_back") > 0);
    forced.move(command(game::PaBody::Both, "pb_stand_alert")), alone.move(command(game::PaBody::Both, "pb_stand_alert"));
    forced.step(300), alone.step(300);
    forced.play(reload, true);
    forced.step(400), alone.step(400);
    CHECK(forced.st.torsoActive && forced.st.torsoHeldUntilMs > forced.now + 1000);
    forced.play(standThrow, true), alone.play(standThrow, true);
    CHECK(!forced.st.torsoActive && forced.st.torsoHeldUntilMs == forced.now + 1250 + game::kPaHoldPadMs);
    forced.step(400), alone.step(400);
    CHECK(forced.weight("torso") == 0.0f && std::fabs(forced.weight("legs") - 1.0f) < 0.001f);
    float worst = 0;
    for (const char* b : {"j_shoulder_ri", "j_elbow_ri", "j_shoulder_le", "j_elbow_le", "j_spine4"}) worst = std::max(worst, forced.angleTo(alone, b));
    std::cout << "a forced throw on both over a held reload: the arms are at most " << worst << " degrees from the throw alone\n";
    CHECK(worst < 0.5f);
    forced.play(flinch);
    CHECK(!forced.st.torsoActive);
    forced.step(850); // 1250 of the 1250 ms: 50 ms of the hold left
    forced.play(flinch);
    CHECK(!forced.st.torsoActive);
    forced.now += 1; // 49 ms left
    forced.play(flinch);
    CHECK(forced.st.torsoActive && forced.st.torsoNode == f.tree->find("pt_flinch_back"));
    // A held torso animation refuses an unforced torso animation and takes a forced one.
    Body torso(f);
    torso.move(run);
    torso.play(throwTorso, true);
    torso.step(100);
    torso.play(flinch);
    CHECK(torso.st.torsoNode == f.tree->find("pt_stand_grenade_throw"));
    torso.play(reload, true);
    CHECK(torso.st.torsoNode == f.tree->find("pt_reload_stand_rifle"));
}

// The stock script's blend times (per animation) and stance groups, and the times the parts blend with.
void blendTimeTests(Fixture& f) {
    game::PaContext gun;
    gun.weaponClass = "smg", gun.playerAnimType = "thompson";
    game::PaContext nade;
    nade.weaponClass = "grenade", nade.playerAnimType = "other", nade.firing = true;
    auto item = [&](const char* moveType) {
        game::PaContext c = gun;
        c.moveType = moveType;
        return f.script.animation(moveType, c);
    };
    auto thrown = [&](const char* moveType) {
        game::PaContext c = nade;
        c.moveType = moveType;
        return f.script.event("fireweapon", c);
    };
    const game::PaItem *idle = item("idle"), *run = item("run"), *crouch = item("idlecr"), *prone = item("idleprone");
    const game::PaItem *standThrow = thrown("idle"), *runThrow = thrown("run"), *crouchThrow = thrown("idlecr");
    CHECK(idle && run && crouch && prone && standThrow && runThrow && crouchThrow);
    if (!idle || !run || !crouch || !prone || !standThrow || !runThrow || !crouchThrow) return;
    const game::PaPart &pIdle = idle->commands[0].parts[0], &pRun = run->commands[0].parts[0], &pCrouch = crouch->commands[0].parts[0];
    const game::PaPart &pStandThrow = standThrow->commands[0].parts[0], &pRunThrow = runThrow->commands[0].parts[0];
    const game::PaPart& pCrouchThrow = crouchThrow->commands[0].parts[0];
    std::cout << "idle " << pIdle.anim << ", run " << pRun.anim << ", crouch " << pCrouch.anim << "; throws " << pStandThrow.anim << " / " << pRunThrow.anim
              << " / " << pCrouchThrow.anim << "\n";
    // Blend times belong to the animation: the standing throws have 10 ms (also where the file gives the stick grenade's item none).
    CHECK(pStandThrow.anim == "pb_stand_grenade_throw" && pStandThrow.body == game::PaBody::Both && pStandThrow.blendMs == 10);
    CHECK(pRunThrow.anim == "pt_stand_grenade_throw" && pRunThrow.body == game::PaBody::Torso && pRunThrow.blendMs == 10);
    CHECK(pCrouchThrow.anim == "pb_crouch_grenade_throw" && pCrouchThrow.blendMs == -1);
    {
        game::PaContext c = nade;
        c.playerAnimType = "stickgrenade", c.moveType = "idle";
        const game::PaItem* stick = f.script.event("fireweapon", c);
        CHECK(stick && stick != standThrow && stick->commands[0].parts[0].anim == "pb_stand_grenade_throw" && stick->commands[0].parts[0].blendMs == 10);
    }
    CHECK(pIdle.blendMs == -1 && pRun.blendMs == -1);
    // Stance groups: the crouched idle and the prone idle; a throw only events play is in none.
    CHECK(pIdle.stance == 0 && pRun.stance == 0 && pCrouch.stance == game::kPaStanceCrouch && prone->commands[0].parts[0].stance == game::kPaStanceProne);
    CHECK(pCrouchThrow.stance == 0 && pStandThrow.stance == 0);

    Body b(f);
    b.move(idle->commands[0]);
    CHECK(b.st.legsBlendMs == 0); // the first animation of the legs comes at once
    b.step(500);
    b.move(run->commands[0]);
    CHECK(b.st.legsBlendMs == 120); // into a moving animation
    b.step(500);
    b.move(idle->commands[0]);
    CHECK(b.st.legsBlendMs == 250); // out of one
    b.step(500);
    b.play(standThrow->commands[0], true);
    CHECK(b.st.legsBlendMs == 10); // its own
    CHECK(std::fabs(b.blendLeft(b.st.legsNode) - 0.010f) < 0.0005f);
    b.step(1300);
    b.move(idle->commands[0]);
    CHECK(b.st.legsBlendMs == 170);
    b.step(500);
    // A stance change: 400 ms from the legs' change of group, for the legs and the torso.
    b.move(crouch->commands[0]);
    CHECK(b.st.legsBlendMs == 400 && b.st.stanceBlendUntilMs == b.now + 400);
    b.step(100);
    b.play(runThrow->commands[0], true);
    CHECK(std::fabs(b.blendLeft(b.st.torsoNode) - 0.300f) < 0.0005f); // the time left of the change, above the throw's own 10 ms
    b.step(1600); // past the hold (1300 ms) and the 200 ms the torso takes to end
    CHECK(!b.st.torsoActive);
    b.play(runThrow->commands[0], true);
    CHECK(std::fabs(b.blendLeft(b.st.torsoNode) - 0.010f) < 0.0005f);
    b.step(200);
    // A crouched "both" throw leaves the crouch group (only events play it): the 400 ms again.
    b.play(crouchThrow->commands[0], true);
    CHECK(b.st.legsBlendMs == 400);
    // The torso's end: 200 ms.
    Body e(f);
    e.move(idle->commands[0]);
    e.step(500);
    e.play(runThrow->commands[0], true);
    e.step(300);
    e.now = e.st.torsoHeldUntilMs;
    game::paEndTorso(e.anim, *f.lib, e.st, e.now);
    CHECK(!e.st.torsoActive && std::fabs(e.blendLeft(f.tree->find("torso")) - 0.200f) < 0.0005f);
}

// A landing and a throw in one server frame (a bot that lands and lets its grenade go): the server's legs play the throw, and
// the legs animation it sends the other clients is no longer the landing, so the puppet plays the throw too.
void landThrowTests(const fs::Vfs& vfs) {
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
    auto name = [&](int n) { return n > 0 && size_t(n) < tree.nodes().size() ? tree.nodes()[size_t(n)].name : std::string("-"); };

    World view(vfs, "mp_toujane", true);
    view.mpStartRemote();
    netgame::RemoteView rv;
    net::ClientSnapshot snap;
    snap.valid = true;
    int eventSeq = 0;
    auto step = [&](int frames, int weaponState, int legsEvent = 0) {
        for (int i = 0; i < frames; ++i) {
            game::MpViewState vs;
            vs.onGround = true;
            vs.weaponState = weaponState;
            vs.animEventSeq = eventSeq;
            if (legsEvent != 0 && i == 0) vs.animEvent = legsEvent, vs.animEventForced = true, vs.animEventSeq = ++eventSeq;
            host.mpSetViewState(c, vs);
            host.frame();
            game.forwardToClients();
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
    step(10, 0);
    const int slot = netgame::RemoteView::worldSlot(c, watcher);
    const game::MpClient& pc = view.mpState().clients[size_t(slot)];
    CHECK(pc.ent && pc.ent->anim);
    if (!pc.ent || !pc.ent->anim) return;
    // A landing alone reaches the puppet (the server sends its animation).
    step(1, 0, 5);
    const std::string land = name(cl.anim.legsNode);
    CHECK(land.find("land") != std::string::npos && (host.mpLegsAnimWire(c) & 1023 & ~0x200) == cl.anim.legsNode);
    bool puppetLanded = name(pc.anim.legsNode) == land;
    for (int i = 0; i < 3 && !puppetLanded; ++i) {
        step(1, 0);
        puppetLanded = name(pc.anim.legsNode) == land;
    }
    std::cout << "a landing: server " << land << ", puppet " << (puppetLanded ? "the same" : "not") << "\n";
    CHECK(puppetLanded);
    step(40, 0);
    // The landing and the throw in one frame.
    host.mpPushClientEvent(c, game::mpev::kPrepOffhand, kGrenade);
    step(6, 13);
    host.mpPushClientEvent(c, game::mpev::kUseOffhand, kGrenade);
    step(1, 15, 5);
    const std::string server = name(cl.anim.legsNode);
    const int wire = host.mpLegsAnimWire(c);
    step(2, 15);
    std::cout << "a landing and a throw in one frame: server " << server << " (sends legs animation " << (wire & 1023 & ~0x200) << "), puppet "
              << name(pc.anim.legsNode) << "\n";
    CHECK(server == "pb_stand_grenade_throw");
    CHECK(wire == 0); // not the landing the throw replaced
    CHECK(name(pc.anim.legsNode) == "pb_stand_grenade_throw");
    // The server's record of the throw animation (1250 ms from the throw, three frames ago) and of its swing, which the bots
    // wait for.
    CHECK(cl.anim.throwOnLegs && cl.anim.throwUntilMs == host.timeMs() - 100 + 1250 && cl.anim.throwSwingUntilMs == host.timeMs() - 100 + 750);
    // A landing after the throw (a later frame) replaces it, as a forced event does.
    step(4, 0);
    step(1, 0, 5);
    CHECK(name(cl.anim.legsNode).find("land") != std::string::npos);
    puppetLanded = name(pc.anim.legsNode).find("land") != std::string::npos;
    for (int i = 0; i < 3 && !puppetLanded; ++i) {
        step(1, 0);
        puppetLanded = name(pc.anim.legsNode).find("land") != std::string::npos;
    }
    CHECK(puppetLanded);
    step(40, 0);

    // A reload, and a throw standing still while the reload's animation still holds the torso: the throw ends it, on the
    // server and on the watcher's puppet.
    game::MpClient& scl = const_cast<game::MpClient&>(cl);
    const std::string gun = cl.ent->obj->get("$weapon").toString();
    auto torsoName = [&](const game::MpPlayerAnim& a) { return a.torsoActive ? name(a.torsoNode) : std::string("-"); };
    scl.animInput.reloaded = true;
    host.mpPushClientEvent(c, game::mpev::kReload, gun);
    step(3, 5);
    std::cout << "a reload (" << gun << "): server torso " << torsoName(cl.anim) << ", puppet torso " << torsoName(pc.anim) << "\n";
    CHECK(torsoName(cl.anim).find("reload") != std::string::npos && torsoName(pc.anim).find("reload") != std::string::npos);
    host.mpPushClientEvent(c, game::mpev::kPrepOffhand, kGrenade);
    step(6, 13);
    CHECK(cl.anim.torsoActive && cl.anim.torsoHeldUntilMs > host.timeMs() + 300); // the reload is still held
    CHECK(pc.anim.torsoActive);
    host.mpPushClientEvent(c, game::mpev::kUseOffhand, kGrenade);
    step(1, 15);
    CHECK(name(cl.anim.legsNode) == "pb_stand_grenade_throw" && !cl.anim.torsoActive);
    CHECK(cl.anim.torsoHeldUntilMs == cl.anim.throwUntilMs + game::kPaHoldPadMs && cl.anim.throwUntilMs == host.timeMs() + 1250);
    CHECK(cl.anim.legsHeldUntilMs == cl.anim.torsoHeldUntilMs); // the duration and 50 ms for both
    step(2, 15);
    std::cout << "a throw standing still during the reload: server legs " << name(cl.anim.legsNode) << " torso " << torsoName(cl.anim)
              << ", puppet legs " << name(pc.anim.legsNode) << " torso " << torsoName(pc.anim) << "\n";
    CHECK(name(cl.anim.legsNode) == "pb_stand_grenade_throw" && !cl.anim.torsoActive);
    CHECK(name(pc.anim.legsNode) == "pb_stand_grenade_throw" && !pc.anim.torsoActive);
    step(40, 0);

    // A hit while the grenade is held (the standing idle flinches), then the throw: the flinch the step chooses again when
    // the weapon class changes back does not replace the throw, nor does it in the frames after.
    auto showsThrow = [&](const game::MpPlayerAnim& a) {
        return (a.torsoActive ? name(a.torsoNode) : name(a.legsNode)).find("grenade_throw") != std::string::npos;
    };
    host.mpPushClientEvent(c, game::mpev::kPrepOffhand, kGrenade);
    step(4, 13);
    scl.damageTimerMs = scl.damageDurationMs = 450; // flinches for nine frames
    scl.flinchYaw = 180.0f;
    step(2, 13);
    std::cout << "a hit with the grenade in the hand: server torso " << torsoName(cl.anim) << "\n";
    CHECK(torsoName(cl.anim).find("flinch") != std::string::npos);
    host.mpPushClientEvent(c, game::mpev::kUseOffhand, kGrenade);
    step(1, 15);
    const std::string atThrow = cl.anim.torsoActive ? torsoName(cl.anim) : name(cl.anim.legsNode);
    CHECK(showsThrow(cl.anim));
    step(3, 15);
    std::cout << "the throw of a flinching client: server shows " << atThrow << ", three frames later "
              << (cl.anim.torsoActive ? torsoName(cl.anim) : name(cl.anim.legsNode)) << "\n";
    CHECK(scl.damageTimerMs > 0 && showsThrow(cl.anim)); // still flinching by its move type
}

// Bots against each other: no throw animation of a bot that stays alive is replaced during its swing (the first three fifths)
// by what the bot does itself: a shot, a reload, a melee blow, a jump, a leap of its path. After the swing the bot may fire
// again (the throw is then counted as shortened). A jump or landing animation of the movement that ends a throw (a drop the
// bot walked off) is counted apart: the engine's rule, which the bots cannot foresee.
void botTests(fs::Vfs& vfs) {
    World w(vfs, "mp_toujane", true);
    w.vm().setLoopGuardIterations(200000u);
    w.cvars["mapname"] = "mp_toujane";
    w.cvars["scr_dm_timelimit"] = "0";
    w.cvars["scr_dm_scorelimit"] = "0";
    w.mpStart("dm");
    (void)w.mpNav();
    const int c0 = w.mpConnect("player");
    w.mpBegin(c0);
    w.frame();
    w.mpSetBotSkill(3);
    std::vector<int> bots;
    for (int i = 0; i < 8; ++i) bots.push_back(w.mpAddBot());
    const game::AnimTree* tree = w.animLibrary().tree("multiplayer");
    CHECK(tree);
    if (!tree) return;
    auto name = [&](int n) { return n > 0 && size_t(n) < tree->nodes().size() ? tree->nodes()[size_t(n)].name : std::string("-"); };
    struct Open { int64_t until = 0, swingUntil = 0; bool onLegs = false; int node = 0; int64_t start = 0; };
    std::map<int, Open> open;
    std::map<int, int64_t> lastUntil; // by client: the throw last counted
    int throwsSeen = 0, full = 0, shortened = 0, shortenedMoved = 0, died = 0, cut = 0, fell = 0, ownJumps = 0;
    const int wanted = 300, maxFrames = 20 * 3000;
    int frames = 0;
    for (; frames < maxFrames && full + shortened + cut + fell < wanted; ++frames) {
        w.frame();
        const int64_t now = w.timeMs();
        for (int c : bots) {
            const game::MpClient& cl = w.mpState().clients[size_t(c)];
            const bool alive = cl.ent && cl.ent->obj->get("sessionstate").toString() == "playing";
            auto it = open.find(c);
            if (it != open.end()) {
                Open& o = it->second;
                // The bot's own jump press during its throw animation (a jump it chose, or the leap of a path link).
                if (const game::MpBot* bot = w.mpBot(c); alive && bot && bot->jumpLatch) {
                    ++ownJumps;
                    std::cout << "  jump press: t=" << now << " client " << c << " " << (now - o.start) << " ms after its throw\n";
                }
                const bool restarted = alive && cl.anim.throwUntilMs != o.until && cl.anim.throwUntilMs > now; // the next throw
                const bool visible = alive && (o.onLegs ? cl.anim.legsNode == o.node && !cl.anim.torsoActive : cl.anim.torsoActive && cl.anim.torsoNode == o.node);
                // What replaced it: a jump or a landing of the movement (a drop, a leap of the path; the shipped animations
                // of the jump, jumpbk and land events), or anything else.
                const std::string legs = alive ? name(cl.anim.legsNode) : std::string();
                const bool moved = (legs.find("jump") != std::string::npos || legs.find("chicken_dance") != std::string::npos) &&
                                   (o.onLegs || !cl.anim.torsoActive);
                if (!alive) {
                    ++died;
                    open.erase(it);
                } else if (now + 50 >= o.until || restarted) {
                    ++full;
                    open.erase(it);
                } else if (!visible && now >= o.swingUntil) {
                    ++shortened;
                    if (moved) ++shortenedMoved;
                    open.erase(it);
                } else if (!visible) {
                    ++(moved ? fell : cut);
                    std::cout << (moved ? "  fell" : "  cut") << ": t=" << now << " client " << c << " " << name(o.node) << " after " << (now - o.start) << " of " << (o.until - o.start) << " ms by legs "
                              << name(cl.anim.legsNode) << " torso " << (cl.anim.torsoActive ? name(cl.anim.torsoNode) : "-") << "\n";
                    open.erase(it);
                }
            }
        }
        for (int c : bots) {
            const game::MpClient& cl = w.mpState().clients[size_t(c)];
            const bool alive = cl.ent && cl.ent->obj->get("sessionstate").toString() == "playing";
            if (!alive || open.count(c) || cl.anim.throwUntilMs <= now + 50 || cl.anim.throwUntilMs == lastUntil[c]) continue;
            Open o;
            o.until = cl.anim.throwUntilMs, o.swingUntil = cl.anim.throwSwingUntilMs, o.onLegs = cl.anim.throwOnLegs, o.start = now;
            o.node = o.onLegs ? cl.anim.legsNode : cl.anim.torsoNode;
            lastUntil[c] = o.until;
            if (name(o.node).find("grenade_throw") == std::string::npos) { // the throw never showed
                ++cut;
                std::cout << "  never started: t=" << now << " client " << c << " legs " << name(cl.anim.legsNode) << " torso " << (cl.anim.torsoActive ? name(cl.anim.torsoNode) : "-") << "\n";
                continue;
            }
            ++throwsSeen;
            open[c] = o;
        }
    }
    std::cout << "bots: " << throwsSeen << " throws in " << frames / 20 << " s: " << full << " played to the end, " << shortened
              << " replaced after the swing (" << shortenedMoved << " by a jump or a landing), " << cut << " replaced during it, " << fell << " ended by a jump or a landing, " << died
              << " ended by the thrower's death\n";
    CHECK(full + shortened + cut + fell >= wanted);
    CHECK(cut == 0);
    CHECK(ownJumps == 0);
}

} // namespace

int main() {
    blendRuleTests();
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    {
        Fixture f(main);
        CHECK(f.ok);
        if (f.ok) {
            torsoOverLegsTests(f);
            blendTimeTests(f);
        }
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    landThrowTests(vfs);
    botTests(vfs);
    std::cout << (failures ? "mpthrowlive: FAILED\n" : "mpthrowlive: ok\n");
    return failures ? 1 : 0;
}
