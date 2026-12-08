#include <cstdio>
#include <cstdlib>
// The player's use key and what it uses (docs/spec/controls.md "Use"): the use scan (0x534490) and the pick of the
// usable entity (0x534d40), the press (0x5343d0 → 0x5342b0 → 0x5341a0), and turrets used by the player (use
// 0x51db50, think 0x51b5c0, release 0x51b3d0).
#include "game/itempickup.h"
#include "game/mpbots.h"
#include "game/mpchat.h"
#include "game/pickupprompt.h"
#include "game/world.h"
#include "game/pmove.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace iw2::game {
namespace {
std::string lowerStr(std::string s) {
    for (char& ch : s) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}
} // namespace

using namespace script;

namespace {

float dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec3 sub(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }

float normalize(Vec3& v) {
    const float l = std::sqrt(dot(v, v));
    if (l > 0) for (float& c : v) c /= l;
    return l;
}

// AngleDelta (0x423f50): a − b wrapped to [−180, 180].
float angleDelta(float a, float b) {
    float d = a - b;
    while (d > 180.0f) d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return d;
}

// AngleNormalize360 (0x4240a0).
float angleNormalize360(float a) {
    while (a < 0.0f) a += 360.0f;
    while (a >= 360.0f) a -= 360.0f;
    return a;
}

Vec3 viewForward(const Vec3& angles) {
    const float rad = 0.0174532924f; // 0x591f50
    const float yaw = angles[1] * rad, pitch = angles[0] * rad;
    return {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch)};
}

// The turret's pitch and yaw towards view angles (0x51db50 / 0x51b140): AngleDelta from the turret's angles, then
// held inside the arcs (a value at or past an arc takes the arc).
void turretAnglesFromView(const TurretState& ts, const Vec3& base, const Vec3& view, float& pitch, float& yaw) {
    float p = angleDelta(view[0], base[0]);
    const float p0 = p;
    if (p0 - ts.bottomArc >= 0.0f) p = ts.bottomArc;
    if (ts.topArc - p0 >= 0.0f) p = ts.topArc;
    pitch = p;
    float y = angleDelta(view[1], base[1]);
    const float y0 = y;
    if (y0 - ts.leftArc >= 0.0f) y = ts.leftArc;
    if (ts.rightArc - y0 >= 0.0f) y = ts.rightArc;
    yaw = y;
}

void turretAnglesFromView(TurretState& ts, const Vec3& base, const Vec3& view) {
    turretAnglesFromView(ts, base, view, ts.pitch, ts.yaw);
}

} // namespace

// The eye (0x4e8b70): on a turret its tag_player, else the origin raised by the view height and moved by the lean
// (0x440380 with roll factor 16 and distance 20, Vec leanOffset).
Vec3 World::playerEye() {
    const Vec3 o = player_->obj->get("origin").asVector();
    if (playerOnTurret() && playerTurret_) {
        Vec3 eye;
        if (playerTurretEye(eye)) return eye;
    }
    const game::Vec lo = leanOffset(playerCmd_.viewAngles[1], playerCmd_.lean);
    return {o[0] + lo[0], o[1] + lo[1], o[2] + playerCmd_.viewHeight + lo[2]};
}

// The turret's pitch and yaw for the given view angles (the same rule as the 20 Hz think), evaluated for any view so
// the client can pose the gun and the eye from one pair per rendered frame.
bool World::playerTurretAnglesFor(const Vec3& view, float& pitch, float& yaw) {
    if (!playerOnTurret() || !playerTurret_ || !playerTurret_->turret) return false;
    const Value a = playerTurret_->obj->get("angles");
    turretAnglesFromView(*playerTurret_->turret, a.isVector() ? a.asVector() : Vec3{0, 0, 0}, view, pitch, yaw);
    return true;
}

// tag_player with the turret bone controls (0x4ab0d0) at the given pitch and yaw instead of the stored think angles.
// The cgame takes the view origin from the turret entity's tag_player in every view calculation (VAs in the patch 1.3 MP
// executable: 0x4cf5a0 from 0x4cfb19, docs/spec/mp-spectate.md "The view of a turret user").
// The turret the player state is locked to is aimed by the frame's view angles minus the turret's angles (0x4cc40f..0x4cc443
// in the MP executable); any other turret by its entity state's angles2. docs/spec/mp-spectate.md "The view of a turret user".
bool World::playerTurretEyeAt(float pitch, float yaw, Vec3& eye) {
    if (!playerTurret_ || playerTurret_->obj->removed || !playerTurret_->turret) return false;
    const float aim[2] = {pitch, yaw};
    return mpTurretEye(playerTurret_->number, aim, eye);
}

bool World::mpTurretEye(int turretEntity, const float* aim, Vec3& eye) {
    Entity* t = entityByNumber(turretEntity);
    if (!t || t->obj->removed || !t->turret) return false;
    TurretState& ts = *t->turret;
    const float sp = ts.pitch, sy = ts.yaw;
    if (aim) ts.pitch = aim[0], ts.yaw = aim[1];
    const bool ok = turretTag(*t, "tag_player", eye);
    ts.pitch = sp;
    ts.yaw = sy;
    return ok;
}

World::MpTurretView World::mpTurretViewAt(int turretEntity, const Vec3& viewAngles, int viewLocked) {
    MpTurretView tv;
    Entity* t = entityByNumber(turretEntity);
    if (!t || t->obj->removed || !t->turret) return tv;
    const Value a = t->obj->get("angles");
    const Vec3 base = a.isVector() ? a.asVector() : Vec3{0, 0, 0};
    tv.aim[0] = std::remainder(viewAngles[0] - base[0], 360.0f);
    tv.aim[1] = std::remainder(viewAngles[1] - base[1], 360.0f);
    if (!mpTurretEye(turretEntity, tv.aim, tv.origin)) return tv;
    tv.valid = true;
    tv.turretEntity = turretEntity;
    tv.firing = viewLocked == 2;
    tv.vertJitter = weaponFloat(t->turret->weapon, "vertviewjitter");
    tv.horizJitter = weaponFloat(t->turret->weapon, "horizviewjitter");
    return tv;
}

World::MpTurretView World::mpClientTurretView(int client, const Vec3& viewAngles) {
    uint32_t bits = 0;
    int lock = 0;
    const Entity* t = mpClientTurretUse(client, bits, lock);
    return t ? mpTurretViewAt(t->number, viewAngles, lock) : MpTurretView{};
}

bool World::playerTurretEye(Vec3& eye) {
    if (!playerTurret_ || playerTurret_->obj->removed) return false;
    return turretTag(*playerTurret_, "tag_player", eye); // 0x4d7730 (prints "no tag_player" when missing)
}

// The use scan (0x534490): entities in the box eye ± (108, 108, 96) that are items (type 2), usable (contents
// 0x200000: turrets, vehicles, trigger_use) or actors with +0x211b. A trigger_use_touch counts while it touches the
// player's box (score −144); any other within 128 (vehicles) or 72 of the eye, measured to its absbox centre, scores
// distance + (1 − (dir · forward + 1) / 2) · 144, −144 more for a trigger_use. Sorted; then each one but a
// trigger_use_touch gets +10000 and drops off the end when the eye → absbox centre line (a turret: its tag_player)
// is blocked for the sight trace 0x44c1b0 (mask 0x11); sorted again.
// Weapon items are candidates (pick: 0x534c80), and so are actors with useable (+0x211b). TODO(spec): [stays: not read] other items; trigger absboxes
// ignore the entity angles.
std::vector<World::UseCandidate> World::scanUsables(const Vec3& eye, const Vec3& forward) {
    const Vec3 po = player_->obj->get("origin").asVector();
    // The player's box is gclient +0x540..0x554 (0x534575..0x5345b2: origin + mins / maxs). Its only writer is the spawn (0x4e9146..0x4e9188
    // copies the entity bounds, the constants (-15,-15,0)..(15,15,70) at 0x5a5bdc), so it does not follow the stance.
    const Vec3 pmin{po[0] - 15, po[1] - 15, po[2]}, pmax{po[0] + 15, po[1] + 15, po[2] + 70};
    std::vector<UseCandidate> list;
    for (const auto& ep : entities_) {
        Entity& e = *ep;
        if (e.obj->removed || e.isSpawner || &e == player_) continue;
        Vec3 mn, mx;
        const bool trigUse = e.classname == "trigger_use", trigTouch = e.classname == "trigger_use_touch";
        if ((trigUse || trigTouch) && mp_) { // setteamfortrigger (MP use scan 0x8121d88): another team skips it
            const Value tt = e.obj->get("$triggerTeam");
            const std::string team = player_->obj->get("sessionteam").toString();
            const int code = team == "allies" ? 2 : team == "axis" ? 1 : 0;
            if (tt.isNumber() && tt.asInt() != 0 && tt.asInt() != code) continue;
            const Value claim = e.obj->get("$claimedBy"); // clientclaimtrigger by another client (0x8121db4)
            if (claim.isNumber() && claim.asInt() != mpClientOf(*player_)) continue;
        }
        if (e.turret) {
            const Vec3 o = e.obj->get("origin").asVector(); // turret bounds (−32, −32, 0)…(32, 32, 56) (0x51e650)
            mn = {o[0] - 32, o[1] - 32, o[2]};
            mx = {o[0] + 32, o[1] + 32, o[2] + 56};
        } else if (e.classname == "script_vehicle") {
            if (!vehicleState(Value(e.obj)).usable || !vehicleUseBounds(e, mn, mx)) continue;
        } else if (e.classname.rfind("weapon_", 0) == 0) {
            // A weapon item (type 2): LaunchItem (0x521e00) gives weapons the bounds (−1, −1, −1)…(1, 1, 1).
            const Vec3 o = e.obj->get("origin").asVector();
            mn = {o[0] - 1, o[1] - 1, o[2] - 1};
            mx = {o[0] + 1, o[1] + 1, o[2] + 1};
        } else if (e.isActor) {
            // An actor with the script field useable (+0x211b) set (0x5346ae..0x5346c4): its absbox, r.mins/maxs (-15, -15, 0)..(15, 15, 72)
            // (the spawn writes them once, 0x4fc709..0x4fc731) widened by 1 as every linked entity.
            if (!isAlive(e) || !e.obj->get("useable").isDefined() || e.obj->get("useable").toString() == "0" || e.obj->get("useable").toString() == "false") continue;
            const Vec3 o = e.obj->get("origin").asVector();
            mn = {o[0] - 16, o[1] - 16, o[2] - 1};
            mx = {o[0] + 16, o[1] + 16, o[2] + 73};
        } else if (trigUse || trigTouch) {
            const Value m = e.obj->get("model");
            if (!m.isString() || !submodelBounds(m.asString(), mn, mx)) continue;
            const Value ov = e.obj->get("origin");
            const Vec3 o = ov.isVector() ? ov.asVector() : Vec3{0, 0, 0};
            for (int i = 0; i < 3; ++i) { mn[size_t(i)] += o[size_t(i)]; mx[size_t(i)] += o[size_t(i)]; }
        } else {
            continue;
        }
        if (mn[0] > eye[0] + 108 || mx[0] < eye[0] - 108 || mn[1] > eye[1] + 108 || mx[1] < eye[1] - 108 ||
            mn[2] > eye[2] + 96 || mx[2] < eye[2] - 96)
            continue;
        if (trigTouch) {
            if (mn[0] <= pmax[0] && pmin[0] <= mx[0] && mn[1] <= pmax[1] && pmin[1] <= mx[1] && mn[2] <= pmax[2] &&
                pmin[2] <= mx[2] && triggerContact(e, pmin, pmax))
                list.push_back({&e, -144.0f});
            continue;
        }
        const float limit = e.vehicle || e.classname == "script_vehicle" ? 128.0f : 72.0f;
        const Vec3 centre{(mn[0] + mx[0]) * 0.5f, (mn[1] + mx[1]) * 0.5f, (mn[2] + mx[2]) * 0.5f};
        Vec3 d = sub(centre, eye);
        const float dist = normalize(d);
        if (dist > limit) continue;
        float score = (1.0f - (dot(d, forward) + 1.0f) * 0.5f) * 144.0f;
        if (trigUse) score -= 144.0f;
        list.push_back({&e, dist + score});
    }
    auto byScore = [](const UseCandidate& a, const UseCandidate& b) { return a.score < b.score; };
    std::sort(list.begin(), list.end(), byScore);
    size_t blocked = 0;
    for (UseCandidate& c : list) {
        if (c.e->classname == "trigger_use_touch") continue;
        Vec3 point;
        if (c.e->turret) {
            if (!turretTag(*c.e, "tag_player", point)) point = c.e->obj->get("origin").asVector();
        } else {
            Vec3 mn, mx;
            if (c.e->classname == "script_vehicle") vehicleUseBounds(*c.e, mn, mx);
            else if (c.e->classname.rfind("weapon_", 0) == 0) {
                const Vec3 o = c.e->obj->get("origin").asVector();
                mn = mx = o;
            } else if (c.e->isActor) {
                const Vec3 o = c.e->obj->get("origin").asVector();
                mn = {o[0] - 16, o[1] - 16, o[2] - 1};
                mx = {o[0] + 16, o[1] + 16, o[2] + 73};
            } else {
                submodelBounds(c.e->obj->get("model").asString(), mn, mx);
                const Value ov = c.e->obj->get("origin");
                const Vec3 o = ov.isVector() ? ov.asVector() : Vec3{0, 0, 0};
                for (int i = 0; i < 3; ++i) { mn[size_t(i)] += o[size_t(i)]; mx[size_t(i)] += o[size_t(i)]; }
            }
            point = {(mn[0] + mx[0]) * 0.5f, (mn[1] + mx[1]) * 0.5f, (mn[2] + mx[2]) * 0.5f};
        }
        // The line test is the sight trace 0x44c1b0 (zero box: 0x41ada0, the point sight walk of the world, static models and
        // entities) with the player's entity as the pass entity (ps+0xa8) and 0x7ff as the second one: unlike a clip trace it
        // keeps no 0.125 surface epsilon, so a target lying on a surface is not blocked by that surface's margin.
        if (collision_->sightBlocked(eye, point, {0, 0, 0}, {0, 0, 0}, 0x11, player_->number, 0x7ff)) {
            c.score += 10000.0f;
            ++blocked;
        }
    }
    std::sort(list.begin(), list.end(), byScore);
    list.resize(list.size() - blocked);
    return list;
}

// A turret the player may use (0x51dac0): turret flag 0x1000, not in use, the player within its half arc
// (0x51d8a0: the angle between the flat direction of the arc centre, yaw + right arc + (|right| + |left|) / 2, and
// the flat player → turret direction at most (|right| + |left|) / 2, so the player stands behind the gun), no
// grenade being cooked (ps+0x3c) and on the ground.
bool World::turretUsableByPlayer(Entity& t) {
    return turretUsableBy(t, player_->obj->get("origin").asVector(), playerCmd_.grenadeFuseMs, playerCmd_.onGround);
}

// The same test for any user (MP 0x810c358 for every client: not in use, the arc test 0x810c1be, no fuse, a ground entity).
bool World::turretUsableBy(Entity& t, const Vec3& po, int grenadeFuseMs, bool onGround) {
    const TurretState& ts = *t.turret;
    if (!(ts.flags & 0x1000u) || ts.inUse) return false;
    const Vec3 to = t.obj->get("origin").asVector();
    const Vec3 ta = t.obj->get("angles").isVector() ? t.obj->get("angles").asVector() : Vec3{0, 0, 0};
    // Arcs as the use sets them (+0x38 right, +0x40 left; the setup values are copied over at use).
    const float half = (std::fabs(ts.rightArc) + std::fabs(ts.leftArc)) * 0.5f;
    float centre = ta[1] + ts.rightArc + half;
    centre = angleNormalize360(centre + 180.0f) - 180.0f; // 0x424040 (AngleNormalize180)
    const float rad = 0.0174532924f;
    Vec3 dir{std::cos(centre * rad), std::sin(centre * rad), 0};
    normalize(dir);
    Vec3 d{to[0] - po[0], to[1] - po[1], 0}; // player → turret (0x51d962: turret +0xdc − player +0xdc)
    normalize(d);
    float a = std::acos(std::clamp(dot(d, dir), -1.0f, 1.0f)); // 0x565d70
    if (a > 3.1415927f || a < -3.1415927f) a = 3.1415927f;
    if (!(a * 57.2957763671875f <= half)) return false;
    if (grenadeFuseMs != 0) return false;
    return onGround;
}

// What the use key would use now (0x534d40): nothing while dead, in the binocular weapon states 0x11 … 0x16, in a
// vehicle, on a turret or mantling. Otherwise the first scan candidate that is usable: a trigger_use(_touch) with a
// cursor hint (+0x98, 2 at spawn 0x52cde0 unless the cursorhint key changes it; never 0 there) ends the search
// either way, a turret (0x51dac0) or a vehicle (0x512200) only when usable, anything else is skipped.
// The pickup prompt for a weapon item (cgame 0x4a99b0, game::pickupPrompt in pickupprompt.h): PICKUPNEWWEAPON when the weapon is of class
// item, has an offhandClass, or a primary slot is free; otherwise SWAPWEAPONS unless the hinted weapon is the one in its slot.
// Checked against 0x4a99b0: def+0x84 is offhandClass (weapon field table row at 0x5a800c), def+0x7c weaponClass (9 = item), def+0x80
// weaponSlot, whose enum has only none / primary / primaryb, so there are no slots above 2. The slot byte table (0xf70e10 + class) is
// indexed by the slot class. A weapon with slot none that is neither item class nor offhand class occurs in the shipped weapon files only as turret / non-player weapons, which are never pickup items, so that branch is not reached (it yields the swap text here).
// The current weapon is the player state's: a network client's is the weapon of the newest snapshot (mpSetRemoteWeapon), not the view
// weapon's animation state, which still holds the old weapon while it is lowered.
std::string World::pickupHintText(const std::string& w) {
    const Inventory& inv = inventory(*player_);
    auto slotOf = [&](const std::string& name) {
        const std::string s = name.empty() ? std::string() : lowerStr(weaponField(name, "weaponSlot"));
        return s == "primary" ? 1 : s == "primaryb" ? 2 : 0;
    };
    PickupPromptInput in;
    in.weapon = w;
    const std::string off = lowerStr(weaponField(w, "offhandClass"));
    in.itemClass = lowerStr(weaponField(w, "weaponClass")) == "item";
    in.hasOffhandClass = !off.empty() && off != "none";
    in.slot = slotOf(w);
    in.slotWeapon[1] = inv.slot[1];
    in.slotWeapon[2] = inv.slot[2];
    in.current = mpRemote_ ? remoteWeapon_ : lowerStr(player_->obj->get("$weapon").toString());
    in.currentSlot = slotOf(in.current);
    return pickupPrompt(in);
}

World::PlayerUseHint World::vehicleUseHint(const std::string& turretWeapon) {
    PlayerUseHint h;
    h.hint = 2;
    if (!turretWeapon.empty()) h.text = weaponField(lowerStr(turretWeapon), "useHintString");
    return h;
}

float World::cvarFloat(const std::string& name, float def) const {
    const auto it = cvars.find(name);
    if (it == cvars.end()) return def;
    char* end = nullptr;
    const float v = std::strtof(it->second.c_str(), &end);
    return end == it->second.c_str() ? def : v;
}

void World::findPlayerUseEntity() {
    playerUseEntity_ = -1;
    playerUseHint_ = {};
    // A network client does not search its own map copy: the hint comes from the server's player state.
    if (mpRemote_) {
        if (player_ && isAlive(*player_)) {
            playerUseHint_ = remoteUseHint_;
            // The pickup prompt of a weapon item is chosen when the hint is drawn, against the weapons the player holds now (cgame
            // 0x4a99b0 reads the current player state each frame; VA 0x4c5a80 in the patch 1.3 MP executable): the hint of a snapshot
            // and the inventory it came with must not be paired with an older inventory.
            if (!playerUseHint_.weapon.empty() && playerUseHint_.text.empty() && remoteHintPickupPrompt_ && this->weapon(playerUseHint_.weapon))
                playerUseHint_.text = pickupHintText(playerUseHint_.weapon);
        }
        return;
    }
    if (!player_ || !isAlive(*player_)) return;
    // On a turret (0x534ce0): its weapon's hint with dropHintString when the weapon has one.
    if (playerOnTurret() && playerTurret_ && playerTurret_->turret) {
        const std::string& w = playerTurret_->turret->weapon;
        const std::string drop = weaponField(w, "dropHintString");
        if (!drop.empty()) playerUseHint_ = {0, w, drop};
        return;
    }
    if (playerCmd_.weaponState >= 0x11 && playerCmd_.weaponState <= 0x16) return;
    if ((pmFlags_ & 0x20000) || player_->usingVehicle >= 0) return;
    if (playerUseState_ != 0 || playerCmd_.mantling) return;
    const Vec3 eye = playerEye();
    for (const UseCandidate& c : scanUsables(eye, viewForward(playerCmd_.viewAngles))) {
        Entity& e = *c.e;
        if (e.classname == "trigger_use" || e.classname == "trigger_use_touch") {
            // Hint +0x98 (setcursorhint, 2 from spawn), string +3 (sethintstring).
            playerUseEntity_ = e.number;
            const Value h = e.obj->get("$cursorhint"), str = e.obj->get("$hintstring");
            playerUseHint_.hint = h.isNumber() ? h.asInt() : 2;
            if (str.isNumber()) playerUseHint_.text = hintStrings_.at(str.asInt());
            return;
        }
        if (e.isActor) {
            // 0x534ec5: an actor whose sentient team (+4) is 2 (allies) or 3 (neutral) is the target with hint 4 and its hint string
            // (+0x2124, sethintstring); another team clears the target. Either way the search ends.
            const Value tm = e.obj->get("team");
            const std::string ts = tm.isString() ? tm.asString() : std::string();
            if (ts == "allies" || ts == "neutral") {
                playerUseEntity_ = e.number;
                playerUseHint_.hint = 4;
                const Value str = e.obj->get("$hintstring");
                if (str.isNumber()) playerUseHint_.text = hintStrings_.at(str.asInt());
            }
            return;
        }
        if (e.classname.rfind("weapon_", 0) == 0) {
            // 0x534c80: a weapon item is usable when the weapon is not a grenade (weaponType, def +0x78 ≠ 1) and not
            // owned; the hint is the weapon's (index + 4). The giType 3 branch of 0x534c80 (hint 3, no condition) is unreachable in the SP exe: the
            // item table 0x5a66f8 is rebuilt from the weapon definitions only (0x4dc320 sets giType 1; 0x4dc280 zeroes giType of every entry
            // from index 1) and the exe has no "item_health" string, so there are no health items to model.
            const std::string w = lowerStr(e.classname.substr(7));
            if (!weapon(w) || lowerStr(weaponField(w, "weaponType")) == "grenade" || inventory(*player_).owned.count(w)) continue;
            playerUseEntity_ = e.number;
            playerUseHint_.weapon = w;
            playerUseHint_.text = pickupHintText(w);
            return;
        }
        if (e.turret) {
            if (!turretUsableByPlayer(e)) continue;
            // Weapon hint (weapon index + 4) with useHintString when the weapon has one (+0x56c / +0x574).
            playerUseHint_.weapon = e.turret->weapon;
            playerUseHint_.text = weaponField(e.turret->weapon, "useHintString");
        } else if (e.classname == "script_vehicle") {
            const VehicleState& v = *e.vehicle;
            const Value h = e.obj->get("health");
            if (v.owner >= 0 || std::fabs(v.forwardSpeed) > 1.0f || !h.isNumber() || h.asInt() < 1 || !v.usable) continue;
            playerUseHint_ = vehicleUseHint(v.info ? v.info->turretWeapon : std::string());
        } else {
            continue;
        }
        playerUseEntity_ = e.number;
        return;
    }
}

// A use (0x5341a0): "trigger" with the user, then the entity type's use function: a vehicle's 0x512f00 (in or
// out), a turret's 0x51db50; trigger_use's (0x52cdd0) does nothing more.
void World::usePlayerEntity(Entity& e) {
    if (e.classname.rfind("weapon_", 0) == 0) {
        // A use of a weapon item sends "touch" with the user (0x5341a0, the item branch) and runs Touch_Item; its "trigger" comes
        // from the pickup itself (0x52173e..0x52176f), see pickUpWeaponItem. A script that spawned the item (silotown_assault.gsc:1198..1202,
        // a hidden suspended sniper rifle) waits for that "trigger"; a thread woken by it resumes in the frame's script stage.
        pickUpWeaponItem(e);
        return;
    }
    if (e.classname == "script_vehicle") {
        vehicleState(Value(e.obj));
        useVehicle(e, *player_);
        return;
    }
    // 0x534223: an actor (eType 9) whose sentient holds a node (+0x2c) hands it to the player's sentient before the notify
    // (0x519050 with ESI = that node, EDI = the player's sentient: the player takes it over and the actor is evicted).
    if (e.isActor && e.claimedNode >= 0) claimNode(*player_, e.claimedNode, true);
    vm_.notify(e.obj, "trigger", {Value(player_->obj)});
    if (e.obj->removed) return;
    if (e.turret) playerUseTurret(e);
}

// The player gets on a turret (0x51db50).
void World::playerUseTurret(Entity& t) {
    TurretState& ts = *t.turret;
    playerUseState_ = 1;
    ts.inUse = true;
    ts.owner = player_->obj;
    playerTurret_ = &t;
    ts.flags |= 0x800u; // first frame
    ts.rightArc = ts.setupRightArc;
    ts.leftArc = ts.setupLeftArc;
    ts.savedOrigin = player_->obj->get("origin").asVector();
    ts.savedStance = playerCmd_.stance;
    playerEFlags_ = ts.stance == 2 ? 0x100u : ts.stance == 1 ? 0x200u : 0x300u;
    const Vec3 base = t.obj->get("angles").isVector() ? t.obj->get("angles").asVector() : Vec3{0, 0, 0};
    turretAnglesFromView(ts, base, playerCmd_.viewAngles);
    setTurretViewClamp(ts, base);
    vm_.notify(t.obj, "turretownerchange");
}

// The view clamp ps+0xe8..+0xf4 of a player on a turret: the middle of its arcs and half their range (pitch, yaw), from the
// turret's base angles and current arcs (set when the player gets on; the network clients' turret code passes its own state).
void World::setTurretViewClamp(const TurretState& ts, const Vec3& base) {
    viewClampRange_[0] = angleDelta(ts.bottomArc, ts.topArc) * 0.5f;
    viewClampBase_[0] = angleNormalize360(base[0] + ts.bottomArc - viewClampRange_[0]);
    viewClampRange_[1] = angleDelta(ts.leftArc, ts.rightArc) * 0.5f;
    viewClampBase_[1] = angleNormalize360(base[1] + ts.leftArc - viewClampRange_[1]);
}

void World::setPlayerViewClamp(const Entity& t) {
    const Vec3 base = t.obj->get("angles").isVector() ? t.obj->get("angles").asVector() : Vec3{0, 0, 0};
    setTurretViewClamp(*t.turret, base);
}

// After a savegame load: the saved ps eFlags / use state say the player is on a turret, and the turret's saved owner names the
// player. The turret pointer (ps+0x568) is rebound to that turret, with the view clamp it had. When no turret in the
// world holds the player (a turret removed in the meantime), the on-turret state is dropped so the player is not left in a
// turret view without a gun. The original does no rebind: ps+0x568 holds the turret's entity number and is saved with the client record
// (docs/spec/savegame.md, "Player on a turret"); openiw2 keeps a pointer, so it is restored from the turret's owner here.
void World::rebindPlayerTurret() {
    playerTurret_ = nullptr;
    playerViewLocked_ = 0;
    if (!player_) return;
    for (const auto& e : entities_) {
        if (!e->turret || e->obj->removed || !e->turret->inUse || e->turret->owner != player_->obj) continue;
        playerTurret_ = e.get();
        setPlayerViewClamp(*e);
        playerViewLocked_ = 1;
        return;
    }
    playerEFlags_ &= ~0x300u;
    if (playerUseState_ == 1 || playerUseState_ == 2) playerUseState_ = 0;
}

void World::clampPlayerView(float& pitch, float& yaw) const {
    if (!playerOnTurret()) return;
    float* v[2] = {&pitch, &yaw};
    for (int i = 0; i < 2; ++i) {
        const float d = angleDelta(*v[i], viewClampBase_[i]);
        if (d > viewClampRange_[i]) *v[i] = viewClampBase_[i] + viewClampRange_[i];
        else if (d < -viewClampRange_[i]) *v[i] = viewClampBase_[i] - viewClampRange_[i];
        else continue;
        *v[i] = angleNormalize360(*v[i]);
        if (*v[i] > 180.0f) *v[i] -= 360.0f;
    }
}

// Getting off (0x51b3d0): the fire countdown stops, the stance the player had comes back, the player returns to
// where it got on (0x4e8890: + 1 up), its view is set to its entity's angles (0x4e8940: level, the view's yaw), and the
// turret is free again: "turret_deactivate" while it was in use, then "turretownerchange".
void World::releasePlayerTurret(Entity& t) {
    TurretState& ts = *t.turret;
    ts.fireCountdownMs = 0;
    TurretRelease r;
    r.stance = ts.savedStance;
    ts.savedStance = -1;
    r.origin = {ts.savedOrigin[0], ts.savedOrigin[1], ts.savedOrigin[2] + 1.0f};
    player_->obj->set("origin", Value(r.origin));
    turretRelease_ = r;
    turretReleaseView(playerCmd_.viewAngles[1]);
    playerEFlags_ &= ~0x300u;
    playerTurret_ = nullptr;
    playerUseState_ = 0;
    playerViewLocked_ = 0;
    if (ts.inUse) vm_.notify(t.obj, "turret_deactivate");
    ts.inUse = false;
    ts.owner.reset();
    ts.flags &= ~0x800u;
    vm_.notify(t.obj, "turretownerchange");
}

// The view of a user that gets off (0x51b3d0 calls SetClientViewAngle 0x4e8940 with the user's entity angles; the 1.3 Linux
// dedicated server 0x810b9a4 -> 0x810a708 -> 0x80f85d8). The client think writes those angles after every command as
// (0, view yaw, 0) (0x4e7dd9..0x4e7e0a; 0x80f6588..0x80f65aa), so the view comes back level with the yaw it had: a
// player who looked up or down the gun's arc does not keep that pitch. Single player and the host's own client get it
// through the front end (takePlayerViewAngles), any other client through its view angle request (the network game's
// delta angles; a bot's own view).
void World::turretReleaseView(float yaw) {
    const Vec3 a{0, yaw, 0};
    if (mpRemote_) return; // a network client's view is set by the server's delta angles
    if (!mp_) {
        playerViewAngles_ = a;
        return;
    }
    const int c = player_ ? mpClientOf(*player_) : -1;
    if (c < 0) return;
    MpClient& cl = mp_->clients[size_t(c)];
    cl.setViewAngles = {a[0], a[1], a[2]};
    ++cl.viewAngleSets;
    if (size_t(mp_->localClient) < mp_->clients.size() && mp_->clients[size_t(mp_->localClient)].ent == player_) playerViewAngles_ = a;
    if (bots_)
        for (MpBot& b : bots_->bots)
            if (b.client == c) b.pitch = a[0], b.yaw = a[1];
}

// Each frame on a turret (0x51b5c0): while the player is on it (+0x112 == 1) and alive, the turret follows the view
// (0x51b140), the player stands 34 units behind the turret origin along the barrel at its own height (0x51afe0),
// and attack fires every fireTime (0x51b2b0: timer −50 per frame; at ≤ 0 with attack the timer restarts at
// fireTime and 0x51b250 shoots); the fire countdown runs down (0x51b320). Otherwise the player gets off.
void World::thinkPlayerTurret() {
    // A network client's turret is run by the server; its state comes from the snapshots (mpSetRemoteTurret) and its
    // sounds from the turret's entity state and events (mpSetRemoteTurretSound).
    if (mpRemote_) return;
    if (!playerOnTurret() || !playerTurret_) return;
    // Multiplayer: the release of the turret think puts the user back and toggles the teleport bit of his eFlags (0x810b9a4 ->
    // 0x810a708, at 0x810a775), so the clients do not interpolate him from the gun to that place.
    const auto countTeleport = [this] {
        if (const int c = mp_ && player_ ? mpClientOf(*player_) : -1; c >= 0) ++mp_->clients[size_t(c)].teleports;
    };
    Entity& t = *playerTurret_;
    if (t.obj->removed || !t.turret) {
        // G_FreeEntity (0x4d7e60) runs 0x51da40 for an entity with turret info: a client user gets off through 0x51b3d0 (stance and
        // origin back as in releasePlayerTurret), an actor user gives the turret up (0x54b020). The script object is gone, so no notify.
        if (t.turret) {
            TurretState& ts = *t.turret;
            ts.fireCountdownMs = 0;
            TurretRelease r;
            r.stance = ts.savedStance;
            ts.savedStance = -1;
            r.origin = {ts.savedOrigin[0], ts.savedOrigin[1], ts.savedOrigin[2] + 1.0f};
            player_->obj->set("origin", Value(r.origin));
            turretRelease_ = r;
            turretReleaseView(playerCmd_.viewAngles[1]);
            countTeleport();
            ts.inUse = false;
            ts.owner.reset();
        }
        playerEFlags_ &= ~0x300u;
        playerTurret_ = nullptr;
        playerUseState_ = 0;
        playerViewLocked_ = 0;
        return;
    }
    TurretState& ts = *t.turret;
    // In multiplayer the turret think also needs its user in session state playing (0x810bb0a): a spectator or a client
    // at the intermission is taken off the gun (docs/spec/turrets.md "Multiplayer").
    const bool mpNotPlaying = mp_ && player_->obj->get("sessionstate").isString() && player_->obj->get("sessionstate").toString() != "playing";
    if (playerUseState_ != 1 || !isAlive(*player_) || mpNotPlaying) {
        releasePlayerTurret(t);
        countTeleport();
        return;
    }
    const Vec3 base = t.obj->get("angles").isVector() ? t.obj->get("angles").asVector() : Vec3{0, 0, 0};
    turretAnglesFromView(ts, base, playerCmd_.viewAngles);
    ts.flags &= ~0x800u;
    t.obj->set("$turretangles", Value(Vec3{ts.pitch, ts.yaw, 0}));
    const Vec3 f = viewForward({base[0] + ts.pitch, base[1] + ts.yaw, 0});
    const Vec3 to = t.obj->get("origin").asVector(), po = player_->obj->get("origin").asVector();
    // Multiplayer (MP 0x51c860 -> 0x51bdf0, docs/spec/mp-players.md "The gunner's place"): the client stands where its posed
    // turret animation puts it and faces as it does; until its legs play the turret animation it stays where it got on.
    // openiw2: a client without a body animation (no multiplayer tree loaded) is held 34 units behind the gun as in single player.
    const int mpc = mp_ ? mpClientOf(*player_) : -1;
    Vec3 placed{}, placedAngles{};
    if (mpc >= 0 && player_->anim) {
        if (const int node = mpTurretPoseNode(mpc); node > 0 && mpTurretPlace(*player_, t, node, true, playerCmd_.viewHeight, placed, placedAngles)) {
            player_->obj->set("origin", Value(placed));
            player_->obj->set("angles", Value(placedAngles));
        }
    } else {
        player_->obj->set("origin", Value(Vec3{to[0] - f[0] * 34.0f, to[1] - f[1] * 34.0f, po[2]}));
    }
    playerViewLocked_ = 1; // 0x51b2df
    ts.firing = false;     // multiplayer: eFlags 0x40 of the turret, cleared by every think (0x810b8b6)
    ts.fireTimerMs -= 50;
    if (ts.fireTimerMs < 1) {
        ts.fireTimerMs = 0;
        if (playerCmd_.buttons & 1) {
            // fireTime (weapondef +0x204, in ms)
            const auto* w = weapon(ts.weapon);
            const auto it = w ? w->find("firetime") : std::map<std::string, std::string>::const_iterator{};
            ts.fireTimerMs = w && it != w->end() ? int(std::atof(it->second.c_str()) * 1000.0f) : 0;
            shootTurret(t);
            playerViewLocked_ = 2; // 0x51b287
            ts.firing = mp_ != nullptr; // and set by a think that fired (0x810b91e): the clients' fire animation of the gun
        }
    }
    // The player variants (loopFireSoundPlayer / stopFireSoundPlayer, the "local" channel: no position) are single player's
    // (0x51b320 with a client owner). The multiplayer server's fire sound function reads only loopFireSound and stopFireSound
    // (the 1.3 Linux dedicated server 0x810b926: turret info bytes +0x40 and +0x42; nothing in its turret code 0x810a708..
    // 0x810c910 reads +0x41 / +0x43) and the client plays what the entity state names (docs/spec/turrets.md "Multiplayer"):
    // every gun sounds at the gun, for its gunner too.
    turretFireSound(t, !mp_);
}

// The client think's use part. ClientThink_real (…0x4e7eda) handles the press first: buttons old / new, then 0x5343d0
// (+activate 8 or +usereload 0x20; g_useholdtime 0 so the use happens at once, 0x534350) gets out of the vehicle, off the
// turret (+0x112 = 2, the turret think releases), or uses what the last pick found. The end-of-frame function (0x4e7f90)
// then runs the turret think (0x51b5c0), and, when client+0 is non-zero (not modelled) and the level time is past 500 ms, the crosshair
// target (0x535070) and the pick for the next frame (0x534d40), and P_DamageFeedback (0x4e7040) last. The global 0x9bef24
// that gates 0x5342b0 / 0x534350 is the script system's level object id (written 0x46e130, cleared 0x46e462): set whenever
// a level runs.
void World::runPlayerUse() {
    if (!player_) return;
    // ClientThink runs every usercmd, several per server frame, and handles the press of each; a key tapped and released between two
    // frames is a press all the same, so the bits that went down in any command since the last frame count (useEdge_).
    const uint32_t pressed = (playerCmd_.buttons & ~playerOldButtons_) | useEdge_;
    playerOldButtons_ = playerCmd_.buttons;
    const bool binoculars = playerCmd_.weaponState >= 0x11 && playerCmd_.weaponState <= 0x16;
    if ((pressed & 0x28) && !binoculars) {
        if ((pmFlags_ & 0x20000) && player_->usingVehicle >= 0) {
            Entity* v = entityByNumber(player_->usingVehicle);
            if (v && v->vehicle && v->vehicle->usable) useVehicle(*v, *player_);
        } else if (playerUseState_ != 0) {
            playerUseState_ = playerOnTurret() ? 2 : 0;
        } else if (!playerCmd_.mantling && playerUseEntity_ >= 0) {
            // Multiplayer: a turret is tested again right before the use (lnxded 0x812110c -> 0x810c358), so a gun another client
            // got on earlier in the frame is not taken over (World::mpClientTurret).
            if (Entity* e = entityByNumber(playerUseEntity_); e && !e->obj->removed && !(mp_ && e->turret && !turretUsableByPlayer(*e))) usePlayerEntity(*e);
        }
    }
    thinkPlayerTurret();
    if (mpRemote_ || timeMs_ > 500) { // a network client's hint is the server's, from the first tick
        updateCrosshairTarget(); // 0x535070
        findPlayerUseEntity();
    }
    damageFeedback(); // P_DamageFeedback (0x4e7040) in the client think
}

} // namespace iw2::game

namespace iw2::game {

// Using a weapon item (0x5341a0 type 2 → Touch_Item 0x521a90 → 0x521ad0 → Pickup_Weapon 0x521170): "touch" on the
// item with the player; a weapon the player does not own is taken: with no free primary slot the current weapon
// is dropped as its item in the used item's place (0x5220f0, then 0x521551..0x52157c) and its slot gets the new one; the item's ammo is
// given (item +0x148 stock / +0x154 clip) and the player switches to it (0x532060); the item goes away (0x4d7c30).
// The item ammo rules (random 0x370/0x374 ranges, caps) and the pickup events 0x90/0x91 are modelled (resolveItemAmmo, raisePickupEvent).
// TODO(spec): [stays: not sent by the port] the "menu_show_notify" the pickup sends to the client (argument 4 when the weapon's
// offhandClass is set, else 1; 0x5217d0..0x521832): it touches the fade time of HUD menu 1 or 4 (see the front end), which the pickup
// events only approximate. By use, BG_CanItemBeGrabbed (0x4fad50, called from Touch_Item at 0x521b2a after the "touch" notify of
// the use branch) also needs room for rounds (0x4dcc00 > 0) for a weapon the player does not own (0x4fade2); a refusal takes nothing
// and, for a weapon of slot class 1 or 2 (def +0x80, 0x521bab..0x521bc3), prints GAME_CANT_GET_PRIMARY_WEAP_MESSAGE (0x521bc9).
void World::pickUpWeaponItem(Entity& item) {
    const std::string w = lowerStr(item.classname.substr(7));
    if (!player_ || !weapon(w)) return;
    vm_.notify(item.obj, "touch", {Value(player_->obj)});
    if (item.obj->removed) return;
    Inventory& inv = inventory(*player_);
    if (inv.owned.count(w)) {
        // The weapon is owned: only its rounds are taken (pickUpOwnedWeapon, 0x521656). The multiplayer pickup keeps its own flow.
        if (!mp_ && pickUpOwnedWeapon(item, w, true)) freeEntity(item);
        return;
    }
    // 0x521b2a: room for rounds of the new weapon (single player; the multiplayer pickup keeps its own flow).
    if (!mp_ && !canGrabWeaponItem(false, false, false, weaponRoom(inv, w))) {
        const std::string sl = lowerStr(weaponField(w, "weaponSlot"));
        if (sl == "primary" || sl == "primaryb") clientCommands_.push_back({"gm", "GAME_CANT_GET_PRIMARY_WEAP_MESSAGE"});
        return;
    }
    Entity* droppedItem = nullptr; // the swapped-out weapon item, the second "trigger" argument (0x521637..0x521651)
    // Slot choice (0x521394..0x52150c). Slot class = weaponSlot (def +0x80: primary 1, primaryb 2). A free slot of 0x4dcae0 (slot 1, else 2)
    // takes the weapon. With both slots full: the held weapon (ps+0xb0) is dropped when it has the same slot class (0x52146d); else, when
    // the player has neither stock nor clip of the new weapon's ammo / clip type (0x5214ac..0x5214e9), the slot-1 weapon is dropped;
    // otherwise nothing is taken and the client gets gm "GAME_CANT_GET_PRIMARY_WEAP_MESSAGE" (0x58dff4).
    // 0x4dcb20 (slot pairing for slotStackable weapons, def +0x88) also lets a pickup through; no SP weapon file sets slotStackable, so it
    // never applies. TODO(spec): [stays: not reached with the shipped weapons] the console warning 0x58e020 (0x5213d0..0x521428): it is printed, and nothing is taken, when the held weapon is in
    // neither slot (0x4dca70 gives 0), no stackable pairing (0x4dcb20) and no free slot (0x4dcae0); with the shipped weapons the held weapon is
    // always a slot weapon, so it is not reached and not ported.
    auto slotClass = [&](const std::string& n) {
        const std::string sl = lowerStr(weaponField(n, "weaponSlot"));
        return sl == "primary" ? 1 : sl == "primaryb" ? 2 : 0;
    };
    const int newClass = slotClass(w);
    if (newClass != 0 && !inv.slot[1].empty() && !inv.slot[2].empty()) {
        const std::string held = lowerStr(player_->obj->get("$weapon").toString());
        std::string cur;
        if (!held.empty() && held != "none" && inv.owned.count(held) && slotClass(held) == newClass) cur = held;
        else if (inv.ammo[weaponField(w, "ammoName")] == 0 && inv.clip[weaponField(w, "clipName")] == 0) cur = inv.slot[1];
        if (cur.empty()) {
            clientCommands_.push_back({"gm", "GAME_CANT_GET_PRIMARY_WEAP_MESSAGE"});
            return;
        }
        Entity& dropped = spawnEntity("weapon_" + cur);
        droppedItem = &dropped;
        // 0x5220f0: the player's stock (ps+0x118 by ammoName) and clip (ps+0x318 by clipName) move onto the item (+0x148 / +0x154,
        // -1 for none, 0x522328..0x522340) and are cleared in the player state.
        {
            int& st = inv.ammo[weaponField(cur, "ammoName")];
            int& cl = inv.clip[weaponField(cur, "clipName")];
            dropped.obj->set("$ammoStock", Value(int32_t(st != 0 ? st : -1)));
            dropped.obj->set("$ammoClip", Value(int32_t(cl != 0 ? cl : -1)));
            st = cl = 0;
        }
        const std::string wm = weaponField(cur, "worldModel");
        if (!wm.empty()) dropped.obj->set("model", Value(wm));
        // 0x5220f0 launches the new item from the player (LaunchItem 0x521f70, ecx = 0), but Pickup_Weapon then overrides that
        // (0x521551..0x52157c): spawnflags +0x124 and groundEntityNum +0xc are copied from the used item, G_SetOrigin (0x4d8380:
        // trBase = the used item's currentOrigin +0xdc, trType 0, trTime / trDuration 0, trDelta 0) and G_SetAngles (0x4d83c0:
        // the used item's currentAngles +0xe8, apos stationary), then the item is linked (0x44b2d0). So the swap is static: the
        // old weapon lies exactly where the used item lay (which Touch_Item frees afterwards, 0x521c4a) and does not fly.
        dropped.obj->set("origin", item.obj->get("origin"));
        dropped.obj->set("angles", item.obj->get("angles").isVector() ? item.obj->get("angles") : Value(Vec3{0, 0, 0}));
        if (item.obj->get("spawnflags").isNumber()) dropped.obj->set("spawnflags", item.obj->get("spawnflags"));
        dropped.obj->set("$trtype", Value(int32_t(0)));
        dropped.obj->set("$trtime", Value(0.0f));
        dropped.obj->set("$trduration", Value(int32_t(0)));
        dropped.obj->set("$trbase", dropped.obj->get("origin"));
        dropped.obj->set("$trdelta", Value(Vec3{0, 0, 0}));
        {
            const Value g = item.obj->get("$groundent");
            dropped.obj->set("$groundent", g.isNumber() ? g : Value(int32_t(kItemNoGround)));
        }
        const int slot = inv.slot[1] == cur ? 1 : 2;
        takeWeapon(inv, cur);
        // 0x4dc8a0: taking the held weapon clears ps weapon at once, so the swap has no putaway.
        if (cur == held) player_->obj->set("$weapontaken", Value(true));
        giveWeapon(inv, w);
        if (inv.slot[slot] != w) {
            for (auto& sname : inv.slot)
                if (sname == w) sname.clear();
            inv.slot[slot] = w;
        }
    } else {
        giveWeapon(inv, w);
    }
    // The item's ammunition (0x52117f..0x52133f: +0x148 stock / +0x154 clip; unset (0) resolves from dropAmmoMin/Max or half to a full
    // clip, negative counts as none): the clip slot is set to the item's clip (anything over clipSize goes to the stock, 0x5215c3..0x521611),
    // the stock is added (0x520e40). An NPC's dropped weapon thus brings its own rounds, independent of what the player had before.
    {
        ItemAmmo a{item.obj->get("$ammoStock").isNumber() ? item.obj->get("$ammoStock").asInt() : 0,
                   item.obj->get("$ammoClip").isNumber() ? item.obj->get("$ammoClip").asInt() : 0};
        a = resolveItemAmmo(a, weaponInt(w, "dropAmmoMin"), weaponInt(w, "dropAmmoMax"), weaponInt(w, "clipSize"), weaponInt(w, "maxAmmo"),
                            meleeSeed_);
        const int clipSize = weaponInt(w, "clipSize");
        int stock = std::max(a.stock, 0), clip = std::max(a.clip, 0);
        if (clip > clipSize) stock += clip - clipSize, clip = clipSize;
        inv.clip[weaponField(w, "clipName")] = clip;
        int& st = inv.ammo[weaponField(w, "ammoName")];
        int& cl = inv.clip[weaponField(w, "clipName")];
        // 0x520e40: stock += item stock; a clipOnly weapon (+0x340) first tops its clip up from the stock (0x520de0: n = min(clipSize -
        // clip, stock)) and then zeroes the stock (0x520ed8, gentity +0x100 is 0 for the player); else the stock is capped at the ammo's
        // maxAmmo (0x520efd..0x520f1b). The clip is capped at clipSize (0x520f1d..0x520f3b). The shared-ammo trim follows.
        st += stock;
        if (weaponInt(w, "clipOnly") != 0) {
            const int n = std::min(clipSize - cl, st);
            if (n > 0) st -= n, cl += n;
            st = 0;
        }
        st = std::min(st, weaponInt(w, "maxAmmo"));
        cl = std::min(cl, clipSize);
        trimSharedAmmo(inv, w); // 0x520f3d..0x520ff5
    }
    player_->obj->set("$weapon", Value(w)); // switch to it (0x532060)
    playPickupSound(pickupSoundAlias(weaponField(w, "pickupSound"), false, soundExists)); // event 0x90 on the player (Touch_Item 0x521c41)
    raisePickupEvent(w, false);
    // After the swap, the item's "trigger" with the user and the dropped weapon item, or undefined when the weapon went into a free slot
    // (0x52173e: 0x46efb0 pushes undefined, 0x521637 pushes the dropped item; notify of the item, 2 arguments), then "pickup" on the player
    // with the used item and the same dropped item (0x5217a0..0x5217c8; the walk-over pickup in itempickupworld.cpp sends it too).
    // beltot.gsc:1695..1701 (attach_weapon) re-attaches the dropped weapon to the truck from it. The multiplayer drop pickup keeps its own flow.
    if (!mp_) {
        const Value old = droppedItem ? Value(droppedItem->obj) : Value();
        vm_.notify(item.obj, "trigger", {Value(player_->obj), old});
        vm_.notify(player_->obj, "pickup", {Value(item.obj), old});
    }
    freeEntity(item);
}

} // namespace iw2::game

namespace iw2::game {

std::vector<World::CompassMarker> World::compassFriendlies() const {
    std::vector<CompassMarker> out;
    if (mp_) {
        // MP compass (0x4dafe0): the local client's living teammates; nothing for team 0 (DM) or a spectator (3).
        const int lt = mpLocalTeam();
        if (lt == 0 || lt == 3) return out;
        // The local client in the killcam: the player entities of the shown frame (the snapshot the killcam client gets is the
        // archived one, docs/spec/mp-hud.md "The live world and the killcam"), not where the teammates are now.
        // TODO(spec): whose team the 1.3 compass tests in a killcam (the followed player state's client or the own one);
        // the own team is kept.
        if (const int64_t kn = mpRemote_ ? -1 : mpKillcamFrame(); kn >= 0) {
            const ArchivedFrame* f = mp_->archive.frame(kn);
            const Value sc = mp_->clients[size_t(mp_->localClient)].ent->obj->get("spectatorclient");
            const int follow = mpClientOfNumber(sc.isNumber() ? sc.asInt() : -1);
            for (size_t i = 0; f && i < f->clients.size() && i < mp_->clients.size(); ++i) {
                const ArchivedClient& ac = f->clients[i];
                if (int(i) == mp_->localClient || int(i) == follow || !ac.active || ac.team != lt) continue;
                const ArchivedEntity* ae = f->find(ac.entity);
                if (!ae || ae->sessionstate != "playing") continue;
                CompassMarker m;
                m.pos = ac.origin;
                m.yaw = ac.viewAngles[1];
                m.pingEndMs = compassPings_.endMs(ac.entity);
                int64_t& slot = compassChatPingEnd_[int(i)];
                slot = mpCompassPingRearm(slot, timeMs_, ac.pinged);
                m.chatPingEndMs = slot;
                out.push_back(m);
            }
            return out;
        }
        for (size_t i = 0; i < mp_->clients.size(); ++i) {
            const MpClient& cl = mp_->clients[i];
            if (int(i) == mp_->localClient || cl.state != MpClientState::Active || !cl.ent) continue;
            if (cl.ent->obj->get("sessionstate").toString() != "playing" || mpTeamOf(cl.ent) != lt) continue;
            CompassMarker m;
            m.pos = cl.ent->obj->get("origin").asVector();
            const Value ang = cl.ent->obj->get("angles");
            if (ang.isVector()) m.yaw = ang.asVector()[1];
            m.pingEndMs = compassPings_.endMs(cl.ent->number);
            // The quick-message ping (0x4db145..0x4db189): a teammate whose entity carries flag 0x400000 re-arms its slot's time
            // to now + 3000 once the slot's time has run out. On the server the flag is the client's pingEndMs; a network client
            // keeps the snapshot's flag there (World::mpSetRemotePlayers).
            int64_t& slot = compassChatPingEnd_[int(i)];
            slot = mpCompassPingRearm(slot, timeMs_, mpPingFlag(cl.pingEndMs, timeMs_));
            m.chatPingEndMs = slot;
            out.push_back(m);
        }
        return out;
    }
    if (!drawCompassFriendlies_) return out;
    for (const auto& e : entities_) {
        if (e->obj->removed || e->obj->kind != "actor" || !isAlive(*e)) continue;
        const Value team = e->obj->get("team");
        if (!team.isString() || team.asString() != "allies") continue;
        if (!e->obj->get("drawoncompass").truthy()) continue;
        const Value org = e->obj->get("origin"), ang = e->obj->get("angles");
        if (!org.isVector()) continue;
        CompassMarker m;
        m.pos = org.asVector();
        if (ang.isVector()) m.yaw = ang.asVector()[1];
        m.pingEndMs = compassPings_.endMs(e->number);
        out.push_back(m);
    }
    return out;
}

void World::compassPing(const Entity& actor, const Vec3& pos, int durationMs) {
    // 0x4c0e20: team = the actor's sentient team (0x1c6421c, copied from sentient +4 by the server pass 0x4db387).
    if (mp_ && actor.isPlayer) {
        // MP (0x4daed0): not the local client, not a spectator; an enemy when the local team is 0 or differs.
        const int cl = mpClientOf(actor);
        const int st = mpTeamOf(&actor), lt = mpLocalTeam();
        if (cl < 0 || cl == mp_->localClient || st == 3) return;
        compassPings_.ping(actor.number, lt == 0 || st != lt ? 1 : 2, pos[0], pos[1], timeMs_, durationMs);
        return;
    }
    const Value tv = actor.obj->get("team");
    const std::string t = tv.isString() ? tv.asString() : std::string();
    const int team = t == "axis" ? 1 : t == "allies" ? 2 : t == "neutral" ? 3 : 0;
    compassPings_.ping(actor.number, team, pos[0], pos[1], timeMs_, durationMs);
}

void World::debugSpawnItem(const std::string& weapon) {
    Entity& e = spawnEntity("weapon_" + weapon);
    e.obj->set("origin", player_->obj->get("origin"));
}

Entity& World::debugSpawnWeaponItem(const std::string& weapon, const Vec3& origin, const Vec3& angles) {
    Entity& e = spawnEntity("weapon_" + weapon);
    e.obj->set("origin", Value(origin));
    e.obj->set("angles", Value(angles));
    return e;
}

Entity* World::debugUseItem(Entity& item) {
    const size_t before = entities_.size();
    usePlayerEntity(item);
    return entities_.size() > before ? entities_.back().get() : nullptr;
}

Entity* World::debugUseWeaponItem(const std::string& weapon, int stock, int clip) {
    Entity& e = spawnEntity("weapon_" + weapon);
    e.obj->set("origin", player_->obj->get("origin"));
    if (stock != 0) e.obj->set("$ammoStock", Value(int32_t(stock)));
    if (clip != 0) e.obj->set("$ammoClip", Value(int32_t(clip)));
    const size_t before = entities_.size();
    usePlayerEntity(e);
    return entities_.size() > before ? entities_.back().get() : nullptr;
}

void World::debugSetClip(const std::string& w, int rounds) { inventory(*player_).clip[weaponField(w, "clipName")] = rounds; }

std::pair<int, int> World::debugAmmo(const std::string& w) {
    Inventory& inv = inventory(*player_);
    return {inv.ammo[weaponField(w, "ammoName")], inv.clip[weaponField(w, "clipName")]};
}

bool World::debugTriggerEntryPoint(Entity& e, Vec3& out) {
    const Value ov = e.obj->get("origin");
    const Vec3 o = ov.isVector() ? ov.asVector() : Vec3{0, 0, 0};
    Vec3 mn, mx;
    if (e.classname == "trigger_radius") {
        const float r = e.obj->get("radius").isNumber() ? e.obj->get("radius").asFloat() : 0.0f;
        const float h = e.obj->get("height").isNumber() ? e.obj->get("height").asFloat() : 0.0f;
        mn = {o[0] - r, o[1] - r, o[2]};
        mx = {o[0] + r, o[1] + r, o[2] + h};
    } else {
        const Value m = e.obj->get("model");
        if (!m.isString() || !submodelBounds(m.asString(), mn, mx)) return false;
        for (int c = 0; c < 3; ++c) { mn[c] += o[c]; mx[c] += o[c]; }
    }
    const float height = playerBoxHeight();
    const auto touches = [&](const Vec3& p) {
        return triggerContact(e, Vec3{p[0] - 15, p[1] - 15, p[2]}, Vec3{p[0] + 15, p[1] + 15, p[2] + height});
    };
    // Centre first, then a grid over the bounds (thin / L-shaped brushes), feet at the bottom of the bounds + a little.
    const float zs[3] = {mn[2] + 1.0f, (mn[2] + mx[2]) * 0.5f - height * 0.5f, mx[2] - height - 1.0f};
    for (int n = 1; n <= 8; n *= 2)
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j)
                for (const float z : zs) {
                    const Vec3 p{mn[0] + (mx[0] - mn[0]) * (i + 0.5f) / n, mn[1] + (mx[1] - mn[1]) * (j + 0.5f) / n, z};
                    if (touches(p)) { out = p; return true; }
                }
    return false;
}

Entity* World::debugUseTarget(const Vec3& eye, const Vec3& forward) {
    if (!player_) return nullptr;
    const auto list = scanUsables(eye, forward);
    return list.empty() ? nullptr : list.front().e;
}

bool World::debugTriggerTouches(Entity& e, const Vec3& feet) {
    const float height = playerBoxHeight();
    return triggerContact(e, Vec3{feet[0] - 15, feet[1] - 15, feet[2]}, Vec3{feet[0] + 15, feet[1] + 15, feet[2] + height});
}

void World::debugDamage(Entity& e, int amount) { damage(e, player_, amount, {0, 0, 1}, e.obj->get("origin").asVector(), "MOD_EXPLOSIVE"); }

void World::debugVehicleTouch(Entity& v, Entity& t) {
    if (!v.vehicle) return;
    const Vec3 to = t.obj->get("origin").asVector(), saved = v.obj->get("origin").asVector();
    v.obj->set("origin", Value(Vec3{to[0] - 100.0f, to[1], to[2]}));
    v.vehicle->velocity = {400, 0, 0};
    v.vehicle->forwardSpeed = 400;
    vehicleTouchDamage(v, t);
    v.vehicle->velocity = {0, 0, 0};
    v.vehicle->forwardSpeed = 0;
    v.obj->set("origin", Value(saved));
}

void World::debugVehicleRocket(Entity& v, Entity& t) {
    if (!v.vehicle || !v.vehicle->info || v.vehicle->info->turretWeapon.empty()) return;
    const Vec3 to = t.obj->get("origin").asVector();
    const Vec3 start{to[0] - 300.0f, to[1], to[2] + 40.0f};
    spawnRocket(v, v.vehicle->info->turretWeapon, start, {1, 0, 0});
}

std::vector<World::CompassMarker> World::compassVehicles() const {
    std::vector<CompassMarker> out;
    for (const auto& e : entities_) {
        if (e->obj->removed || !e->vehicle || !e->vehicle->onCompass) continue;
        const Value org = e->obj->get("origin"), ang = e->obj->get("angles");
        if (!org.isVector()) continue;
        CompassMarker m;
        m.pos = org.asVector();
        if (ang.isVector()) m.yaw = ang.asVector()[1];
        out.push_back(m);
    }
    return out;
}

// 0x535070: a trace (0x534fd0 → G_Trace, mask 0x2280e801, skipping the player) 15000 units along the view from the
// eye. An actor hit (contents 0x4000) of the player's enemy team within the weapon's enemyCrosshairRange (+0x260;
// the turret's weapon on a turret) sets 0x200000; any other actor within g_friendlyfireDist (128, 0x1c13f30) sets
// 0x100000. The two distances are the dvars g_friendlyNameDist (0x1c1489c, registered 0x4d8a30: default 15000, range 0..15000) and
// g_friendlyfireDist (0x1c13f30, 0x4d8a50: default 128, range 0..15000), read live (dvar +8) at 0x5352e3 / 0x53531d / 0x535455.
// ps+0x8678 is cleared at the start (0x53508c) and kept as crosshairTarget_ (entity number, -1 = none), read by the islookingat
// builtin (0x5399b0). Writers ported: trigger_lookat (0x535210), vehicle (0x535455), actor enemy / friendly-name (0x5353b9 / 0x535317).
// The writer at 0x53554f and the non-actor named entities (+0x1b4) are the generic branch below. TODO(spec): [stays: not read] the dvar out-of-range handling,
// other non-actor hits without a name (turrets), the trace surface-flag 0x10 exception (0x53525d, actors only).
void World::updateCrosshairTarget() {
    crosshairFlags_ = 0;
    crosshairTarget_ = -1; // 0x53508c
    crosshairName_.clear();
    crosshairWeaponLine_.clear();
    if (!player_ || !isAlive(*player_)) return;
    const Vec3 eye = playerEye(), f = viewForward(playerCmd_.viewAngles);
    int loc = 0;
    const Vec3 end{eye[0] + f[0] * 15000.0f, eye[1] + f[1] * 15000.0f, eye[2] + f[2] * 15000.0f};
    TraceResult tr = locationalTrace(eye, end, 0x2280e801u, player_, nullptr, loc);
    // A first hit whose classname is trigger_lookat (0x535201, string 0x5883f4) is touched by the player (0x528cb0 queues
    // {hit, player}; the frame flush 0x4daaa8..0x4dabe9 skips stale serials and entities already touched this frame, then
    // notifies the hit entity "trigger" (0x58a278) with the player as activator, 0x4dab7c..0x4daba6): every frame while
    // looked at, no one-shot, no spawnflags or distance test beyond the 15000-unit trace. The trace is then repeated with
    // mask 0x280e801 (without 0x20000000) for the actor logic below. TODO(spec): [stays: not read] the notify is deferred to the flush
    // here immediate; ps+0x8678 (= the hit entity) is not kept.
    if (Entity* lk = tr.entity >= 0 ? entityByNumber(tr.entity) : nullptr; lk && lk->classname == "trigger_lookat") {
        crosshairTarget_ = lk->number; // 0x535210: ps+0x8678 = the trigger_lookat hit
        if (!lk->obj->removed) {
            ++stats.lookatTouches;
            vm_.notify(lk->obj, "trigger", {Value(player_->obj)});
        }
        tr = locationalTrace(eye, end, 0x280e801u, player_, nullptr, loc);
    }
    Entity* hit = tr.entity >= 0 ? entityByNumber(tr.entity) : nullptr;
    if (std::getenv("IW2_CROSSHAIR_DEBUG")) std::fprintf(stderr, "crosshair eye %g %g %g yaw %g ent %d\n", eye[0], eye[1], eye[2], playerCmd_.viewAngles[1], tr.entity);
    // A vehicle (entity type 0xc, 0x5353ce): inside g_friendlyNameDist (15000) it becomes the name target (0x535455) and the
    // HUD lines are its look-at strings (+0x194 / +0x196, 0x534b61): nothing when it has none. The enemy crosshair flag
    // 0x200000 (0x535471..0x5354cb): the player is in a vehicle (pm_flags 0x20000), the distance is inside the current
    // weapon's enemyCrosshairRange (weapon def +0x260) and the vehicle's team (+0x178, setvehicleteam) is the player's enemy
    // team (0x4e7010).
    if (hit && hit->vehicle && hit->classname == "script_vehicle") {
        const Value org = hit->obj->get("origin");
        if (org.isVector()) {
            const Vec3 o = org.asVector();
            const float dx = o[0] - eye[0], dy = o[1] - eye[1], dz = o[2] - eye[2];
            const float d2 = dx * dx + dy * dy + dz * dz;
            const float vNameDist = cvarFloat("g_friendlyNameDist", 15000.0f);
            if (d2 < vNameDist * vNameDist && crosshairTarget_ < 0) crosshairTarget_ = hit->number; // 0x535455
            if (d2 < vNameDist * vNameDist && !hit->vehicle->lookAtText.empty()) {
                crosshairName_ = hit->vehicle->lookAtText;
                crosshairWeaponLine_ = hit->vehicle->lookAtText2;
            }
            if (pmFlags_ & 0x20000) {
                const std::string wn = playerOnTurret() ? playerTurretWeapon() : lowerStr(player_->obj->get("$weapon").toString());
                const std::string ts = player_->obj->get("team").isString() ? player_->obj->get("team").asString() : std::string();
                const int pt = ts == "axis" ? 1 : 2;
                const float range = weaponFloat(wn, "enemyCrosshairRange");
                if (d2 < range * range && hit->vehicle->team == (pt == 1 ? 2 : 1)) crosshairFlags_ |= 0x200000u;
            }
        }
        return;
    }
    // Any other entity (0x5354d6): only when setlookattext gave it a name (+0x1b4), and only while nothing is the target yet. Inside
    // g_friendlyNameDist it becomes the target (0x53554f) and its name / sub line the HUD lines (0x534c03); a script_model (entity type 5,
    // as makefakeai requires) inside g_friendlyfireDist also sets the friendly flag 0x100000 (0x535555..0x535581).
    if (hit && !hit->isActor && !hit->vehicle && crosshairTarget_ < 0) {
        const Value ln = hit->obj->get("$lookatname"), org = hit->obj->get("origin");
        if (ln.isString() && !ln.asString().empty() && org.isVector()) {
            const Vec3 dv = sub(org.asVector(), eye);
            const float d2 = dot(dv, dv); // 0x412cf0
            const float nameDist = cvarFloat("g_friendlyNameDist", 15000.0f), fireDist = cvarFloat("g_friendlyfireDist", 128.0f);
            if (nameDist * nameDist > d2) {
                crosshairTarget_ = hit->number;
                crosshairName_ = ln.asString();
                const Value sub2 = hit->obj->get("$lookatsub");
                if (sub2.isString()) crosshairWeaponLine_ = sub2.asString();
            }
            if (hit->classname == "script_model" && fireDist * fireDist > d2) crosshairFlags_ |= 0x100000u;
        }
        return;
    }
    if (!hit || !hit->isActor || !isAlive(*hit)) return;
    const Vec3 d = sub(hit->obj->get("origin").asVector(), eye);
    const float dist2 = dot(d, d);
    const std::string w = playerOnTurret() ? playerTurretWeapon() : lowerStr(player_->obj->get("$weapon").toString());
    const auto team = [](const Value& v) {
        const std::string s = v.isString() ? v.asString() : std::string();
        return s == "axis" ? 1 : s == "allies" ? 2 : s == "neutral" ? 3 : 0;
    };
    const int pt = team(player_->obj->get("team")) ? team(player_->obj->get("team")) : 2;
    const int enemy = pt == 1 ? 2 : pt == 2 ? 1 : 0; // 0x4e7010
    bool target = false; // ps+0x8678 is set when still empty (every branch of 0x535070 sets it only once per frame)
    if (team(hit->obj->get("team")) == enemy) {
        const float range = weaponFloat(w, "enemyCrosshairRange");
        if (dist2 < range * range) {
            crosshairFlags_ |= 0x200000u;
            target = true; // 0x535386..0x5353b9
        }
    } else {
        const float nameDist = cvarFloat("g_friendlyNameDist", 15000.0f), fireDist = cvarFloat("g_friendlyfireDist", 128.0f); // 0x5352e3 / 0x53531d
        if (dist2 < nameDist * nameDist) target = true;
        if (dist2 < fireDist * fireDist) {
            crosshairFlags_ |= 0x100000u;
            // 0x535366: unless the actor keeps the player contents bit in its mask (+0x28c & 0x2000000, pushplayer(0), the default)
            // and dontavoidplayer (+0x734) is 0, the 0x8000000 flag is set too.
            const Value dap = hit->obj->get("dontavoidplayer");
            if (!hit->ai.noPush || (dap.isNumber() && dap.asInt() != 0)) crosshairFlags_ |= 0x8000000u;
        }
    }
    // 0x534aa0: configstring 0xb = "\x15" + the actor's name (+0xd0, script `.name`), 0xc = the display name of its weapon
    // (+0xd2, `.weapon`; weapon def +8). Nothing for an unnamed actor.
    if (std::getenv("IW2_CROSSHAIR_DEBUG")) std::fprintf(stderr, "crosshair hit %s target %d name '%s'\n", hit->classname.c_str(), int(target), hit->obj->get("name").isString() ? hit->obj->get("name").asString().c_str() : "?");
    if (target && crosshairTarget_ < 0) crosshairTarget_ = hit->number;
    if (target) {
        const Value n = hit->obj->get("name");
        if (n.isString() && !n.asString().empty()) {
            crosshairName_ = n.asString();
            const Value wv = hit->obj->get("weapon");
            if (wv.isString() && !wv.asString().empty() && wv.asString() != "none")
                crosshairWeaponLine_ = weaponField(lowerStr(wv.asString()), "displayName");
        }
    }
}

} // namespace iw2::game

namespace iw2::game {

void World::mpSetRemoteWeapon(const std::string& weapon) { remoteWeapon_ = lowerStr(weapon); }

void World::mpSetRemoteUseHint(int hint, const std::string& text, const std::string& weapon) {
    if (!mpRemote_) return;
    remoteUseHint_ = {};
    remoteHintPickupPrompt_ = false;
    if (hint <= 0) return;
    remoteUseHint_.text = text;
    if (hint > 4 && !weapon.empty()) {
        // A weapon hint: the weapon's icon; without a hint string a weapon item's pickup prompt (cgame 0x4a99b0), which
        // findPlayerUseEntity chooses on each tick from the inventory of that moment (not for a turret weapon).
        remoteUseHint_.weapon = lowerStr(weapon);
        remoteHintPickupPrompt_ = text.empty() && this->weapon(remoteUseHint_.weapon) &&
                                  lowerStr(weaponField(remoteUseHint_.weapon, "weaponClass")) != "turret";
        return;
    }
    remoteUseHint_.hint = hint;
}

} // namespace iw2::game
