// A bot on a map machine gun stands at the gun (docs/spec/mp-players.md "On a turret", "The gunner's place"). Headless, on
// mp_carentan (dm) with a listen server and a watching network client, for a sandbag MG42 and a .30 cal:
//   - the bot walks to the gun and gets on it; its legs play the stand turret animation, posed (no reference pose);
//   - it stands where the posed animation puts it: behind the gun, its hands at the gun's grips (tag_weapon), on the ground,
//     facing along the barrel; a bullet at its head hits it there (the hit boxes are the drawn body's);
//   - the watcher's puppet of it is drawn at the same place, facing the same way.
// Needs IW2_MAIN.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

#include "fs/vfs.h"
#include "game/collision.h"
#include "game/mpbots.h"
#include "game/mpplayers.h"
#include "game/world.h"
#include "netgame/remoteview.h"
#include "netgame/worldgame.h"

namespace {

iw2::game::Entity* byNumber(iw2::game::World& w, int n) {
    for (const auto& e : w.entities())
        if (e->number == n) return e.get();
    return nullptr;
}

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
using game::Vec3;
using game::World;

Vec3 originOf(const Entity* e) { return e && e->obj->get("origin").isVector() ? e->obj->get("origin").asVector() : Vec3{0, 0, 0}; }
float flat(const Vec3& a, const Vec3& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); }
float yawDiff(float a, float b) { return std::fabs(std::remainder(a - b, 360.0f)); }

void gunnerTest(const fs::Vfs& vfs, const std::string& weapon) {
    World host(vfs, "mp_carentan", true);
    host.vm().setLoopGuardIterations(200000u);
    host.cvars["mapname"] = "mp_carentan";
    host.cvars["scr_dm_timelimit"] = "0";
    host.mpStart("dm");
    const int local = host.mpConnect("host");
    host.mpBegin(local); // stays a spectator: nobody for the bot to fight
    host.frame();
    netgame::WorldGame game(&host, "mp_carentan", "dm", 7, 8);
    game.worldOwnedByHost = true;
    CHECK(game.clientConnect(1, "\\name\\watcher"));
    const int watcher = game.clientNumber(1);
    host.mpBegin(watcher);
    host.frame();
    const int bot = host.mpAddBot();
    CHECK(bot >= 0);
    if (bot < 0) return;
    host.mpBotSetCombat(bot, false);
    for (int i = 0; i < 40; ++i) host.frame();
    Entity* be = host.mpClientEntity(bot);
    CHECK(be && be->obj->get("sessionstate").toString() == "playing");
    if (!be) return;

    // The gun: the first of the weapon the bots can use.
    const auto& turrets = host.mpBotTurrets();
    int idx = -1;
    for (size_t i = 0; i < turrets.size() && idx < 0; ++i) {
        const Entity* te = byNumber(host, turrets[i].entity);
        if (te && te->turret && te->turret->weapon == weapon && turrets[i].node >= 0) idx = int(i);
    }
    CHECK(idx >= 0);
    if (idx < 0) return;
    const game::BotTurret& bt = turrets[size_t(idx)];
    Entity* t = byNumber(host, bt.entity);

    // The bot at the place to use it from, on its way to the gun.
    be->obj->set("origin", script::Value(bt.usePos));
    host.frame();
    game::MpBot* mb = host.mpBot(bot);
    CHECK(mb != nullptr);
    if (!mb) return;
    int f = 0;
    for (; f < 20 * 15 && !host.mpClientOnTurret(bot); ++f) {
        if (mb->detour.kind != game::BotDetour::Turret) {
            mb->detour = {};
            mb->detour.kind = game::BotDetour::Turret;
            mb->detour.entity = bt.entity;
            mb->detour.turret = idx;
            mb->detour.pos = bt.usePos;
            mb->detour.radius = 12.0f;
            mb->detour.use = true;
            mb->detour.sinceMs = host.debugTimeMs();
            mb->detour.untilMs = host.debugTimeMs() + 10000;
        }
        host.frame();
    }
    CHECK(host.mpClientOnTurret(bot) && host.mpTurretOf(bot) == t);
    if (!host.mpClientOnTurret(bot)) {
        std::cerr << weapon << ": the bot did not get on the gun\n";
        return;
    }
    for (int i = 0; i < 20; ++i) host.frame();

    // Stance and animation.
    const game::MpClient& cl = host.mpState().clients[size_t(bot)];
    const game::AnimTree& tree = be->anim->tree();
    const int aim = tree.find("standmg42_aim"), fire = tree.find("standmg42_fire");
    CHECK(cl.anim.legsNode == aim || cl.anim.legsNode == fire);
    CHECK(host.mpTurretPoseNode(bot) == cl.anim.legsNode);
    CHECK((cl.turretUse.eFlags & 0x300u) == 0x300u); // the stand turret's stance (eFlags 0x300)

    // The place: behind the gun, the hands at its grips, on the ground, facing along the barrel.
    const Vec3 o = originOf(be), to = originOf(t), ta = t->obj->get("angles").asVector();
    const float aimYaw = ta[1] + t->turret->yaw;
    const float ar = aimYaw * 3.14159265f / 180.0f;
    const float along = (o[0] - to[0]) * std::cos(ar) + (o[1] - to[1]) * std::sin(ar);
    Vec3 grip{}, handL{}, handR{}, head{};
    CHECK(host.entityTagPosition(t->number, "tag_weapon", grip));
    CHECK(host.entityTagPosition(be->number, "j_wrist_le", handL));
    CHECK(host.entityTagPosition(be->number, "j_wrist_ri", handR));
    CHECK(host.entityTagPosition(be->number, "j_head", head));
    const float dl = std::hypot(handL[0] - grip[0], handL[1] - grip[1], handL[2] - grip[2]);
    const float dr = std::hypot(handR[0] - grip[0], handR[1] - grip[1], handR[2] - grip[2]);
    const game::TraceResult down = host.collision().trace(Vec3{o[0], o[1], o[2] + 30}, Vec3{o[0], o[1], o[2] - 100}, {0, 0, 0}, {0, 0, 0}, 0x2810011u, be->number);
    const float ground = o[2] + 30.0f - 130.0f * down.fraction;
    const float faceYaw = be->obj->get("angles").asVector()[1];
    std::cout << weapon << ": gun at " << to[0] << " " << to[1] << " " << to[2] << " aim " << aimYaw << ", gunner at " << o[0] << " " << o[1] << " " << o[2]
              << " (" << along << " along the barrel, " << flat(o, to) << " away), faces " << faceYaw << ", hands " << dl << " / " << dr
              << " from the grips, " << o[2] - ground << " above the ground, legs " << tree.nodes()[size_t(cl.anim.legsNode)].name << "\n";
    CHECK(along < -8.0f && flat(o, to) < 60.0f);
    CHECK(dl < 8.0f && dr < 8.0f); // the pose puts the wrists on the grips (about 5; held 34 behind the gun they were 10..12 off)
    CHECK(std::fabs(o[2] - ground) < 2.0f);
    std::cout << weapon << ": head " << head[2] - o[2] << " above the feet, " << head[2] - grip[2] << " above the grips\n";
    CHECK(yawDiff(faceYaw, ta[1]) < 30.0f); // square to the gun's mount; the arms follow the barrel
    CHECK(head[2] > grip[2] + 4.0f && head[2] > o[2] + 40.0f); // up at the gun, not kneeling below it
    // A bullet from behind the gunner at his head hits him there.
    const float br = std::atan2(head[1] - to[1], head[0] - to[0]);
    const Vec3 from{head[0] + std::cos(br) * 150.0f, head[1] + std::sin(br) * 150.0f, head[2] + 4.0f};
    const Vec3 past{head[0] + (head[0] - from[0]) * 0.2f, head[1] + (head[1] - from[1]) * 0.2f, head[2] + (head[2] - from[2]) * 0.2f};
    const auto [hit, loc] = host.debugBulletLocation(from, past, nullptr);
    std::cout << weapon << ": the bullet at the head hits " << hit << " (" << loc << "), gunner " << be->number << "\n";
    CHECK(hit == be->number);

    // The gun sweeps its arcs: at every aim the hands stay on the grips and the body goes round the gun.
    float minYaw = 1e9f, maxYaw = -1e9f, worst = 0.0f;
    for (int i = 0; i < 20 * 8; ++i) {
        host.frame();
        if (!host.mpClientOnTurret(bot)) break;
        Vec3 g{}, l{}, r{};
        if (!host.entityTagPosition(t->number, "tag_weapon", g) || !host.entityTagPosition(be->number, "j_wrist_le", l) ||
            !host.entityTagPosition(be->number, "j_wrist_ri", r))
            continue;
        minYaw = std::min(minYaw, t->turret->yaw), maxYaw = std::max(maxYaw, t->turret->yaw);
        worst = std::max({worst, std::hypot(l[0] - g[0], l[1] - g[1], l[2] - g[2]), std::hypot(r[0] - g[0], r[1] - g[1], r[2] - g[2])});
    }
    std::cout << weapon << ": swept " << minYaw << " .. " << maxYaw << ", the hands at most " << worst << " from the grips\n";
    CHECK(maxYaw - minYaw > 20.0f);
    CHECK(worst < 8.0f);

    // The watcher's puppet, through the client's snapshot path (RemoteView::apply aims the gun from angles2).
    World view(vfs, "mp_carentan", true);
    view.mpStartRemote();
    const auto cs = game.configstrings();
    net::ClientSnapshot snap;
    snap.valid = true;
    netgame::RemoteView rv;
    for (int i = 0; i < 8; ++i) {
        host.frame();
        const net::SnapshotView v = game.snapshot(1);
        snap.serverTime = v.serverTime;
        snap.ps = v.ps;
        snap.entities = v.entities;
        snap.clients = v.clients;
        ++snap.messageNum;
        rv.apply(view, snap, cs, watcher, view.timeMs());
        view.mpSetRemotePlayers(netgame::RemoteView::players(snap, snap, 0.0f, watcher, cs));
        view.frame();
    }
    const int slot = netgame::RemoteView::worldSlot(bot, watcher);
    const game::MpClient& pc = view.mpState().clients[size_t(slot)];
    CHECK(pc.ent && pc.ent->anim && view.mpTurretOf(slot) != nullptr);
    if (!pc.ent) return;
    const Vec3 po = originOf(pc.ent), ho = originOf(be);
    const float pyaw = pc.ent->obj->get("angles").asVector()[1], hyaw = be->obj->get("angles").asVector()[1];
    std::cout << weapon << ": puppet at " << po[0] << " " << po[1] << " " << po[2] << " faces " << pyaw << ", the server's " << ho[0] << " " << ho[1] << " "
              << ho[2] << " faces " << hyaw << "\n";
    CHECK(flat(po, ho) < 4.0f && std::fabs(po[2] - ho[2]) < 4.0f);
    CHECK(yawDiff(pyaw, hyaw) < 5.0f);
    CHECK(pc.anim.legsNode == aim || pc.anim.legsNode == fire);
    // The puppet stays where its entity state has it, in the world frames as well (the server's pose place; this client's
    // own pose does not place it again): with an entity state that is still on its way to the gun (the server's
    // snapshots of the frame the bot got on), the body is drawn there before and after a world frame. It was moved to
    // this client's pose place in the world frames only, so it jumped between the two places every 50 ms.
    {
        auto players = netgame::RemoteView::players(snap, snap, 0.0f, watcher, cs);
        bool found = false;
        for (auto& p : players)
            if (p.client == slot) p.origin[0] += 16.0f, p.origin[1] -= 9.0f, p.yaw += 8.0f, found = true;
        CHECK(found);
        view.mpSetRemotePlayers(players);
        const Vec3 before = originOf(pc.ent);
        const float yawBefore = pc.ent->obj->get("angles").asVector()[1];
        CHECK(flat(before, po) > 15.0f);
        view.frame();
        const Vec3 after = originOf(pc.ent);
        CHECK(flat(after, before) < 0.01f && std::fabs(after[2] - before[2]) < 0.01f);
        CHECK(yawDiff(pc.ent->obj->get("angles").asVector()[1], yawBefore) < 0.01f);
        CHECK(pc.anim.legsNode == aim || pc.anim.legsNode == fire); // still posed on the gun
        view.mpSetRemotePlayers(netgame::RemoteView::players(snap, snap, 0.0f, watcher, cs));
    }
    Entity* vt = nullptr; // the watcher's copy of the gun
    for (const auto& e : view.entities())
        if (e->mapIndex == t->mapIndex && e->turret) vt = e.get();
    Vec3 vg{}, vl{};
    CHECK(vt && view.entityTagPosition(vt->number, "tag_weapon", vg) && view.entityTagPosition(pc.ent->number, "j_wrist_le", vl));
    const float vd = std::hypot(vl[0] - vg[0], vl[1] - vg[1], vl[2] - vg[2]);
    std::cout << weapon << ": the puppet's left hand " << vd << " from the grips\n";
    CHECK(vd < 8.0f); // the watcher's copy of the gun is aimed as the server's (it was 12 off while the copy ran its own think)
    // The guns nobody is on: the watcher's copies hang as the server's do (aimed by the snapshots alone).
    int idle = 0;
    for (const auto& he : host.entities()) {
        if (!he->turret || he->obj->removed || he.get() == t) continue;
        for (const auto& ve : view.entities()) {
            if (ve->mapIndex != he->mapIndex || !ve->turret) continue;
            Vec3 hf{}, vf{};
            CHECK(host.entityTagPosition(he->number, "tag_flash", hf) && view.entityTagPosition(ve->number, "tag_flash", vf));
            const float d = std::hypot(hf[0] - vf[0], hf[1] - vf[1], hf[2] - vf[2]);
            if (d >= 1.0f) std::cout << weapon << ": the idle gun " << he->number << " is drawn " << d << " off (server pitch " << he->turret->pitch << ", copy " << ve->turret->pitch << ")\n";
            CHECK(d < 1.0f);
            ++idle;
        }
    }
    CHECK(idle == 2);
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
    gunnerTest(vfs, "mg42_bipod_stand_mp");
    gunnerTest(vfs, "30cal_stand_mp");
    if (failures) std::cerr << failures << " failure(s)\n";
    else std::cout << "ok\n";
    return failures ? 1 : 0;
}
