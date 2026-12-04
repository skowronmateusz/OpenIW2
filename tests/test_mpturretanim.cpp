// Multiplayer mounted machine guns, the gun's own animation (docs/spec/turrets.md "The gun's own animation"): the server
// sets eFlags 0x40 on the turret in a think that fired and clears it in every other one (an MG42 fires every server frame,
// a .30 cal every second one); a client plays the weapon's fireAnim on another client's gun while the bit is set and its
// idleAnim otherwise, blended over 0.1 s, at rate 1 on the render time and without a restart per shot; the turret of the
// shown player state keeps the idle animation. Getting off toggles the teleport bit of the user's eFlags, getting on
// does not. Needs IW2_MAIN.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "assets/xmodel.h"
#include "fs/vfs.h"
#include "game/world.h"

using iw2::game::Entity;
using iw2::game::World;
using iw2::script::Value;
using V3 = iw2::script::Vec3;
namespace assets = iw2::assets;

static int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

namespace {

void run(World& w, int frames) {
    for (int i = 0; i < frames; ++i) w.frame();
}

std::vector<Entity*> turretsOf(World& w) {
    std::vector<Entity*> out;
    for (const auto& e : w.entities())
        if (e->turret && !e->obj->removed) out.push_back(e.get());
    return out;
}

V3 behind(Entity& t, V3& look) {
    const V3 o = t.obj->get("origin").asVector(), a = t.obj->get("angles").asVector();
    const float yaw = a[1] * float(M_PI) / 180.0f;
    look = {0, a[1], 0};
    return V3{o[0] - std::cos(yaw) * 34.0f, o[1] - std::sin(yaw) * 34.0f, o[2] - 20.0f};
}

std::optional<assets::XModelParts> partsOf(iw2::fs::Vfs& vfs, Entity& t) {
    const Value m = t.obj->get("model");
    if (!m.isString()) return std::nullopt;
    const auto md = vfs.read(m.asString());
    if (!md) return std::nullopt;
    const assets::XModel xm = assets::parseXModel(*md);
    if (xm.lods.empty()) return std::nullopt;
    const auto pd = vfs.read("xmodelparts/" + xm.lods.at(0).name);
    if (!pd) return std::nullopt;
    return assets::parseXModelParts(*pd);
}

float poseDiff(const assets::XPose& a, const assets::XPose& b) {
    float d = 0;
    for (size_t i = 0; i < a.position.size() && i < b.position.size(); ++i) {
        for (int k = 0; k < 3; ++k) d = std::max(d, std::fabs(a.position[i][size_t(k)] - b.position[i][size_t(k)]));
        // q and -q are the same rotation
        const assets::Quat &qa = a.rotation[i], &qb = b.rotation[i];
        const float same = std::max({std::fabs(qa.x - qb.x), std::fabs(qa.y - qb.y), std::fabs(qa.z - qb.z), std::fabs(qa.w - qb.w)});
        const float flipped = std::max({std::fabs(qa.x + qb.x), std::fabs(qa.y + qb.y), std::fabs(qa.z + qb.z), std::fabs(qa.w + qb.w)});
        d = std::max(d, std::min(same, flipped));
    }
    return d;
}

struct Scene {
    World w;
    int c0 = -1, c1 = -1;
    Entity *p0 = nullptr, *p1 = nullptr;
    explicit Scene(iw2::fs::Vfs& vfs) : w(vfs, "mp_carentan", true) {
        w.vm().setLoopGuardIterations(200000u);
        w.cvars["mapname"] = "mp_carentan";
        w.cvars["scr_dm_timelimit"] = "0";
        w.mpStart("dm");
        for (int* c : {&c0, &c1}) {
            *c = w.mpConnect(c == &c0 ? "first" : "second");
            w.mpBegin(*c);
            run(w, 1);
            w.mpAutoJoin(*c);
        }
        run(w, 10);
        p0 = w.mpClientEntity(c0);
        p1 = w.mpClientEntity(c1);
    }
    bool mount(int c, Entity* p, Entity& t) {
        V3 look;
        p->obj->set("origin", Value(behind(t, look)));
        w.mpSetView(c, look, 60.0f);
        for (uint32_t b : {0u, 8u, 0u}) {
            w.mpSetButtons(c, b);
            w.frame();
        }
        return w.mpClientOnTurret(c);
    }
    void dismount(int c) {
        for (uint32_t b : {8u, 0u, 0u}) {
            w.mpSetButtons(c, b);
            w.frame();
        }
    }
};

// The server: eFlags 0x40 of the gun with its fire (0x810b8b6 clear, 0x810b91e set, 0x810bee5 clear without a client), and
// the teleport bit of the user (0x810a775 on getting off only).
void serverBit(iw2::fs::Vfs& vfs) {
    Scene s(vfs);
    World& w = s.w;
    auto guns = turretsOf(w);
    CHECK(s.p1 && !guns.empty());
    if (!s.p1 || guns.empty()) return;
    Entity& t = *guns[0];
    for (const char* weapon : {"mg42_bipod_stand_mp", "30cal_stand_mp"}) {
        w.debugSetTurretWeapon(t, weapon);
        run(w, 2);
        CHECK(!t.turret->firing);
        const int tele0 = w.mpState().clients[size_t(s.c1)].teleports;
        CHECK(s.mount(s.c1, s.p1, t));
        CHECK(w.mpState().clients[size_t(s.c1)].teleports == tele0); // getting on: no toggle
        run(w, 3);
        CHECK(!t.turret->firing); // manned, not firing
        w.mpSetButtons(s.c1, 1);
        int on = 0, off = 0, wrong = 0;
        for (int f = 0; f < 20; ++f) {
            const int shots = t.turret->fireCount;
            w.frame();
            const bool fired = t.turret->fireCount != shots;
            (t.turret->firing ? on : off) += 1;
            wrong += t.turret->firing != fired;
        }
        const float fireTime = float(std::atof(w.weapon(weapon)->at("firetime").c_str()));
        std::cout << weapon << ": 20 frames of attack: eFlags 0x40 on in " << on << ", off in " << off << " (fireTime " << fireTime << ")\n";
        CHECK(wrong == 0);
        if (fireTime <= 0.05f) CHECK(on == 20 && off == 0); // every frame fires
        else CHECK(on == 10 && off == 10);                  // every second frame fires: the bit alternates
        w.mpSetButtons(s.c1, 0);
        w.frame();
        CHECK(!t.turret->firing);
        // Off the gun while firing: the next think of the free gun clears the bit; the user's teleport bit toggles once.
        w.mpSetButtons(s.c1, 1);
        run(w, 4);
        const int bit0 = iw2::game::mpTeleportBit(w.mpState().clients[size_t(s.c1)].spawnCount + w.mpState().clients[size_t(s.c1)].teleports);
        s.dismount(s.c1);
        CHECK(!w.mpClientOnTurret(s.c1));
        CHECK(!t.turret->firing);
        CHECK(w.mpState().clients[size_t(s.c1)].teleports == tele0 + 1);
        CHECK(iw2::game::mpTeleportBit(w.mpState().clients[size_t(s.c1)].spawnCount + w.mpState().clients[size_t(s.c1)].teleports) == (bit0 ^ 2));
        run(w, 5);
    }
    // A client spawn on the gun (the end of the map: endMap -> spawnIntermission -> spawn): the spawn's release toggles the
    // bit and the spawn toggles it again (0x80f9172, 0x80f9352), so the bit is as it was. Off the gun a spawn toggles it once.
    CHECK(s.mount(s.c1, s.p1, t));
    auto bitOf = [&](int c) {
        const auto& cl = w.mpState().clients[size_t(c)];
        return iw2::game::mpTeleportBit(cl.spawnCount + cl.teleports);
    };
    const int onGun = bitOf(s.c1), onFoot = bitOf(s.c0);
    w.vm().start("maps/mp/gametypes/dm", "endMap", {}, Value(w.vm().level()));
    run(w, 3);
    CHECK(!w.mpClientOnTurret(s.c1) && s.p1->obj->get("sessionstate").toString() == "intermission");
    CHECK(bitOf(s.c1) == onGun);
    CHECK(bitOf(s.c0) == (onFoot ^ 2));
    CHECK(w.vm().errors().empty());
}

// The client: another client's gun and the own gun on the host's world, drawn on a render clock of its own.
void clientAnim(iw2::fs::Vfs& vfs) {
    Scene s(vfs);
    World& w = s.w;
    auto guns = turretsOf(w);
    CHECK(s.p0 && s.p1 && s.p0 == w.player() && guns.size() >= 2);
    if (!s.p0 || !s.p1 || guns.size() < 2) return;
    Entity& t = *guns[0];
    w.debugSetTurretWeapon(t, "mg42_bipod_stand_mp");
    run(w, 2);
    const auto parts = partsOf(vfs, t);
    CHECK(parts.has_value());
    if (!parts) return;
    CHECK(s.mount(s.c1, s.p1, t));
    int64_t ms = 100000;
    auto draw = [&](Entity& gun, int dtMs) {
        ms += dtMs;
        auto pose = w.turretDrawPose(gun, *parts, gun.turret->pitch, gun.turret->yaw, ms);
        CHECK(pose.has_value());
        return pose ? *pose : assets::bindPose(*parts);
    };
    // Idle: no fire weight; the idle animation holds one pose.
    const assets::XPose idle0 = draw(t, 0);
    run(w, 2);
    const assets::XPose idle1 = draw(t, 100);
    const assets::XPose idle2 = draw(t, 100);
    CHECK(!w.turretDrawnFiring(t) && w.turretDrawFireWeight(t) == 0.0f);
    CHECK(poseDiff(idle1, idle2) < 1e-5f);
    (void)idle0;
    // How far the idle pose is from the bind pose with the same controls (the server's tags are the bind pose's).
    {
        const assets::XPose bind = assets::controlledPose(*parts, World::turretBoneControls(*parts, t.turret->pitch, t.turret->yaw, t.turret->drop));
        float most = 0;
        for (size_t i = 0; i < parts->bones.size(); ++i)
            for (int k = 0; k < 3; ++k) most = std::max(most, std::fabs(bind.position[i][size_t(k)] - idle2.position[i][size_t(k)]));
        std::cout << "idle pose against the bind pose: at most " << most << " units\n";
        CHECK(most < 0.01f); // the stock idle animation is the bind pose: the client's tags are where the server's are
    }
    // Firing: the weight rises to 1 over 0.1 s of render time; the animation runs at its own rate (30 frames a second over 5
    // frames: 6 cycles a second) through the shots of every server frame, without a restart.
    w.mpSetButtons(s.c1, 1);
    w.frame();
    CHECK(t.turret->firing && w.turretDrawnFiring(t));
    draw(t, 0); // the set of this frame; the weights move with the next step
    const int shots0 = t.turret->fireCount;
    float weightAt50 = -1, weightAt110 = -1;
    int steps = 0, badSteps = 0;
    float lastTime = w.turretDrawFireTime(t);
    assets::XPose fireA = idle2, fireB = idle2;
    for (int f = 0; f < 8; ++f) {
        for (int dt : {17, 17, 16}) {
            draw(t, dt);
            const float time = w.turretDrawFireTime(t);
            float step = time - lastTime;
            if (step < 0) step += 1.0f; // a new cycle
            ++steps;
            if (std::fabs(step - 6.0f * float(dt) * 0.001f) > 1e-3f) ++badSteps;
            lastTime = time;
        }
        const int elapsedMs = (f + 1) * 50;
        if (elapsedMs == 50) weightAt50 = w.turretDrawFireWeight(t);
        if (elapsedMs == 150) weightAt110 = w.turretDrawFireWeight(t);
        if (f == 5) fireA = draw(t, 0);
        if (f == 6) fireB = draw(t, 0);
        w.frame();
    }
    std::cout << "fire animation: weight " << weightAt50 << " after 50 ms, " << weightAt110 << " after 150 ms; " << steps << " steps, " << badSteps
              << " off the rate; " << t.turret->fireCount - shots0 << " shots meanwhile\n";
    CHECK(weightAt50 > 0.4f && weightAt50 < 0.6f);
    CHECK(weightAt110 == 1.0f);
    CHECK(badSteps == 0 && t.turret->fireCount - shots0 == 8);
    for (size_t i = 0; i < parts->bones.size(); ++i) {
        float d = 0;
        for (int k = 0; k < 3; ++k) d = std::max(d, std::fabs(fireA.position[i][size_t(k)] - idle2.position[i][size_t(k)]));
        if (d > 1e-3f) std::cout << "  firing: " << parts->bones[i].name << " is " << d << " units off its idle place\n";
    }
    CHECK(poseDiff(fireA, idle2) > 1e-3f); // the gun's parts move
    CHECK(poseDiff(fireA, fireB) > 1e-4f); // and keep moving
    // The world's 50 ms frames alone move nothing: the animation is on the render time.
    {
        const float time = w.turretDrawFireTime(t);
        run(w, 3);
        draw(t, 0);
        CHECK(w.turretDrawFireTime(t) == time && w.turretDrawFireWeight(t) == 1.0f);
    }
    // Attack released: the bit goes with the next think and the idle animation comes back over 0.1 s.
    w.mpSetButtons(s.c1, 0);
    w.frame();
    CHECK(!t.turret->firing && !w.turretDrawnFiring(t));
    draw(t, 0);
    draw(t, 50);
    const float fall50 = w.turretDrawFireWeight(t);
    draw(t, 60);
    const float fall110 = w.turretDrawFireWeight(t);
    const assets::XPose back = draw(t, 10);
    std::cout << "after the release: weight " << fall50 << " after 50 ms, " << fall110 << " after 110 ms\n";
    CHECK(fall50 > 0.4f && fall50 < 0.6f && fall110 == 0.0f);
    CHECK(poseDiff(back, idle2) < 1e-5f);
    // The own gun (the turret of the shown player state) keeps the idle animation while it fires.
    Entity& own = *guns[1];
    w.debugSetTurretWeapon(own, "mg42_bipod_stand_mp");
    run(w, 2);
    V3 look;
    s.p0->obj->set("origin", Value(behind(own, look)));
    World::PlayerCommand c;
    c.viewAngles = look;
    for (uint32_t b : {0u, 8u, 0u}) {
        c.buttons = b;
        w.setPlayerCommand(c);
        w.frame();
    }
    CHECK(w.playerOnTurret());
    c.buttons = 1;
    w.setPlayerCommand(c);
    draw(own, 0);
    int ownFiring = 0;
    float ownWeight = 0;
    for (int f = 0; f < 6; ++f) {
        w.frame();
        ownFiring += own.turret->firing;
        CHECK(!w.turretDrawnFiring(own));
        for (int dt : {17, 17, 16}) draw(own, dt);
        ownWeight = std::max(ownWeight, w.turretDrawFireWeight(own));
    }
    std::cout << "own gun: eFlags 0x40 in " << ownFiring << " of 6 frames, fire animation weight " << ownWeight << "\n";
    CHECK(ownFiring == 6 && ownWeight == 0.0f);
    CHECK(w.vm().errors().empty());
}

// Single player has no such tree (its turret pose callback 0x4ab0d0 sets the bone controls only): no pose from here.
void notMultiplayer(iw2::fs::Vfs& vfs) {
    World w(vfs, "toujane");
    auto guns = turretsOf(w);
    if (guns.empty()) return;
    const auto parts = partsOf(vfs, *guns[0]);
    CHECK(parts.has_value());
    if (parts) CHECK(!w.turretDrawPose(*guns[0], *parts, 0, 0, 1000).has_value());
}

} // namespace

int main() {
    const char* mainDir = std::getenv("IW2_MAIN");
    if (!mainDir) {
        std::cerr << "IW2_MAIN is not set\n";
        return 1;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(mainDir);
    serverBit(vfs);
    clientAnim(vfs);
    notMultiplayer(vfs);
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "mpturretanim: ok\n";
    return failures ? 1 : 0;
}
