// A leaning player is seen and hit where his body leans (docs/spec/mp-players.md "Lean and torso controls"). Headless, on
// mp_toujane (dm) with a listen server, two network clients over loopback and a bot:
//   - the controls: the lean moves the head to the side (right negative y, left positive), more at the extremes than the body's
//     root, nothing without a lean, and a prone body swings about the vertical;
//   - a corner is found where the unleaned body is hidden from a spot and the leaned head is not; a network client holds the lean
//     button there: the server's lean follows (leanf), a bullet at the leaned head hits it (the head location), a bullet at the
//     hidden body does not (the control), the bot that stands at the spot sees the leaned player and does not see him upright;
//   - a network shooter fires with the antilag on at a player who leaned out and in again within the shooter's lag: the rewound
//     body leans as the shooter's screen showed it, without the antilag the bullet goes against the upright body.
// Needs IW2_MAIN.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "assets/xmodel.h"
#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/mpbots.h"
#include "game/playerlean.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/server.h"
#include "netgame/netmove.h"
#include "netgame/worldgame.h"

namespace {

int failures = 0;
constexpr int kBig = 100000; // health that the bots' shots do not use up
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
using script::Value;

Vec3 originOf(Entity* e) { return e && e->obj->get("origin").isVector() ? e->obj->get("origin").asVector() : Vec3{0, 0, 0}; }
Vec3 add(const Vec3& a, const Vec3& b, float k = 1) { return {a[0] + b[0] * k, a[1] + b[1] * k, a[2] + b[2] * k}; }
float healthOf(Entity* e) {
    const Value v = e ? e->obj->get("health") : Value();
    return v.isNumber() ? v.asFloat() : -1;
}
int32_t angleShort(float deg) { return int32_t(std::lround(deg * 65536.0f / 360.0f)) & 0xffff; }

// The controls on the real body model.
void controlsTest(fs::Vfs& vfs) {
    const auto md = vfs.read("xmodel/playerbody_american_normandy01");
    CHECK(md.has_value());
    if (!md) return;
    const auto xm = assets::parseXModel(*md);
    const auto pd = vfs.read("xmodelparts/" + xm.lods.at(0).name);
    CHECK(pd.has_value());
    if (!pd) return;
    const assets::XModelParts parts = assets::parseXModelParts(*pd);
    const assets::XPose bind = assets::bindPose(parts);
    auto bone = [&](const char* n) {
        for (size_t i = 0; i < parts.bones.size(); ++i)
            if (parts.bones[i].name == n) return int(i);
        return -1;
    };
    const int head = bone("j_head"), root = bone("tag_origin"), pelvis = bone("pelvis");
    CHECK(head >= 0 && root >= 0 && pelvis >= 0);
    if (head < 0 || root < 0 || pelvis < 0) return;
    // No lean: the pose itself.
    const assets::XPose none = game::applyPlayerLean(parts, bind, 0.0f, game::LeanStance::Stand);
    CHECK(none.position[size_t(head)] == bind.position[size_t(head)]);
    for (const float lean : {0.5f, -0.5f, 0.25f}) {
        const assets::XPose p = game::applyPlayerLean(parts, bind, lean, game::LeanStance::Stand);
        const float dy = p.position[size_t(head)][1] - bind.position[size_t(head)][1];
        const float dz = p.position[size_t(head)][2] - bind.position[size_t(head)][2];
        std::cout << "lean " << lean << ": head moves " << dy << " sideways, " << dz << " in height\n";
        // Right (positive leanf) is toward negative y, left toward positive y; the head sticks out by about the eye's offset.
        CHECK(lean > 0 ? dy < -0.55f * 20.0f * std::fabs(lean) : dy > 0.55f * 20.0f * std::fabs(lean));
        CHECK(std::fabs(dy) < 40.0f && dz > -12.0f && dz < 1.0f);
        // The body does not slide off its origin: the pelvis stays within a few units.
        CHECK(std::fabs(p.position[size_t(pelvis)][1] - bind.position[size_t(pelvis)][1]) < 6.0f);
    }
    // Crouched, a left lean shifts the root further than a right one (the original's 12.5 against 2.5).
    {
        const auto left = game::playerLeanControls(-0.5f, game::LeanStance::Crouch);
        const auto right = game::playerLeanControls(0.5f, game::LeanStance::Crouch);
        CHECK(left.rootShift[1] > 0 && right.rootShift[1] < 0 && left.rootShift[1] > -right.rootShift[1] * 3.0f);
    }
    // Prone the upper body swings about the vertical axis: the head moves sideways, not in height.
    {
        const assets::XPose p = game::applyPlayerLean(parts, bind, 0.25f, game::LeanStance::Prone);
        const auto& a = p.position[size_t(head)];
        const auto& b = bind.position[size_t(head)];
        std::cout << "prone lean: head moves " << a[0] - b[0] << " " << a[1] - b[1] << " " << a[2] - b[2] << "\n";
        CHECK(std::hypot(a[0] - b[0], a[1] - b[1]) > 3.0f);
    }
}

// A listen server with network clients; client i's commands carry the server time minus lag[i].
struct Game {
    World host;
    netgame::WorldGame game;
    net::Server server;
    std::vector<std::unique_ptr<net::GameClient>> clients;
    std::vector<net::UserCmd> cmds;
    std::vector<int> lag;
    int64_t now = 1000;

    Game(fs::Vfs& vfs) : host(vfs, "mp_toujane", true), game(nullptr, "", "", 7, 8), server(game, 5) {
        server.snapshotHz = 20;
        host.vm().setLoopGuardIterations(200000u);
        host.cvars["mapname"] = "mp_toujane";
        host.cvars["scr_dm_timelimit"] = "0";
        host.cvars["scr_dm_scorelimit"] = "0";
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
        c->snaps = 20;
        net::NetAddress a;
        net::NetAddress::parse("127.0.0.1:" + std::to_string(server.port()), a, 28960);
        c->connect(a, now);
        clients.push_back(std::move(c));
        cmds.emplace_back();
        lag.push_back(0);
        for (int i = 0; i < 200 && clients.back()->state() != net::ClientState::Active; ++i) frame();
        return clients.back()->state() == net::ClientState::Active ? clients.back()->clientNum : -1;
    }
    void frame() {
        for (size_t i = 0; i < clients.size(); ++i) {
            if (clients[i]->state() >= net::ClientState::Primed) {
                const net::ClientSnapshot* ls = clients[i]->latest();
                net::UserCmd c = ls ? netgame::viewCommand(cmds[i], ls->ps) : cmds[i];
                c.serverTime = int(host.timeMs()) - lag[i] + (lag[i] ? 1 : 0);
                clients[i]->sendCommand(c, now);
            }
            clients[i]->poll(now, 1);
            (void)clients[i]->takeServerCommands();
        }
        server.poll(now, 0);
        host.frame();
        server.poll(now, 0);
        now += 50;
    }
    int slotOf(int client) const {
        for (const auto& [s, n] : game.slots())
            if (n == client) return s;
        return -1;
    }
    bool clear(const Vec3& a, const Vec3& b, int skip) {
        const auto tr = host.collision().trace(a, b, {0, 0, 0}, {0, 0, 0}, game::Contents::SightMaskNoCharacters, skip);
        return tr.fraction >= 0.999f && !tr.startSolid;
    }
    bool blocked(const Vec3& a, const Vec3& b, int skip) {
        const auto tr = host.collision().trace(a, b, {0, 0, 0}, {0, 0, 0}, game::Contents::SightMaskNoCharacters, skip);
        return tr.fraction < 0.999f;
    }
    // The ground under `p` (a free standing box there), or false.
    bool ground(Vec3& p, int skip) {
        const auto down = host.collision().trace(add(p, {0, 0, 40}), add(p, {0, 0, -90}), {0, 0, 0}, {0, 0, 0}, game::Contents::PlayerClipMask, skip);
        if (down.fraction >= 1 || down.startSolid) return false;
        p = {p[0], p[1], down.endPos[2] + 0.5f};
        const auto box = host.collision().trace(p, p, {-15, -15, 0}, {15, 15, 70}, game::Contents::PlayerClipMask, skip);
        return !box.startSolid && box.fraction >= 1;
    }
};

struct Spot {
    Vec3 target{}, shooter{};
    float yaw = 0;   // the target's yaw (facing the shooter)
    int side = 0;    // -1 leans left, +1 right
};

bool headOf(World& w, Entity& e, Vec3& out) { return w.entityTagPosition(e.number, "j_head", out); }

// A spot around a spawn point where, from 200 units, the unleaned body is hidden (head, chest, pelvis) and the head leaned to one
// side is in the clear.
bool findSpot(Game& g, Entity& tgt, Spot& out) {
    for (const auto& up : g.host.entities()) {
        if (up->classname != "mp_dm_spawn" || !up->obj->get("origin").isVector()) continue;
        const Vec3 base = up->obj->get("origin").asVector();
        for (float dx = -240; dx <= 240; dx += 40)
            for (float dy = -240; dy <= 240; dy += 40) {
                Vec3 t{base[0] + dx, base[1] + dy, base[2]};
                if (!g.ground(t, tgt.number)) continue;
                for (int k = 0; k < 24; ++k) {
                    const float a = float(k) * float(M_PI) / 12.0f;
                    Vec3 s{t[0] + std::cos(a) * 200.0f, t[1] + std::sin(a) * 200.0f, t[2]};
                    if (!g.ground(s, tgt.number)) continue;
                    if (std::fabs(s[2] - t[2]) > 8.0f) continue;
                    const Vec3 eye = add(s, {0, 0, 60});
                    bool hidden = true;
                    for (float z = 4; z <= 64 && hidden; z += 6) hidden = g.blocked(eye, add(t, {0, 0, z}), tgt.number);
                    if (!hidden) continue;
                    const float yaw = a * 180.0f / float(M_PI) + 180.0f;
                    tgt.obj->set("origin", Value(t));
                    tgt.obj->set("angles", Value(Vec3{0, yaw, 0}));
                    for (const int side : {-1, 1}) {
                        // The server's lean reaches 0.5 only where the cube traced to the full lean's eye (20 units out) is clear
                        // (docs/spec/pmove.md "Lean").
                        const Vec3 te = add(t, {0, 0, 60});
                        if (g.host.collision().trace(te, add(te, game::leanOffset(yaw, float(side))), {-8, -8, -8}, {8, 8, 8},
                                                     game::Contents::PlayerSolid, tgt.number).fraction < 1.0f)
                            continue;
                        tgt.leanf = float(side) * 0.5f;
                        tgt.leanStance = 0;
                        Vec3 head{};
                        if (!headOf(g.host, tgt, head) || !g.clear(eye, head, tgt.number)) continue;
                        const Vec3 beyond = add(head, {head[0] - eye[0], head[1] - eye[1], head[2] - eye[2]}, 0.1f);
                        if (g.host.debugBulletLocation(eye, beyond, nullptr).first != tgt.number) continue;
                        tgt.leanf = 0.0f;
                        out = {t, s, yaw, side};
                        return true;
                    }
                    tgt.leanf = 0.0f;
                }
            }
    }
    return false;
}

// What the bullets of the spot say about the target: the entity a bullet from the shooter's eye at `to` hits.
int shotAt(Game& g, const Spot& sp, const Vec3& to, const Entity* pass) {
    const Vec3 eye = add(sp.shooter, {0, 0, 60});
    const Vec3 beyond = add(to, {to[0] - eye[0], to[1] - eye[1], to[2] - eye[2]}, 0.1f);
    return g.host.debugBulletLocation(eye, beyond, pass).first;
}

void worldTest(fs::Vfs& vfs) {
    Game g(vfs);
    g.host.mpAutoJoin(0);
    if (!g.server.open(0)) {
        std::cerr << "cannot open a UDP port\n";
        ++failures;
        return;
    }
    const int a = g.connect("shooter");
    const int b = g.connect("target");
    CHECK(a > 0 && b > 0 && a != b);
    if (a <= 0 || b <= 0) return;
    g.host.mpAutoJoin(a);
    g.host.mpAutoJoin(b);
    g.host.mpSetBotSkill(3);
    const int bot = g.host.mpAddBot();
    CHECK(bot >= 0);
    g.host.mpBotSetCombat(bot, false);
    for (int i = 0; i < 100; ++i) g.frame();
    Entity* tgt = g.host.mpClientEntity(b);
    Entity* shooter = g.host.mpClientEntity(a);
    Entity* be = g.host.mpClientEntity(bot);
    CHECK(tgt && shooter && be && tgt->obj->get("sessionstate").toString() == "playing");
    if (!tgt || !shooter || !be) return;
    // No aim spread for the shooter's weapon, so every shot is deterministic (as in tests/test_mpantilag.cpp).
    if (const netgame::NetCombat* ca = g.game.combat(g.slotOf(a))) {
        if (auto* def = const_cast<std::map<std::string, std::string>*>(g.host.weapon(ca->weapon().name())))
            for (auto& [k, v] : *def)
                if (k.find("spread") != std::string::npos) v = "0";
    }
    Spot sp;
    const bool found = findSpot(g, *tgt, sp);
    CHECK(found);
    if (!found) return;
    std::cout << "spot: target " << sp.target[0] << " " << sp.target[1] << " " << sp.target[2] << ", shooter " << sp.shooter[0] << " " << sp.shooter[1]
              << ", side " << sp.side << "\n";
    const Vec3 eye = add(sp.shooter, {0, 0, 60});
    g.host.mpBotSetGoal(bot, sp.shooter, 64.0f); // a goal at its place keeps the bot there
    // The target stands at the corner holding its place, looking at the shooter's spot; the shooter's client waits elsewhere.
    // (Both clients are put in place once: a script placement restarts the movement state, the lean included.)
    const auto hold = [&] {
        g.cmds[1].angles[1] = angleShort(sp.yaw);
        g.cmds[1].angles[0] = 0;
    };
    // The hits must not push the target off the spot: the lean there is limited by the wall the cube traced to the full lean's eye
    // meets (docs/spec/pmove.md "Lean"), a few units aside it can be shorter.
    g.host.cvars["g_knockback"] = "0";
    g.host.mpClientEntity(b)->obj->set("origin", Value(sp.target));
    const uint32_t leanButton = sp.side < 0 ? game::Button::LeanLeft : game::Button::LeanRight;

    // The control: upright, the body is hidden and nothing hits it.
    g.cmds[1].buttons = 0;
    for (int i = 0; i < 30; ++i) hold(), g.frame();
    tgt = g.host.mpClientEntity(b);
    CHECK(tgt->leanf == 0.0f);
    {
        Vec3 head{}, chest{}, pelvis{};
        CHECK(headOf(g.host, *tgt, head) && g.host.entityTagPosition(tgt->number, "j_spine4", chest) && g.host.entityTagPosition(tgt->number, "pelvis", pelvis));
        CHECK(shotAt(g, sp, head, nullptr) != tgt->number);
        CHECK(shotAt(g, sp, chest, nullptr) != tgt->number);
        CHECK(shotAt(g, sp, pelvis, nullptr) != tgt->number);
        CHECK(!g.clear(eye, head, tgt->number));
    }
    // The bot at the spot does not see him (he is behind the wall): it looks at him for two seconds.
    {
        be->obj->set("origin", Value(sp.shooter));
        g.host.mpBotSetCombat(bot, true);
        bool seen = false;
        for (int i = 0; i < 40; ++i) {
            hold();
            be = g.host.mpClientEntity(bot);
            be->obj->set("origin", Value(sp.shooter));
            be->obj->set("angles", Value(Vec3{0, sp.yaw, 0}));
            if (game::MpBot* mb = g.host.mpBot(bot)) mb->yaw = sp.yaw, mb->pitch = 0; // the bot looks at the corner
            g.frame();
            if (const game::MpBot* mb = g.host.mpBot(bot)) {
                seen |= mb->enemy == tgt->number && mb->enemyVisible;
                if (mb->enemyVisible && i < 40 && std::getenv("LEAN_DEBUG")) {
                    const Vec3 to = originOf(g.host.mpClientEntity(b)), bo = originOf(g.host.mpClientEntity(bot));
                    std::cout << "frame " << i << " target " << to[0] << " " << to[1] << " " << to[2] << " bot " << bo[0] << " " << bo[1] << " " << bo[2]
                              << " parts " << mb->enemyParts << " eye " << mb->ps.viewHeight << " lean " << g.host.mpClientEntity(b)->leanf << "\n";
                }
            }
        }
        std::cout << "upright: bot sees " << seen << "\n";
        CHECK(!seen);
        CHECK(healthOf(g.host.mpClientEntity(b)) == 100);
    }
    // He leans out: the server's lean follows the button, the head is in the clear and hit, the hidden body is not.
    g.host.mpBotSetCombat(bot, false);
    {
        g.cmds[1].buttons = leanButton;
        for (int i = 0; i < 20; ++i) hold(), g.frame();
        tgt = g.host.mpClientEntity(b);
        std::cout << "leaned: leanf " << tgt->leanf << "\n";
        CHECK(std::fabs(tgt->leanf) > 0.45f && (tgt->leanf < 0) == (sp.side < 0));
        Vec3 head{}, pelvis{};
        CHECK(headOf(g.host, *tgt, head) && g.host.entityTagPosition(tgt->number, "pelvis", pelvis));
        CHECK(g.clear(eye, head, tgt->number));
        const auto [hit, loc] = g.host.debugBulletLocation(eye, add(head, {head[0] - eye[0], head[1] - eye[1], head[2] - eye[2]}, 0.1f), g.host.mpClientEntity(bot));
        std::cout << "leaned: the bullet at the head hits " << hit << " (" << loc << ")\n";
        CHECK(hit == tgt->number);
        CHECK(loc == "head" || loc == "helmet" || loc == "neck");
        CHECK(shotAt(g, sp, pelvis, g.host.mpClientEntity(bot)) != tgt->number); // the control: the hidden body stays unhit
    }
    // The bot sees the leaned player and shoots him.
    {
        g.host.mpClientEntity(b)->obj->set("health", Value(kBig)); // the shots must not kill him: the next checks stand at the same place
        g.host.mpBotSetCombat(bot, true);
        bool seen = false;
        const float hp0 = healthOf(g.host.mpClientEntity(b));
        float hp = hp0;
        for (int i = 0; i < 40; ++i) {
            hold();
            be = g.host.mpClientEntity(bot);
            be->obj->set("origin", Value(sp.shooter));
            if (game::MpBot* mb = g.host.mpBot(bot)) // the bot stays on the spot (its movement state too: its eye is the sight trace start)
                mb->ps.origin = {sp.shooter[0], sp.shooter[1], sp.shooter[2]}, mb->ps.velocity = {0, 0, 0};
            if (game::MpBot* mb = g.host.mpBot(bot); mb && !mb->enemyVisible) mb->yaw = sp.yaw, mb->pitch = 0; // turned to the corner until it sees him
            g.frame();
            if (healthOf(g.host.mpClientEntity(b)) > 0) g.host.mpClientEntity(b)->obj->set("health", Value(kBig));
            if (const game::MpBot* mb = g.host.mpBot(bot)) seen |= mb->enemy == g.host.mpClientEntity(b)->number && mb->enemyVisible;
            hp = healthOf(g.host.mpClientEntity(b));
        }
        std::cout << "leaned: bot sees " << seen << ", health " << hp0 << " -> " << hp << "; " << g.host.mpBotDescribe(bot) << "\n";
        CHECK(seen);
        CHECK(g.host.mpBotStats(bot)->hits > 0); // fired at and hit
        g.host.mpBotSetCombat(bot, false);
    }
    // The bot fires at the leaned player with a rifle, a submachine gun and a light machine gun, and hits him; with the same
    // weapon it fires nothing at him while he stands upright behind the wall (docs/spec/mp-bots.md "Peeks").
    for (const char* wn : {"m1garand_mp", "thompson_mp", "bren_mp"}) {
        const std::map<std::string, std::string>* def = g.host.weapon(wn);
        CHECK(def != nullptr);
        if (!def) continue;
        auto field = [&](const char* k) {
            const auto it = def->find(k);
            return it == def->end() ? std::string() : it->second;
        };
        be = g.host.mpClientEntity(bot);
        auto& inv = g.host.inventory(*be);
        inv.owned.insert(wn);
        inv.slot[1] = wn, inv.slot[2].clear();
        inv.clip[field("clipname")] = std::atoi(field("clipsize").c_str());
        inv.ammo[field("ammoname")] = 400;
        be->obj->set("$weapon", Value(std::string(wn)));
        const game::MpBotStats* st = g.host.mpBotStats(bot);
        const auto healTarget = [&] { g.host.mpClientEntity(b)->obj->set("health", Value(kBig)); };
        const auto run = [&](uint32_t buttons, bool combat, int frames, bool turn) {
            g.cmds[1].buttons = buttons;
            g.host.mpBotSetCombat(bot, combat);
            for (int i = 0; i < frames; ++i) {
                hold();
                be = g.host.mpClientEntity(bot);
                be->obj->set("origin", Value(sp.shooter));
                if (game::MpBot* mb = g.host.mpBot(bot)) // the bot stays on the spot (its movement state too: its eye is the sight trace start)
                    mb->ps.origin = {sp.shooter[0], sp.shooter[1], sp.shooter[2]}, mb->ps.velocity = {0, 0, 0};
                if (turn)
                    if (game::MpBot* mb = g.host.mpBot(bot); mb && !mb->enemyVisible) mb->yaw = sp.yaw, mb->pitch = 0;
                g.frame();
                if (healthOf(g.host.mpClientEntity(b)) > 0) g.host.mpClientEntity(b)->obj->set("health", Value(kBig));
            }
        };
        run(0, false, 40, false); // upright, the weapon raised
        healTarget();
        const int shots0 = st->shots;
        run(0, true, 60, true);
        std::cout << wn << ": upright behind the wall: bot shots " << st->shots - shots0 << ", health " << healthOf(g.host.mpClientEntity(b)) << "\n";
        CHECK(st->shots == shots0); // the control: nothing is fired through the wall
        run(leanButton, false, 20, false);
        healTarget();
        const int shots1 = st->shots, hits1 = st->hits;
        g.cmds[1].buttons = leanButton;
        g.host.mpBotSetCombat(bot, true);
        for (int i = 0; i < 100; ++i) { // five seconds
            run(leanButton, true, 1, true);
        }
        std::cout << wn << ": leaned: bot shots " << st->shots - shots1 << ", hits " << st->hits - hits1 << ", ("
                  << g.host.mpBotDescribe(bot) << ")\n";
        CHECK(st->shots - shots1 >= 2);
        CHECK(st->hits - hits1 >= 1);
        g.host.mpBotSetCombat(bot, false);
        g.cmds[1].buttons = 0;
        for (int i = 0; i < 20; ++i) hold(), g.frame();
    }
    // The network shooter with the antilag: the target leaned out and in again (the shooter's screen, 400 ms back, shows the lean,
    // the live body is upright and hidden).
    {
        be = g.host.mpClientEntity(bot);
        Vec3 away = sp.shooter; // the bot waits at the spawn point farthest from the spot
        for (const auto& up : g.host.entities()) {
            if (up->classname != "mp_dm_spawn" || !up->obj->get("origin").isVector()) continue;
            const Vec3 o = up->obj->get("origin").asVector();
            if (std::hypot(o[0] - sp.shooter[0], o[1] - sp.shooter[1]) > std::hypot(away[0] - sp.shooter[0], away[1] - sp.shooter[1])) away = o;
        }
        g.host.mpBotSetGoal(bot, away, 64.0f);
        be->obj->set("origin", Value(away));
        g.host.mpClientEntity(a)->obj->set("origin", Value(sp.shooter));
        Vec3 leanedHead{};
        // The harness check: a shot at the head of the player who stays leaned out (the shooter's screen is the live one) hits.
        {
            g.cmds[1].buttons = leanButton;
            for (int i = 0; i < 12; ++i) hold(), g.frame();
            CHECK(headOf(g.host, *g.host.mpClientEntity(b), leanedHead));
            const Vec3 head = leanedHead;
            const float dx = head[0] - eye[0], dy = head[1] - eye[1], dz = head[2] - eye[2];
            g.cmds[0].angles[1] = angleShort(std::atan2(dy, dx) * 180.0f / float(M_PI));
            g.cmds[0].angles[0] = angleShort(-std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * 180.0f / float(M_PI));
            g.cmds[0].buttons = int32_t(game::Button::Ads);
            for (int i = 0; i < 6; ++i) hold(), g.frame();
            g.host.mpClientEntity(b)->obj->set("health", Value(5000));
            const int hitsBefore = g.host.stats.hits; // bullets that hit an entity (only the target stands in their way)
            g.cmds[0].buttons = int32_t(game::Button::Ads) | int32_t(game::Button::Attack);
            hold(), g.frame();
            g.cmds[0].buttons = int32_t(game::Button::Ads);
            for (int i = 0; i < 3; ++i) hold(), g.frame();
            const int hits = g.host.stats.hits - hitsBefore;
            std::cout << "live shot at the leaned head: hits " << hits << "\n";
            CHECK(hits == 1);
        }
        for (int round = 0; round < 2; ++round) {
            const bool antilag = round == 0;
            g.host.cvars["g_antilag"] = antilag ? "1" : "0";
            g.cmds[1].buttons = 0;
            for (int i = 0; i < 12; ++i) hold(), g.frame();
            // The shooter's screen runs 400 ms behind and he aims at the head as it is while leaned out (the lag change drops
            // commands for a while, so it is set before).
            const int lagMs = 400;
            g.lag[0] = lagMs;
            const float dx = leanedHead[0] - eye[0], dy = leanedHead[1] - eye[1], dz = leanedHead[2] - eye[2];
            g.cmds[0].angles[1] = angleShort(std::atan2(dy, dx) * 180.0f / float(M_PI));
            g.cmds[0].angles[0] = angleShort(-std::atan2(dz, std::sqrt(dx * dx + dy * dy)) * 180.0f / float(M_PI));
            g.cmds[0].buttons = int32_t(game::Button::Ads);
            // lean out (600 ms)
            g.cmds[1].buttons = leanButton;
            for (int i = 0; i < 12; ++i) hold(), g.frame();
            const int64_t leanedAt = g.host.timeMs();
            // lean in again: after 350 ms the live body is upright, and the shooter's command still carries the time the lean was out
            g.cmds[1].buttons = 0;
            for (int i = 0; i < 7; ++i) hold(), g.frame();
            tgt = g.host.mpClientEntity(b);
            CHECK(std::fabs(tgt->leanf) < 0.01f);
            {
                Vec3 o{};
                float l = 9;
                int st = 9;
                const bool ok = g.host.mpArchivedClientOrigin(b, int(g.host.timeMs()) - lagMs, o, &l, &st);
                std::cout << "archive at the shooter's time (" << g.host.timeMs() - leanedAt << " ms after the lean): " << ok << " lean " << l << " stance " << st << "\n";
            }
            g.host.mpClientEntity(b)->obj->set("health", Value(5000));
            const int hitsBefore = g.host.stats.hits; // bullets that hit an entity (only the target stands in their way)
            g.cmds[0].buttons = int32_t(game::Button::Ads) | int32_t(game::Button::Attack);
            hold(), g.frame();
            g.cmds[0].buttons = int32_t(game::Button::Ads);
            for (int i = 0; i < 3; ++i) hold(), g.frame();
            const int hits = g.host.stats.hits - hitsBefore;
            std::cout << "antilag " << antilag << " lag " << lagMs << ": hits " << hits << "\n";
            CHECK(hits == (antilag ? 1 : 0));
            g.cmds[0].buttons = 0;
            g.lag[0] = 0;
            for (int i = 0; i < 6; ++i) hold(), g.frame();
        }
    }
    CHECK(g.host.vm().errors().empty());
    for (const auto& e : g.host.vm().errors()) std::cerr << "script error: " << e << "\n";
    (void)shooter;
}

// A prone player who gets on a sandbag machine gun: the turret holds him in its stance (mg42_bipod_stand_mp: standing), so his body
// is drawn and hit at the gun, and a bot that has a line to him sees him.
void turretTest(fs::Vfs& vfs) {
    Game g(vfs);
    g.host.mpAutoJoin(0);
    if (!g.server.open(0)) {
        ++failures;
        return;
    }
    const int c = g.connect("gunner");
    CHECK(c > 0);
    if (c <= 0) return;
    g.host.mpAutoJoin(c);
    g.host.mpSetBotSkill(3);
    const int bot = g.host.mpAddBot();
    CHECK(bot >= 0);
    g.host.mpBotSetCombat(bot, false);
    for (int i = 0; i < 100; ++i) g.frame();
    Entity* t = nullptr;
    for (const auto& e : g.host.entities())
        if (e->turret && !e->obj->removed && e->turret->weapon == "mg42_bipod_stand_mp") t = e.get();
    CHECK(t != nullptr);
    Entity* ge = g.host.mpClientEntity(c);
    CHECK(ge && ge->obj->get("sessionstate").toString() == "playing");
    if (!t || !ge) return;
    const Vec3 to = t->obj->get("origin").asVector(), ta = t->obj->get("angles").asVector();
    const float yawRad = ta[1] * float(M_PI) / 180.0f;
    const Vec3 fwd{std::cos(yawRad), std::sin(yawRad), 0};
    // Behind the gun, lying down (his client goes on asking for prone while he lies), looking up at the gun: he uses it.
    ge->obj->set("origin", Value(Vec3{to[0] - fwd[0] * 40.0f, to[1] - fwd[1] * 40.0f, to[2] - 22.0f}));
    g.cmds[0].angles[1] = angleShort(ta[1]);
    g.cmds[0].angles[0] = angleShort(-20.0f);
    const game::MpPlayerInput* pi = g.host.mpPlayerInput(c);
    g.cmds[0].buttons = game::Button::Prone;
    for (int i = 0; i < 40; ++i) g.frame();
    CHECK(pi && pi->move.viewHeightTarget == 11);
    CHECK(g.host.mpState().clients[size_t(c)].useEntity == t->number);
    g.cmds[0].buttons = game::Button::Activate | game::Button::Prone;
    for (int i = 0; i < 2; ++i) g.frame();
    g.cmds[0].buttons = game::Button::Prone;
    for (int i = 0; i < 10; ++i) g.frame();
    CHECK(g.host.mpClientOnTurret(c));
    for (int i = 0; i < 20; ++i) g.frame();
    ge = g.host.mpClientEntity(c);
    CHECK(g.host.mpClientOnTurret(c));
    std::cout << "gunner on the gun asking for prone: view height target " << (pi ? pi->move.viewHeightTarget : -1) << " stance " << ge->leanStance << "\n";
    CHECK(pi && pi->move.viewHeightTarget == 60); // the turret's stance (stand: eFlags 0x300), not the prone he asks for
    CHECK(ge->leanStance == 0);
    const Vec3 go = originOf(ge);
    Vec3 head{}, chest{};
    CHECK(headOf(g.host, *ge, head) && g.host.entityTagPosition(ge->number, "j_spine4", chest));
    std::cout << "gunner: origin z " << go[2] << " head z " << head[2] << " chest z " << chest[2] << " gun z " << to[2] << "\n";
    CHECK(head[2] > to[2]); // above the gun: lying, the head would be a hand's breadth over the ground, below the gun
    // Hit where he is drawn: a bullet from behind through the chest hits him.
    {
        const Vec3 from{chest[0] - fwd[0] * 60.0f, chest[1] - fwd[1] * 60.0f, chest[2]};
        const Vec3 pass{chest[0] + fwd[0] * 20.0f, chest[1] + fwd[1] * 20.0f, chest[2]};
        const auto [hit, loc] = g.host.debugBulletLocation(from, pass, nullptr);
        std::cout << "bullet at his chest hits " << hit << " (" << loc << ")\n";
        CHECK(hit == ge->number);
    }
    // A bot with a line to him sees him: a place around the gun at 250 units where his head is in the clear.
    {
        Vec3 at{};
        bool found = false;
        for (int k = 0; k < 24 && !found; ++k) {
            const float a = float(k) * float(M_PI) / 12.0f;
            Vec3 p{go[0] + std::cos(a) * 250.0f, go[1] + std::sin(a) * 250.0f, go[2]};
            if (!g.ground(p, ge->number)) continue;
            if (!g.clear(add(p, {0, 0, 60}), head, ge->number)) continue;
            at = p, found = true;
        }
        CHECK(found);
        if (found) {
            g.host.mpBotSetGoal(bot, at, 64.0f);
            g.host.mpBotSetCombat(bot, true);
            bool seen = false;
            const float yaw = std::atan2(head[1] - at[1], head[0] - at[0]) * 180.0f / float(M_PI);
            for (int i = 0; i < 60; ++i) {
                Entity* be = g.host.mpClientEntity(bot);
                be->obj->set("origin", Value(at));
                if (game::MpBot* mb = g.host.mpBot(bot); mb && !mb->enemyVisible) mb->yaw = yaw, mb->pitch = 0;
                g.frame();
                if (const game::MpBot* mb = g.host.mpBot(bot)) seen |= mb->enemy == g.host.mpClientEntity(c)->number && mb->enemyVisible;
            }
            std::cout << "bot sees the gunner: " << seen << "\n";
            CHECK(seen);
        }
    }
    CHECK(g.host.vm().errors().empty());
}

// The killcam replays the lean of the bodies it shows (docs/spec/mp-players.md "Lean and torso controls"): a client that leaned
// out in the archived frames leans in the swapped-in frame, and the live lean comes back after the restore.
void killcamTest(fs::Vfs& vfs) {
    World w(vfs, "mp_toujane", true);
    w.mpStart("dm");
    const auto run = [&](int n) {
        for (int i = 0; i < n; ++i) w.frame();
    };
    const auto join = [&](int c) {
        w.mpBegin(c);
        run(1);
        w.mpMenuResponse(c, "team_britishgerman", "autoassign");
        run(1);
        const std::string menu = w.mpState().clients[size_t(c)].openMenu;
        w.mpMenuResponse(c, menu, menu == "weapon_german" ? "mp40_mp" : "thompson_mp");
        run(2);
    };
    const int victim = w.mpConnect("victim"), killer = w.mpConnect("killer"), leaner = w.mpConnect("leaner");
    join(victim), join(killer), join(leaner);
    Entity* le = w.mpClientEntity(leaner);
    CHECK(le && le->obj->get("sessionstate").toString() == "playing");
    if (!le) return;
    // The leaner stands leaning right in every frame of the history (the movers fill the recorded view state each frame; here the test does).
    const auto lean = [&](float l) {
        game::MpViewState v;
        v.lean = l;
        v.viewHeightTarget = 60;
        v.viewHeight = 60;
        w.mpSetViewState(leaner, v);
    };
    for (int i = 0; i < 260; ++i) lean(0.5f), w.frame();
    w.mpDebugDamage(victim, killer, 500, "MOD_RIFLE_BULLET");
    for (int i = 0; i < 42; ++i) lean(0.5f), w.frame();
    CHECK(w.mpKillcamView(1.0f).active);
    lean(0.0f); // the live leaner now stands upright
    CHECK(le->leanf == 0.0f);
    Vec3 liveHead{}, killcamHead{};
    CHECK(headOf(w, *le, liveHead));
    CHECK(w.mpKillcamApply(1.0f));
    std::cout << "killcam: leaner leanf " << le->leanf << "\n";
    CHECK(std::fabs(le->leanf - 0.5f) < 0.001f);
    CHECK(headOf(w, *le, killcamHead));
    const float shift = std::hypot(killcamHead[0] - liveHead[0], killcamHead[1] - liveHead[1]);
    std::cout << "killcam: the archived head stands " << shift << " units off the upright one\n";
    CHECK(shift > 8.0f);
    w.mpKillcamRestore();
    CHECK(le->leanf == 0.0f);
    CHECK(w.vm().errors().empty());
}

// A network client's front end: the puppet of a leaning player takes the lean of its entity state (RemotePlayer::lean) and is posed
// and hit with it; the same puppet upright is not.
void remoteTest(fs::Vfs& vfs) {
    World view(vfs, "mp_toujane", true);
    view.mpStartRemote();
    World::RemotePlayer p;
    p.client = 1;
    p.name = "leaner";
    p.origin = {2329, 2114, 67};
    p.yaw = 90.0f;
    p.model = "xmodel/playerbody_american_normandy01";
    p.attachments = {"xmodel/viewmodel_hands_cloth"};
    p.attachments.clear();
    p.team = "allies";
    p.lean = 0.5f;
    view.mpSetRemotePlayers({p});
    view.frame();
    Entity* e = view.mpClientEntity(1);
    CHECK(e != nullptr);
    if (!e) return;
    Vec3 leaned{}, upright{};
    CHECK(headOf(view, *e, leaned));
    CHECK(std::fabs(e->leanf - 0.5f) < 0.001f);
    p.lean = 0.0f;
    view.mpSetRemotePlayers({p});
    view.frame();
    e = view.mpClientEntity(1);
    CHECK(headOf(view, *e, upright));
    // He faces +y: right is +x. The leaned head is to the right by the lean's shift.
    std::cout << "remote puppet: leaned head " << leaned[0] << " " << leaned[1] << " " << leaned[2] << ", upright " << upright[0] << " " << upright[1] << " " << upright[2] << "\n";
    CHECK(leaned[0] - upright[0] > 8.0f);
    CHECK(e->leanf == 0.0f);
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
    controlsTest(vfs);
    killcamTest(vfs);
    remoteTest(vfs);
    worldTest(vfs);
    turretTest(vfs);
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "mplean: ok\n";
    return failures ? 1 : 0;
}
