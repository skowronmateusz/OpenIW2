// Every mounted machine gun of the shipped multiplayer maps, in every gametype that keeps it (docs/spec/turrets.md
// "Multiplayer"). Headless, a dedicated server's world and a non-local client driven
// through its buttons and view angles as a network client's commands drive it. For each gun:
//   - the use search offers it from behind (the weapon's use hint) and not from in front of it;
//   - a use press gets the client on: the turret bits of the gun's stance, the drop hint, the client on the floor
//     behind the gun in its turret animation, the eye at the gun's tag_player and not inside the world;
//   - the gun follows the view and stops at its four arcs;
//   - held attack fires one shot every fireTime, each bullet from the view line (the eye, as far ahead as the muzzle is
//     from it) along the view, within the weapon's playerSpread;
//   - a second press puts the client back where it got on, one unit higher, with a level view of the same yaw, and
//     frees the gun, which then turns back to its rest (the drop pitch, yaw 0).
// Needs IW2_MAIN. An argument names one map; the gametypes can be limited with a second.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/collision.h"
#include "game/world.h"

namespace {

int failures = 0;
std::string where;
#define CHECK(cond)                                                                                  \
    do {                                                                                             \
        if (!(cond)) {                                                                               \
            std::cerr << __FILE__ << ":" << __LINE__ << ": [" << where << "] CHECK failed: " #cond "\n"; \
            ++failures;                                                                              \
        }                                                                                            \
    } while (0)

using namespace iw2;
using game::Entity;
using game::Vec3;
using game::World;
using script::Value;

constexpr uint32_t kPointMask = 0x2810011u;
constexpr float kRad = 0.0174532925f;

Vec3 originOf(const Entity* e) { return e->obj->get("origin").asVector(); }
Vec3 anglesOf(const Entity* e) { return e->obj->get("angles").isVector() ? e->obj->get("angles").asVector() : Vec3{0, 0, 0}; }
float flat(const Vec3& a, const Vec3& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); }
float dist(const Vec3& a, const Vec3& b) { return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]); }
float norm180(float a) { return std::remainder(a, 360.0f); }
Vec3 forwardOf(float pitch, float yaw) {
    return {std::cos(pitch * kRad) * std::cos(yaw * kRad), std::cos(pitch * kRad) * std::sin(yaw * kRad), -std::sin(pitch * kRad)};
}

// A weapon file's value by key (lower case in the definition map), "" without one.
std::string weaponField(World& w, const std::string& weapon, const char* key) {
    const auto* def = w.weapon(weapon);
    if (!def) return {};
    std::string k = key;
    for (char& ch : k) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    const auto it = def->find(k);
    return it == def->end() ? std::string() : it->second;
}
float weaponFloat(World& w, const std::string& weapon, const char* key) { return float(std::atof(weaponField(w, weapon, key).c_str())); }

// In the world's solid (the map's brushes; no entity is asked).
bool inSolid(World& w, const Vec3& p) { return w.collision().trace(p, p, {0, 0, 0}, {0, 0, 0}, 0x1u, -1).startSolid; }

struct Gun {
    int entity = -1;
    std::string weapon, classname;
    Vec3 origin{}, angles{};
};

struct Totals {
    int guns = 0, mounted = 0, shots = 0;
    std::set<std::string> weapons;
};

// The ground below a point near the gun (the client's origin when it stands there), or false without one.
bool floorAt(World& w, const Vec3& p, float top, Vec3& out) {
    const game::TraceResult tr = w.collision().trace(Vec3{p[0], p[1], top}, Vec3{p[0], p[1], top - 120.0f}, {0, 0, 0}, {0, 0, 0}, kPointMask, -1);
    if (tr.startSolid || tr.fraction >= 1.0f) return false;
    out = {p[0], p[1], top - 120.0f * tr.fraction};
    return true;
}

void checkGun(World& w, int c, Entity* pe, const Gun& g, Totals& tot) {
    Entity* t = nullptr;
    for (const auto& e : w.entities())
        if (e->number == g.entity) t = e.get();
    CHECK(t && t->turret);
    if (!t || !t->turret) return;
    game::TurretState& ts = *t->turret;
    const game::MpClient& cl = w.mpState().clients[size_t(c)];
    const float fireTime = weaponFloat(w, g.weapon, "firetime");
    const std::string stanceName = weaponField(w, g.weapon, "stance");
    const uint32_t wantBits = stanceName == "prone" ? 0x100u : stanceName == "duck" ? 0x200u : 0x300u;
    // The arcs: the map's keys, else the weapon's; right and top negative.
    CHECK(ts.topArc <= 0 && ts.rightArc <= 0 && ts.bottomArc >= 0 && ts.leftArc >= 0);
    CHECK(ts.leftArc - ts.rightArc > 20.0f && ts.bottomArc - ts.topArc > 10.0f);
    // The stock maps give every gun 15 up and down (the .30 cal by its map keys, its weapon file says 10; the MG42 by map
    // key or by its weapon file) and no side arcs, so those are the weapon's: 45 for the MG42, 30 for the .30 cal.
    const float side = g.weapon == "30cal_stand_mp" ? 30.0f : 45.0f;
    CHECK(ts.topArc == -15.0f && ts.bottomArc == 15.0f && ts.rightArc == -side && ts.leftArc == side);
    CHECK(weaponFloat(w, g.weapon, "leftArc") == side && weaponFloat(w, g.weapon, "rightArc") == side);
    const float centre = g.angles[1] + ts.rightArc + (std::fabs(ts.rightArc) + std::fabs(ts.leftArc)) * 0.5f;
    const Vec3 back = forwardOf(0, centre + 180.0f);
    // Behind the gun, on the floor.
    Vec3 place{};
    bool found = false;
    for (float d : {40.0f, 34.0f, 46.0f, 30.0f, 52.0f})
        if (!found && floorAt(w, Vec3{g.origin[0] + back[0] * d, g.origin[1] + back[1] * d, 0}, g.origin[2] + 8.0f, place) && g.origin[2] - place[2] > 10.0f) found = true;
    CHECK(found);
    if (!found) return;
    auto put = [&](const Vec3& o, float pitch, float yaw, uint32_t buttons, int frames) {
        for (int i = 0; i < frames; ++i) {
            if (!w.mpClientOnTurret(c)) {
                pe->obj->set("origin", Value(o));
                pe->velocity = {0, 0, 0};
            }
            if (pe->obj->get("health").isNumber() && pe->obj->get("health").asInt() < 100 && pe->obj->get("health").asInt() > 0) pe->obj->set("health", Value(int32_t(100)));
            w.mpSetView(c, Vec3{pitch, yaw, 0}, 60.0f);
            w.mpSetButtons(c, buttons);
            w.mpSetClientGround(c, true, 0);
            w.frame();
        }
    };
    // In front of the gun the use search does not offer it (the arc test of the use, 0x810c1be).
    Vec3 front{};
    if (floorAt(w, Vec3{g.origin[0] - back[0] * 40.0f, g.origin[1] - back[1] * 40.0f, 0}, g.origin[2] + 8.0f, front)) {
        const Vec3 fe{front[0], front[1], front[2] + 60.0f};
        put(front, -std::atan2(g.origin[2] - fe[2], flat(g.origin, fe)) / kRad, centre + 180.0f, 0, 3);
        CHECK(cl.useEntity != g.entity);
    }
    // From behind it does, with the weapon's use hint.
    const Vec3 eye0{place[0], place[1], place[2] + 60.0f};
    const float lookPitch = -std::atan2(g.origin[2] - eye0[2], flat(g.origin, eye0)) / kRad;
    put(place, lookPitch, centre, 0, 3);
    CHECK(cl.useEntity == g.entity);
    CHECK(cl.useHintWeapon == g.weapon);
    CHECK(cl.useHintText == weaponField(w, g.weapon, "useHintString") && !cl.useHintText.empty());
    if (cl.useEntity != g.entity) {
        std::cerr << "[" << where << "] not offered from " << place[0] << " " << place[1] << " " << place[2] << " (use entity " << cl.useEntity << ")\n";
        return;
    }
    const int sets0 = cl.viewAngleSets;
    put(place, lookPitch, centre, game::Button::Activate, 1);
    put(place, 0, centre, 0, 1);
    CHECK(w.mpClientOnTurret(c));
    if (!w.mpClientOnTurret(c)) return;
    ++tot.mounted;
    CHECK(ts.inUse && ts.owner == pe->obj);
    CHECK((cl.turretUse.eFlags & 0x300u) == wantBits);
    CHECK(cl.viewAngleSets == sets0); // getting on turns no view
    const Vec3 gotOn = ts.savedOrigin;
    CHECK(dist(gotOn, place) < 2.0f);
    put(place, 0, centre, 0, 20);
    // On the gun: the drop hint, the client on the floor behind the gun in its turret animation.
    CHECK(cl.useHintWeapon == g.weapon && cl.useHintText == weaponField(w, g.weapon, "dropHintString") && !cl.useHintText.empty());
    CHECK(w.mpTurretPoseNode(c) > 0);
    {
        const Vec3 o = originOf(pe);
        const game::TraceResult tr = w.collision().trace(Vec3{o[0], o[1], o[2] + 10.0f}, Vec3{o[0], o[1], o[2] - 190.0f}, {0, 0, 0}, {0, 0, 0}, kPointMask, pe->number);
        const float up = 200.0f * tr.fraction - 10.0f;
        CHECK(std::fabs(up) < 2.0f);
        CHECK(flat(o, g.origin) > 15.0f && flat(o, g.origin) < 65.0f);
        const float along = (o[0] - g.origin[0]) * back[0] + (o[1] - g.origin[1]) * back[1];
        CHECK(along > 8.0f); // behind it
    }
    // The eye is the gun's tag_player, in the open, and so is the muzzle. (The line between them may cross the sill the
    // gun stands on, mp_farmhouse: the bullets start beyond it, below.)
    Vec3 eye{}, ang{}, tagPlayer{}, muzzle{};
    CHECK(w.mpClientView(c, eye, ang) && w.mpTurretEye(t->number, nullptr, tagPlayer) && w.entityTagPosition(t->number, "tag_flash", muzzle));
    CHECK(dist(eye, tagPlayer) < 0.5f);
    CHECK(!inSolid(w, eye));
    CHECK(!inSolid(w, muzzle));
    // The gun follows the view and stops at its arcs.
    struct Aim { float dp, dy, wantPitch, wantYaw; };
    for (const Aim& a : {Aim{-70, 0, ts.topArc, 0}, Aim{70, 0, ts.bottomArc, 0}, Aim{0, -100, 0, ts.rightArc}, Aim{0, 100, 0, ts.leftArc}, Aim{-4, 7, -4, 7}}) {
        put(place, g.angles[0] + a.dp, g.angles[1] + a.dy, 0, 3);
        CHECK(std::fabs(ts.pitch - a.wantPitch) < 0.01f && std::fabs(ts.yaw - a.wantYaw) < 0.01f);
        CHECK(w.mpTurretEye(t->number, nullptr, tagPlayer) && w.mpClientView(c, eye, ang) && dist(eye, tagPlayer) < 0.5f);
        CHECK(!inSolid(w, eye));
    }
    // Fire: one shot every fireTime; each bullet leaves the view line along the view.
    const float aimPitch = g.angles[0] - 2.0f, aimYaw = g.angles[1] + 5.0f;
    put(place, aimPitch, aimYaw, 0, 4);
    const int shots0 = ts.fireCount;
    const float spread = ts.playerSpread;
    float worstStart = 0, worstAngle = 0;
    int fired = 0;
    w.takeFxEvents();
    for (int i = 0; i < 40; ++i) {
        const int before = ts.fireCount;
        put(place, aimPitch, aimYaw, game::Button::Attack, 1);
        if (ts.fireCount == before) continue;
        ++fired;
        CHECK(cl.turretUse.viewLocked == 2);
        const World::TurretShot& s = w.lastTurretShot();
        CHECK(s.turret == t->number);
        CHECK(!inSolid(w, Vec3{s.start[0], s.start[1], s.start[2]})); // the bullet starts in the open
        // A dedicated server shows nobody's view: the flash is the weapon's worldFlashEffect at the gun's tag_flash.
        int flashes = 0;
        for (const auto& fx : w.takeFxEvents())
            if (fx.entity == t->number && fx.tag == "tag_flash") {
                ++flashes;
                CHECK(fx.path == weaponField(w, g.weapon, "worldFlashEffect") && !fx.path.empty());
            }
        CHECK(flashes == 1);
        Vec3 e2{}, m2{};
        CHECK(w.mpTurretEye(t->number, nullptr, e2) && w.entityTagPosition(t->number, "tag_flash", m2));
        const Vec3 f = forwardOf(aimPitch, aimYaw);
        const float d = dist(e2, m2);
        const Vec3 want{e2[0] + f[0] * d, e2[1] + f[1] * d, e2[2] + f[2] * d};
        worstStart = std::max(worstStart, dist(want, Vec3{s.start[0], s.start[1], s.start[2]}));
        Vec3 dir{s.end[0] - s.start[0], s.end[1] - s.start[1], s.end[2] - s.start[2]};
        const float l = std::hypot(dir[0], dir[1], dir[2]);
        const float cosA = (dir[0] * f[0] + dir[1] * f[1] + dir[2] * f[2]) / std::max(l, 1e-3f);
        worstAngle = std::max(worstAngle, std::acos(std::clamp(cosA, -1.0f, 1.0f)) / kRad);
    }
    put(place, aimPitch, aimYaw, 0, 1);
    CHECK(cl.turretUse.viewLocked == 1);
    const int want = int(std::lround(2000.0f / (fireTime * 1000.0f)));
    CHECK(ts.fireCount - shots0 == fired);
    CHECK(std::abs(fired - want) <= 1);
    CHECK(worstStart < 0.05f);
    CHECK(worstAngle <= spread + 0.01f);
    tot.shots += fired;
    // Off again, looking up at the top arc: back where the client got on, one unit higher, the view level at the same yaw.
    const float offYaw = g.angles[1] + ts.rightArc * 0.5f;
    put(place, g.angles[0] + ts.topArc, offYaw, 0, 3);
    const int sets1 = cl.viewAngleSets;
    put(place, g.angles[0] + ts.topArc, offYaw, game::Button::Activate, 1);
    CHECK(!w.mpClientOnTurret(c));
    CHECK(!ts.inUse && !ts.owner);
    CHECK((cl.turretUse.eFlags & 0x300u) == 0);
    {
        const Vec3 o = originOf(pe);
        CHECK(std::fabs(o[0] - gotOn[0]) < 0.01f && std::fabs(o[1] - gotOn[1]) < 0.01f && std::fabs(o[2] - (gotOn[2] + 1.0f)) < 0.01f);
    }
    CHECK(cl.viewAngleSets == sets1 + 1);
    CHECK(std::fabs(cl.setViewAngles[0]) < 0.01f && std::fabs(norm180(cl.setViewAngles[1] - offYaw)) < 0.01f && std::fabs(cl.setViewAngles[2]) < 0.01f);
    // The free gun turns back to its rest: the drop pitch, yaw 0 (200 degrees a second).
    const Vec3 away{place[0] + back[0] * 300.0f, place[1] + back[1] * 300.0f, place[2] + 400.0f};
    put(away, 0, centre, 0, 30);
    CHECK(std::fabs(ts.yaw) < 0.01f);
    CHECK(std::fabs(ts.pitch - ts.dropPitch) < 0.01f);
    CHECK(ts.dropPitch <= 0.0f && ts.dropPitch >= -90.0f);
    std::cout << "  " << g.classname << " " << g.weapon << " at " << g.origin[0] << " " << g.origin[1] << " " << g.origin[2] << " angles " << g.angles[0] << " " << g.angles[1] << " "
              << g.angles[2] << ": arcs top " << ts.topArc << " bottom " << ts.bottomArc << " right " << ts.rightArc << " left " << ts.leftArc << ", " << fired
              << " shots in 2 s, muzzle off the view line " << worstStart << ", widest shot " << worstAngle << " deg (spread " << spread << "), rest pitch " << ts.dropPitch
              << "\n";
}

void sweep(const fs::Vfs& vfs, const std::string& map, const std::string& gt, Totals& tot, std::map<std::string, int>& counts) {
    where = map + " " + gt;
    World w(vfs, map, true);
    w.vm().setLoopGuardIterations(200000u);
    w.cvars["mapname"] = map;
    w.cvars["scr_" + gt + "_timelimit"] = "0";
    w.cvars["scr_" + gt + "_roundlength"] = "30";
    w.mpSetDedicated();
    w.mpStart(gt);
    const int c = w.mpConnect("gunner");
    w.mpBegin(c);
    w.frame();
    w.mpAutoJoin(c);
    for (int i = 0; i < 60; ++i) w.frame();
    Entity* pe = w.mpClientEntity(c);
    CHECK(pe && pe->obj->get("sessionstate").toString() == "playing");
    std::vector<Gun> guns;
    for (const auto& e : w.entities())
        if (e->turret && !e->obj->removed) guns.push_back({e->number, e->turret->weapon, e->classname, originOf(e.get()), anglesOf(e.get())});
    counts[where] = int(guns.size());
    std::cout << where << ": " << guns.size() << " guns\n";
    if (!pe || pe->obj->get("sessionstate").toString() != "playing") return;
    for (const Gun& g : guns) {
        where = map + " " + gt + " " + g.weapon + " @" + std::to_string(int(g.origin[0])) + "," + std::to_string(int(g.origin[1]));
        ++tot.guns;
        tot.weapons.insert(g.weapon);
        if (pe->obj->get("sessionstate").toString() != "playing") {
            CHECK(!"the client is no longer playing");
            break;
        }
        checkGun(w, c, pe, g, tot);
    }
    where = map + " " + gt;
    CHECK(w.vm().errors().empty());
}

} // namespace

int main(int argc, char** argv) {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cerr << "IW2_MAIN not set\n";
        return 1;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    std::vector<std::string> maps{"mp_breakout", "mp_brecourt", "mp_burgundy", "mp_carentan", "mp_dawnville", "mp_decoy", "mp_downtown", "mp_farmhouse",
                                  "mp_harbor",   "mp_leningrad", "mp_matmata", "mp_railyard", "mp_rhine",     "mp_toujane", "mp_trainstation"};
    std::vector<std::string> gts{"dm", "tdm", "sd", "ctf", "hq"};
    if (argc > 1) maps = {argv[1]};
    if (argc > 2) gts = {argv[2]};
    Totals tot;
    std::map<std::string, int> counts;
    for (const std::string& m : maps)
        for (const std::string& gt : gts) sweep(vfs, m, gt, tot, counts);
    std::cout << tot.guns << " guns checked, " << tot.mounted << " mounted, " << tot.shots << " shots; weapons:";
    for (const std::string& n : tot.weapons) std::cout << " " << n;
    std::cout << "\n";
    if (argc <= 1) {
        // The guns the shipped maps place: every map but mp_breakout, mp_harbor and mp_rhine has one in dm.
        CHECK(counts["mp_breakout dm"] == 0 && counts["mp_harbor dm"] == 0 && counts["mp_rhine dm"] == 0);
        CHECK(counts["mp_carentan dm"] == 3 && counts["mp_brecourt dm"] == 5 && counts["mp_toujane dm"] == 3 && counts["mp_railyard dm"] == 2);
        CHECK(counts["mp_railyard sd"] == 2 && counts["mp_toujane sd"] == 1 && counts["mp_matmata sd"] == 2);
        CHECK(tot.mounted == tot.guns && tot.guns > 60);
        CHECK(tot.weapons == (std::set<std::string>{"30cal_stand_mp", "mg42_bipod_stand_mp"}));
    }
    std::cout << (failures ? "mpturretsweep_e2e: FAILED\n" : "mpturretsweep_e2e: ok\n");
    return failures ? 1 : 0;
}
