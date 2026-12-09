// Skeletons/tags, damage, perception and shooting (docs/spec/combat.md). Most rules here are inferred placeholders
// until the corresponding engine code is analyzed; each is marked in the spec.

#include "game/dobjpose.h"
#include "game/world.h"
#include "game/axis.h"
#include "game/bulletdamage.h"
#include "game/damagerules.h"
#include "game/itempickup.h"
#include "game/playerlean.h"
#include "game/playerevents.h"
#include "game/vehicles.h"
#include "game/triggerdamage.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <random>
#include <utility>

namespace iw2::game {

using namespace script;

namespace {

std::string lowerStr(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

Vec3 add(const Vec3& a, const Vec3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec3 sub(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec3 scale(const Vec3& a, float s) { return {a[0] * s, a[1] * s, a[2] * s}; }
float dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
float len(const Vec3& a) { return std::sqrt(dot(a, a)); }

} // namespace

// FUN_004152b0 (map load): every misc_model entity whose model path starts "xmodel/" becomes a static model with its origin,
// angles (default 0), modelscale (one value) or modelscale_vec (x y z; default 1). FUN_004151f0 skips a model that does not load;
// a model without collision surfaces is never hit (its contents word is 0). The axes are the entity axes of the renderer.
void World::loadStaticModels() {
    std::vector<StaticModel> list;
    auto vec3 = [](const std::string& v, float def) {
        Vec r{def, def, def};
        std::sscanf(v.c_str(), "%f %f %f", &r[0], &r[1], &r[2]);
        return r;
    };
    for (const auto& be : bsp_->entities()) {
        const std::string* cls = be.get("classname");
        const std::string* model = be.get("model");
        if (!cls || !model || lowerStr(*cls) != "misc_model" || model->size() < 7) continue;
        if (lowerStr(model->substr(0, 6)) != "xmodel" || ((*model)[6] != '/' && (*model)[6] != '\\')) continue;
        StaticModel m;
        Vec angles{0, 0, 0};
        if (auto o = be.get("origin")) m.origin = vec3(*o, 0);
        if (auto a = be.get("angles")) angles = vec3(*a, 0);
        if (auto sv = be.get("modelscale_vec")) m.scale = vec3(*sv, 1);
        else if (auto sc = be.get("modelscale")) m.scale = {float(std::atof(sc->c_str())), float(std::atof(sc->c_str())), float(std::atof(sc->c_str()))};
        if (m.scale[0] == 0 || m.scale[1] == 0 || m.scale[2] == 0) continue;
        const std::string name = *model;
        const assets::XModelParts* parts = skeleton(name);
        auto cit = collSurfs_.find(name);
        if (!parts || cit == collSurfs_.end() || cit->second.empty()) continue;
        const float d2r = float(M_PI) / 180;
        const float sp = std::sin(angles[0] * d2r), cp = std::cos(angles[0] * d2r);
        const float sy = std::sin(angles[1] * d2r), cy = std::cos(angles[1] * d2r);
        const float sr = std::sin(angles[2] * d2r), cr = std::cos(angles[2] * d2r);
        m.axes[0] = {cp * cy, cp * sy, -sp};
        m.axes[1] = {sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp};
        m.axes[2] = {cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp};
        const assets::XPose pose = assets::bindPose(*parts);
        m.model.parts = parts;
        m.model.collSurfs = &cit->second;
        m.model.position = pose.position;
        m.model.rotation = pose.rotation;
        // World bounds: the corners of every surface's bounds in the bone's bind pose (FUN_0047db20), scaled and rotated.
        m.mins = {1e30f, 1e30f, 1e30f};
        m.maxs = {-1e30f, -1e30f, -1e30f};
        for (const assets::XCollSurf& cs : cit->second) {
            if (cs.bone < 0 || size_t(cs.bone) >= pose.position.size()) continue;
            for (int c = 0; c < 8; ++c) {
                const std::array<float, 3> p{(c & 1) ? cs.mins[0] : cs.maxs[0], (c & 2) ? cs.mins[1] : cs.maxs[1],
                                             (c & 4) ? cs.mins[2] : cs.maxs[2]};
                const auto r = assets::rotate(pose.rotation[size_t(cs.bone)], p);
                for (size_t i = 0; i < 3; ++i) {
                    float w = m.origin[i];
                    for (size_t k = 0; k < 3; ++k) w += m.axes[k][i] * (r[k] + pose.position[size_t(cs.bone)][k]) * m.scale[k];
                    m.mins[i] = std::min(m.mins[i], w - 1.0f);
                    m.maxs[i] = std::max(m.maxs[i], w + 1.0f);
                }
            }
        }
        if (m.mins[0] > m.maxs[0]) continue;
        list.push_back(std::move(m));
    }
    collision_->setStaticModels(std::move(list));
}

const assets::XModelParts* World::skeleton(const std::string& model) {
    auto it = skeletons_.find(model);
    if (it == skeletons_.end()) {
        std::optional<assets::XModelParts> parts;
        try {
            if (auto md = vfs_.read(model)) {
                auto xm = assets::parseXModel(*md);
                boneBoxes_[model] = std::move(xm.boneBoxes);
                collSurfs_[model] = std::move(xm.collSurfs);
                modelBounds_[model] = {xm.mins, xm.maxs};
                if (auto pd = vfs_.read("xmodelparts/" + xm.lods.at(0).name)) parts = assets::parseXModelParts(*pd);
            }
        } catch (const std::exception&) {
        }
        it = skeletons_.emplace(model, std::move(parts)).first;
    }
    return it->second ? &*it->second : nullptr;
}

// Body and attachments in entity space, as one skeleton (docs/spec/xmodel.md "Attached models"): an attached model's own bones
// take the animation tree's tracks like the body's (a head's jaw, lips and tag_eye).
std::vector<HitBoxModel> World::entityModels(Entity& e) {
    std::vector<HitBoxModel> models;
    const Value m = e.obj->get("model");
    if (!m.isString()) return models;
    // TODO(spec): [stays: the exe caches per bone (0x447d71) and the order of the frame's first bone queries differs here] the
    // skeleton cache 0x447d30 (DObj +0x8 against the counter 0x822440, which the server frame raises with the level time at
    // 0x44a719..0x44a73a) keeps each calculated bone for the rest of the frame; here every query poses the model anew. A whole-
    // skeleton cache was tried and moved the fire rates by up to a factor of three (docs/spec/ai.md "Script sight builtins").
    const assets::XModelParts* body = skeleton(m.asString());
    if (!body) return models;
    // The per-handler bone controller of table 0x5a5750 runs on every server pose (0x4d7390): a turret's (0x51d740) and a vehicle's
    // (0x5127a0, docs/spec/vehicles.md "Tag queries") turn their bones on top of the animation tree or the bind pose.
    assets::XPose pose =
        e.vehicle ? assets::applyControls(*body, e.anim ? e.anim->pose(*body) : assets::bindPose(*body), vehicleBoneControls(*body, *e.vehicle))
        : e.anim ? (e.turret ? assets::applyControls(*body, e.anim->pose(*body), turretBoneControls(*body, e.turret->pitch, e.turret->yaw, e.turret->drop))
                             : e.anim->pose(*body))
        : e.turret ? assets::controlledPose(*body, turretBoneControls(*body, e.turret->pitch, e.turret->yaw, e.turret->drop))
                   : assets::bindPose(*body);
    pose = leanedPose(e, *body, pose);
    // One skeleton for the body and the attached models (docs/spec/xmodel.md "Attached models").
    DObjBoneMap local;
    std::unordered_map<std::string, int> bodyIndex;
    {
        const std::vector<std::string> keys = dobjBoneKeys(*body);
        dobjAddBones(local, keys, pose);
        for (size_t i = 0; i < keys.size(); ++i) bodyIndex.emplace(keys[i], int(i));
    }
    auto addModel = [&](const std::string& name, const assets::XModelParts* parts, int attachBone, const assets::XPose& p) {
        HitBoxModel hm;
        hm.parts = parts;
        auto bit = boneBoxes_.find(name);
        hm.boxes = bit == boneBoxes_.end() ? nullptr : &bit->second;
        auto cit = collSurfs_.find(name);
        hm.collSurfs = cit == collSurfs_.end() ? nullptr : &cit->second;
        hm.attachBone = attachBone;
        hm.position = p.position;
        hm.rotation = p.rotation;
        models.push_back(std::move(hm));
    };
    addModel(m.asString(), body, -1, pose);
    for (const auto& at : e.attachments) {
        const assets::XModelParts* ap = skeleton(at.model);
        if (!ap) continue;
        const std::vector<std::string> keys = dobjBoneKeys(*ap);
        // The tree's pose is needed only for a model with a bone of its own below a root (a head's face bones; a helmet's single
        // bone follows the head's).
        bool own = false;
        for (size_t i = 0; i < keys.size() && !own; ++i) own = !local.count(keys[i]);
        std::optional<assets::XPose> animated;
        if (own && e.anim) animated = e.anim->pose(*ap);
        const assets::XPose p = dobjAttachedPose(local, *ap, keys, at.tag, animated ? &*animated : nullptr);
        dobjAddBones(local, keys, p);
        int attachBone = -1;
        if (!at.tag.empty())
            if (auto bi = bodyIndex.find(lowerStr(at.tag)); bi != bodyIndex.end()) attachBone = bi->second;
        addModel(at.model, ap, attachBone, p);
    }
    return models;
}

// World-space bones of an entity's body and attachments (shared skeleton by bone name; tags place roots).
std::unordered_map<std::string, World::BoneXform> World::entityBones(Entity& e) {
    std::unordered_map<std::string, BoneXform> bones;
    const Value o = e.obj->get("origin"), a = e.obj->get("angles");
    if (!o.isVector()) return bones;
    const Vec3 origin = o.asVector();
    const assets::Quat er = anglesQuat(a.isVector() ? a.asVector() : Vec3{0, 0, 0}); // the full angles +0xe8 (0x4d6aec -> 0x421da0)
    for (const HitBoxModel& m : entityModels(e))
        for (size_t i = 0; i < m.parts->bones.size(); ++i)
            bones.emplace(lowerStr(m.parts->bones[i].name),
                          BoneXform{add(origin, assets::rotate(er, m.position[i])), assets::multiply(er, m.rotation[i])});
    return bones;
}

bool World::debugFaceSample(Entity& e, FaceSample& out) {
    out = FaceSample{};
    const Value m = e.obj->get("model");
    if (!m.isString()) return false;
    std::vector<std::string> names{m.asString()};
    for (const auto& at : e.attachments) names.push_back(at.model);
    const assets::XModelParts* parts = nullptr;
    int jaw = -1, lipTop = -1, lipBot = -1;
    for (const std::string& n : names) {
        const assets::XModelParts* p = skeleton(n);
        if (!p) continue;
        for (size_t i = 0; i < p->bones.size(); ++i)
            if (lowerStr(p->bones[i].name) == "j_jaw" && p->bones[i].parent >= 0) jaw = int(i);
        if (jaw < 0) continue;
        for (size_t i = 0; i < p->bones.size(); ++i) {
            if (lowerStr(p->bones[i].name) == "j_lip_top_le") lipTop = int(i);
            if (lowerStr(p->bones[i].name) == "j_lip_bot_le") lipBot = int(i);
        }
        parts = p, out.model = n;
        break;
    }
    if (!parts) return false;
    auto conj = [](const assets::Quat& q) { return assets::Quat{-q.x, -q.y, -q.z, q.w}; };
    auto dist = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
    };
    const assets::XPose pose = e.anim ? e.anim->pose(*parts) : assets::bindPose(*parts);
    out.jawTree = assets::multiply(conj(pose.rotation[size_t(parts->bones[size_t(jaw)].parent)]), pose.rotation[size_t(jaw)]);
    if (lipTop >= 0 && lipBot >= 0) out.mouthGap = dist(pose.position[size_t(lipTop)], pose.position[size_t(lipBot)]);
    for (size_t i = 0; i < parts->bones.size(); ++i) {
        if (lowerStr(parts->bones[i].name) != "tag_eye" || parts->bones[i].parent < 0) continue;
        const size_t pi = size_t(parts->bones[i].parent);
        const assets::Quat lr = assets::multiply(conj(pose.rotation[pi]), pose.rotation[i]);
        const auto lo = assets::rotate(conj(pose.rotation[pi]), {pose.position[i][0] - pose.position[pi][0], pose.position[i][1] - pose.position[pi][1], pose.position[i][2] - pose.position[pi][2]});
        const assets::Quat& br = parts->bones[i].localRotation;
        const float sign = lr.x * br.x + lr.y * br.y + lr.z * br.z + lr.w * br.w < 0 ? -1.0f : 1.0f;
        out.eyeRotDelta = std::max({std::abs(lr.x - sign * br.x), std::abs(lr.y - sign * br.y), std::abs(lr.z - sign * br.z), std::abs(lr.w - sign * br.w)});
        for (size_t k = 0; k < 3; ++k) out.eyePosDelta = std::max(out.eyePosDelta, std::abs(lo[k] - parts->bones[i].localOffset[k]));
    }
    const auto bones = entityBones(e);
    const auto bj = bones.find("j_jaw"), bh = bones.find(lowerStr(parts->bones[size_t(parts->bones[size_t(jaw)].parent)].name));
    if (bj != bones.end() && bh != bones.end()) out.jawServer = assets::multiply(conj(bh->second.rotation), bj->second.rotation);
    if (const auto bt = bones.find("j_lip_top_le"), bb = bones.find("j_lip_bot_le"); bt != bones.end() && bb != bones.end()) {
        const Vec3 a = bt->second.position, b = bb->second.position;
        out.mouthGapServer = dist({a[0], a[1], a[2]}, {b[0], b[1], b[2]});
    }
    if (!e.anim) return true;
    const AnimTree& tree = e.anim->tree();
    if (const int n = tree.find("scripted_talking"); n > 0) out.talk = e.anim->weight(n);
    if (const int n = tree.find("scripted_look_straight"); n > 0) out.lookStraight = e.anim->weight(n);
    for (size_t i = 1; i < tree.nodes().size(); ++i) {
        const AnimNode& node = tree.nodes()[i];
        if (!node.children.empty() || e.anim->weight(int(i)) == 0) continue;
        bool active = true;
        for (int p = node.parent; p > 0 && active; p = tree.nodes()[size_t(p)].parent) active = e.anim->weight(p) != 0;
        if (!active) continue;
        const assets::XAnim* a = animLib_.anim(node.name);
        if (!a) continue;
        bool moves = false;
        for (const auto& b : a->bones)
            if (lowerStr(b.name) == "j_jaw" && b.rot.keys.size() > 1) moves = true;
        if (!moves) continue;
        char buf[160];
        std::snprintf(buf, sizeof buf, "%s%s:%.3f:%.3f", out.nodes.empty() ? "" : " ", node.name.c_str(), double(e.anim->weight(int(i))), double(e.anim->time(int(i))));
        out.nodes += buf;
    }
    return true;
}

// 0x4eec20 / 0x4eee30: the tag's world frame of the server pose; the angles are AxisToAngles (0x424b70) of its full frame, so a rolled
// tag reports its roll.
bool World::scriptTagFrame(Entity& e, const std::string& tag, Vec3& origin, Vec3& angles) {
    const auto bones = entityBones(e);
    const auto it = bones.find(tag);
    if (it == bones.end()) return false;
    origin = it->second.position;
    Axis m;
    static const Vec3 units[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (size_t i = 0; i < 3; ++i) {
        const auto v = assets::rotate(it->second.rotation, units[i]);
        m[i] = Vec3{v[0], v[1], v[2]};
    }
    angles = axisAngles(m);
    return true;
}

assets::XPose World::leanedPose(const Entity& e, const assets::XModelParts& parts, const assets::XPose& pose) const {
    if (!e.isPlayer || e.leanf == 0.0f) return pose;
    if (e.obj->get("sessionstate").toString() != "playing") return pose; // the dead and the spectators have no controls
    // A gunner is posed by his turret: the turret bits of eFlags clear the controls (0x4fa8d3).
    if (const int c = mpClientOf(e); c >= 0 && (mpClientOnTurret(c) || mp_->clients[size_t(c)].animInput.remoteTurretMapIndex > 0)) return pose;
    return applyPlayerLean(parts, pose, e.leanf, LeanStance(std::clamp(e.leanStance, 0, 2)));
}

void World::leanShifts(Entity& e, Vec3& head, Vec3& chest) {
    head = chest = Vec3{0, 0, 0};
    if (!e.isPlayer || e.leanf == 0.0f) return;
    if (e.leanShiftMs == timeMs_) {
        head = e.leanHeadShift, chest = e.leanChestShift;
        return;
    }
    e.leanShiftMs = timeMs_;
    e.leanHeadShift = e.leanChestShift = Vec3{0, 0, 0};
    const Value m = e.obj->get("model");
    if (!m.isString()) return;
    const assets::XModelParts* body = skeleton(m.asString());
    if (!body) return;
    const assets::XPose upright = e.anim ? e.anim->pose(*body) : assets::bindPose(*body);
    const assets::XPose leaned = leanedPose(e, *body, upright);
    const Value a = e.obj->get("angles");
    const assets::Quat er = anglesQuat(a.isVector() ? a.asVector() : Vec3{0, 0, 0});
    auto shiftOf = [&](const char* name, Vec3& out) {
        for (size_t i = 0; i < body->bones.size(); ++i)
            if (lowerStr(body->bones[i].name) == name) {
                const Vec3 d = assets::rotate(er, {leaned.position[i][0] - upright.position[i][0], leaned.position[i][1] - upright.position[i][1],
                                                   leaned.position[i][2] - upright.position[i][2]});
                out = d;
                return;
            }
    };
    shiftOf("j_head", e.leanHeadShift);
    shiftOf("j_spine4", e.leanChestShift);
    head = e.leanHeadShift, chest = e.leanChestShift;
}

Vec3 World::eyePosition(Entity& e) {
    // The player's eye is 0x4e8b70: ps origin + ps view height (+0xd4, the crouch/prone height from pmove) moved by
    // the lean (0x440380), or the turret's tag_player while on one. The player has no anim_pose, so the pose table
    // below would always give a standing eye and a crouched or prone player could never hide behind low cover.
    if (player_ && &e == player_ && e.obj->get("origin").isVector()) return playerEye();
    const Vec3 o = e.obj->get("origin").isVector() ? e.obj->get("origin").asVector() : Vec3{0, 0, 0};
    // Cheap approximation by pose (posing the skeleton for every sight check is too slow for 200+ AI).
    const Value pose = e.obj->get("anim_pose");
    const std::string p = pose.isString() ? pose.asString() : "stand";
    Vec3 eye = add(o, {0, 0, p == "prone" ? 12.0f : p == "crouch" ? 40.0f : 60.0f});
    if (e.isPlayer && e.leanf != 0.0f) { // a leaning client's head sticks out to the side (docs/spec/mp-players.md "Lean and torso controls")
        Vec3 head, chest;
        leanShifts(e, head, chest);
        eye = add(eye, head);
    }
    return eye;
}

// Fire-rate monitor (debug): an AI shot is any bullet or rocket whose shooter is not the player and not the world; a turret or vehicle
// counts for its gunner (the attacker: team and silent-shooter credit), else its own team field.
void World::noteAiShot(const Entity& shooter, const Entity* attacker) {
    if (!fireMon.enabled || shooter.isPlayer || (attacker && attacker->isPlayer)) return;
    const Entity* who = attacker && attacker->isActor ? attacker : &shooter;
    if (who->vehicle && player_ && player_->usingVehicle == who->number) return; // the player's own vehicle
    // An unmanned gun has no team of its own: a vehicle carries the spawner's script_team (maps/_vehicle.gsc:1364), a gun mounted on
    // one takes its parent's (followed up the links).
    std::string team;
    for (const Entity* e = who; e && team.empty();) {
        for (const char* k : {"team", "script_team"})
            if (const Value v = e->obj->get(k); team.empty() && v.isString() && !v.asString().empty()) team = v.asString();
        const auto l = links_.find(e->number);
        e = l != links_.end() ? entityByNumber(l->second.parent) : nullptr;
    }
    if (team.empty()) team = "undefined";
    // The shot counts for the actor behind it (a turret's gunner), so a gunner firing its turret is no silent shooter.
    fireMon.shot(who->number, team);
}

void World::sampleFireMonitor() {
    if (!fireMon.enabled) return;
    fireMon.tick(0.05);
    for (const auto& up : entities_) {
        Entity& e = *up;
        if (!e.isActor) continue;
        if (!isAlive(e)) {
            fireMon.closeActor(e.number);
            continue;
        }
        FireMonitor::Sample s;
        s.number = e.number;
        s.classname = e.classname;
        s.team = e.obj->get("team").toString();
        s.pos = e.obj->get("origin").isVector() ? e.obj->get("origin").asVector() : Vec3{0, 0, 0};
        Entity* en = entityOf(e.obj->get("enemy"));
        // An actor held in the scripted state (riders, scenes: the state's animscript only waits for killanimscript) cannot fire, so its
        // time with an enemy is no combat time and it is no silent shooter.
        const bool scripted = std::find(e.ai.stack.begin(), e.ai.stack.begin() + e.ai.depth + 1, int(AiScripted)) != e.ai.stack.begin() + e.ai.depth + 1;
        s.hasEnemy = !scripted && en && isAlive(*en);
        // Visible = the actor's own sight record of its enemy says so (what the cansee built-in and so the animscripts read:
        // field of view, sight distance, sight traces), read without making a new check so the monitor does not change the run.
        // A plain eye-to-eye trace is not used: it also counts enemies the AI does not see (behind its back, out of sight range).
        // The record counts as long as cansee without a time argument would use it (0x54ce10 with the default 250 ms,
        // 0x53da00; the shipped animscripts call it so). An older one counts as not visible: cansee would check anew,
        // which the monitor does not do, so it can undercount sight but never invents it.
        if (s.hasEnemy)
            if (auto it = e.sentientInfo.find(en->obj.get()); it != e.sentientInfo.end())
                s.enemyVisible = it->second.lastCheckMs != 0 && it->second.lastCheckMs + kCanSeeDefaultMs >= timeMs_ && it->second.visible;
        if (e.anim) s.fireAnimStarts = e.anim->fireAnimStarts;
        // Context for the report: a held suppression line (what issuppressed reads) and the running animscript.
        s.suppressed = isSuppressed(e);
        s.toldSuppressed = e.lastSuppressedAnswer == 1;
        s.scriptState = e.scriptState;
        s.animScript = e.animScript;
        fireMon.sample(s, 0.05);
        // IW2_FIRE_TRACE=n,m,...: once per second, what a listed actor does (debug; reads only).
        static const char* traceList = std::getenv("IW2_FIRE_TRACE");
        if (traceList && timeMs_ % 1000 == 0 && (std::string(",") + traceList + ",").find("," + std::to_string(e.number) + ",") != std::string::npos) {
            const Vec3 eo = en && en->obj->get("origin").isVector() ? en->obj->get("origin").asVector() : Vec3{0, 0, 0};
            std::fprintf(stderr, "[firetrace %lld] #%d at %.0f,%.0f,%.0f script %s pose %s enemy %d at %.0f,%.0f,%.0f visible %d suppressed %d told %d clip %s weapon %s state %d scriptstate %s\n",
                         (long long)timeMs_, e.number, s.pos[0], s.pos[1], s.pos[2], e.animScript.c_str(), e.obj->get("anim_pose").toString().c_str(),
                         en ? en->number : -1, eo[0], eo[1], eo[2], int(s.enemyVisible), int(s.suppressed), e.lastSuppressedAnswer,
                         e.obj->get("bulletsinclip").toString().c_str(), e.obj->get("weapon").toString().c_str(), int(e.ai.stack[size_t(e.ai.depth)]),
                         e.scriptState.c_str());
            for (const std::string& t : vm_.describeThreadsOf(e.obj, true)) std::fprintf(stderr, "    %s\n", t.c_str());
            if (const char* fields = std::getenv("IW2_FIRE_TRACE_FIELDS")) { // comma-separated script fields of the actor
                std::string list = fields;
                for (size_t p = 0; p <= list.size();) {
                    const size_t q = std::min(list.find(',', p), list.size());
                    const std::string name = list.substr(p, q - p);
                    const Value v = e.obj->get(name);
                    Entity* ve = entityOf(v);
                    std::fprintf(stderr, "    field %s = %s%s\n", name.c_str(), v.toString().c_str(),
                                 ve ? (" (entity " + std::to_string(ve->number) + (ve->obj->removed ? " removed" : "") + " " + ve->classname + ")").c_str() : "");
                    p = q + 1;
                }
            }
            if (e.anim && std::getenv("IW2_FIRE_TRACE_ANIM")) {
                std::fprintf(stderr, "    model %s anims %s\n", e.obj->get("model").toString().c_str(), e.anim->debugString().c_str());
                for (const Attachment& at : e.attachments) std::fprintf(stderr, "    attach %s at %s\n", at.model.c_str(), at.tag.c_str());
                const auto bones = entityBones(e);
                for (const char* t : {"tag_weapon_right", "tag_flash", "tag_eye", "j_mainroot", "j_wrist_ri"})
                    if (auto it = bones.find(t); it != bones.end())
                        std::fprintf(stderr, "    bone %s %.1f %.1f %.1f (origin-relative z %.1f)\n", t, it->second.position[0], it->second.position[1],
                                     it->second.position[2], it->second.position[2] - s.pos[2]);
            }
        }
    }
}

bool World::canSee(Entity& from, Entity& to) {
    const Vec3 a = eyePosition(from), b = eyePosition(to);
    const TraceResult tr = collision_->trace(a, b, {0, 0, 0}, {0, 0, 0}, Contents::Solid);
    return tr.fraction >= 0.999f;
}

bool World::isAlive(const Entity& e) const {
    const Value h = e.obj->get("health");
    return !e.obj->removed && !e.isSpawner && h.isNumber() && h.asInt() > 0 && (e.isActor || e.isPlayer);
}

// G_Damage (0x528050) acts only on entities that take damage (ent+0x111): living actors and the player here, and
// script_brushmodel / script_model / script_origin entities after setcandamage(true) (0x533eb0).
bool World::takesDamage(const Entity& e) const {
    if (e.isActor || e.isPlayer) return isAlive(e);
    return !e.obj->removed && !e.isSpawner && e.obj->get("$takedamage").truthy();
}

// Applies damage; notifies "damage" (amount, attacker, direction, point, type) and handles death.
// G_Damage (0x5280b8, 0x5280c9) replaces a null inflictor / attacker by the world entity 0x1c13b08 (g_entities[2046]);
// the script callbacks receive that entity (radiusdamage and dodamage pass none), so reading attacker.origin works.
// TODO(spec): [stays: its spawn was not read; shipped scripts read fields such as classname and team on an attacker] the world entity's other fields (zero here, origin 0,0,0).
Value World::attackerValue(Entity* attacker) {
    if (attacker) return Value(attacker->obj);
    if (!worldEntityObj_) {
        worldEntityObj_ = vm_.newObject("worldspawn");
        worldEntityObj_->set("origin", Value(Vec3{0, 0, 0}));
        worldEntityObj_->set("angles", Value(Vec3{0, 0, 0}));
    }
    return Value(worldEntityObj_);
}

// Hit-location damage multiplier (0x528100..0x528143). The attacker's weapon table (weapon +0x5b0 + 4·location, the keys
// locNone, locHelmet, ... of the weapon file) applies when the weapon is a bullet weapon (weaponType +0x78 == 0);
// otherwise, and with no weapon, the default table loaded from info/ai_lochit_dmgtable (0x527b30..0x527ba1:
// "LOCDMGTABLE\name\value\..." for the 19 locations, initialised to 1.0 at 0x527a08). A key a weapon file leaves out
// is taken as 1.0 (TODO(spec): [stays: the parser's default is not found; the 12 turret files omit the keys] the descriptor default).
float World::hitLocationMultiplier(const Entity* attacker, const std::string& location, const Entity* inflictor) {
    static const char* const kLocKeys[19] = {"none", "helmet", "head", "neck", "torso_upper", "torso_lower", "right_arm_upper",
                                             "left_arm_upper", "right_arm_lower", "left_arm_lower", "right_hand", "left_hand",
                                             "right_leg_upper", "left_leg_upper", "right_leg_lower", "left_leg_lower",
                                             "right_foot", "left_foot", "gun"};
    int idx = 0;
    for (int i = 0; i < 19; ++i)
        if (location == kLocKeys[i]) idx = i;
    if (attacker) {
        // Multiplayer (0x8101bc9, 0x8101ae2): the weapon is the inflictor's, else the attacker's (a grenade's, a turret's).
        const std::string w = lowerStr(mp_ ? damageWeapon(inflictor, attacker) : attacker->obj->get("$weapon").toString());
        const auto* def = w.empty() || w == "none" ? nullptr : weapon(w);
        if (def) {
            auto type = def->find("weapontype");
            if (type == def->end() || type->second.empty() || lowerStr(type->second) == "bullet") {
                // Deliberate deviation (docs/spec/weapons.md), single player only: a helmet does not stop rifle ammunition, the head
                // value applies. The MP server reads the weapon's table as it is (docs/spec/mp-pmove.md "Bullets").
                const auto rifleRound = def->find("riflebullet");
                const auto cls = def->find("weaponclass");
                const bool piercesHelmet = !mp_ && rifleRound != def->end() && std::atoi(rifleRound->second.c_str()) != 0 && cls != def->end() && lowerStr(cls->second) == "rifle";
                if (idx == 1 && piercesHelmet) idx = 2;
                std::string key = "loc";
                for (const char c : std::string(kLocKeys[idx]))
                    if (c != '_') key += c;
                auto it = def->find(key);
                return it != def->end() ? float(std::atof(it->second.c_str())) : 1.0f;
            }
        }
    }
    if (!locDmgTableLoaded_) {
        locDmgTableLoaded_ = true;
        locDmgTable_.assign(19, 1.0f);
        if (auto d = vfs_.read(mp_ ? "info/mp_lochit_dmgtable" : "info/ai_lochit_dmgtable")) {
            const std::string text(d->begin(), d->end());
            std::vector<std::string> tok;
            size_t p = 0;
            while (p <= text.size()) {
                const size_t q = text.find('\\', p);
                tok.push_back(text.substr(p, q == std::string::npos ? std::string::npos : q - p));
                if (q == std::string::npos) break;
                p = q + 1;
            }
            if (!tok.empty() && tok[0] == "LOCDMGTABLE")
                for (size_t i = 1; i + 1 < tok.size(); i += 2)
                    for (int k = 0; k < 19; ++k)
                        if (tok[i] == kLocKeys[k]) locDmgTable_[size_t(k)] = float(std::atof(tok[i + 1].c_str()));
        }
    }
    return locDmgTable_[size_t(idx)];
}

void World::damage(Entity& target, Entity* attacker, int amount, const Vec3& dir, const Vec3& point, const std::string& mod,
                   const std::string& location, int dflags, Entity* inflictor) {
    // A network client's world only shows the game: the server applies all damage (docs/spec/net.md section 11).
    if (mpRemote_) return;
    if (!takesDamage(target)) return;
    // 0x528050: an entity with vehicle info (ent+0x108) first asks the vehicle filter (0x5122f0) and leaves when it ignores
    // the means of death. The info is attached when a script_vehicle is initialised (0x50da80).
    if (target.vehicle && target.vehicle->info && vehicleIgnoresDamage(*target.vehicle->info, modNumber(mod), dflags)) return;
    // 0x5280a5 -> 0x512390: a client riding a vehicle other than artillery takes no damage. The word it tests is the type: vehicle
    // +0x170 indexes the 0x270-byte infos at 0x1c7fa80 (0x50d820), so 0x1c7fac0 is info +0x40; names at 0x5a91a8.
    if (target.isPlayer) {
        const Entity* ridden = target.usingVehicle >= 0 ? entityByNumber(target.usingVehicle) : nullptr;
        const bool riding = ridden && ridden->vehicle;
        if (riderIgnoresDamage(pmFlags_, riding, riding && ridden->vehicle->info ? ridden->vehicle->info->type : 0)) return;
    }
    // 0x528100..0x528143: for an actor (ent+0x100; a client has none) the damage is scaled by the hit-location multiplier
    // (attacker weapon table +0x5b0, else the default table 0x1c91328) and truncated; a result <= 0 leaves G_Damage (0x52857f)
    // before any state changes, so no "damage" notify and no pain (a radius-damage edge of 0 gave animscripts/pain.gsc:101 a
    // divide by zero in health / damageTaken). The multiplier tables: hitLocationMultiplier; the product is truncated (_ftol).
    if (target.isActor) {
        amount = int(float(amount) * hitLocationMultiplier(attacker, location));
        if (amount <= 0) return;
    }
    // 0x52814d / 0x52815b: a client in noclip (+0x8628) or ufo (+0x862c) leaves here, before the knockback. The cheat flags and the
    // knockback queue below belong to the host's own player; the other clients of a multiplayer game are not pushed here.
    if (&target == player_ && (noclip_ || ufo_)) return;
    // Knockback (0x528187..0x5282ac, docs/spec/weapons.md "Damage knockback"): it runs before the god check, so a god player is
    // still pushed. The player state belongs to the host, which applies the queued hit before its next move (applyKnockback).
    if (!mp_ && &target == player_ && isAlive(target) && !playerOnTurret() && (dir[0] != 0 || dir[1] != 0 || dir[2] != 0))
        playerKnockbacks_.push_back({amount, dir, attacker == &target && selfBlastMod(modNumber(mod))});
    // FL_GODMODE (entity flags +0x128 bit 1, toggled by the "god" cheat 0x4e9f90): G_Damage skips the damage (0x5282b3), on any entity.
    if (target.obj->get("$godmode").truthy()) return;
    amount = damageFloor(amount); // 0x5282c9
    // Entities without a client or actor (0x528050 with ent+0xfc and ent+0x100 zero): "damage" (0x1c7f058: amount,
    // attacker, direction, point, means of death; 0x527fd0), health (ent+0x13c) minus the
    // amount, kept above −1000 (0x528466); below 1 "death" (0x1c7f05c) with the attacker and the means-of-death name
    // (0x5a95ac). Script models (handler 0xd) and brush models (0xc) have no pain or die callback (0x5a5744 /
    // 0x5a5748), so they stay damageable. Spawn health: "health" is an int spawn key stored at ent+0x13c (field tables 0x16f518 / 0x170868), the
    // entity memory is zeroed otherwise, so the key or 0 is exact. The kill counter 0x82552c (0x5284b8) has no reader, so it is not modelled.
    // openiw2 hit marker: the player's shot (also through the vehicle he uses, e.g. a flak88, whose fire credits the vehicle)
    // on a living enemy actor, or on an enemy drone (a script_model with a team, maps/_drones.gsc).
    const bool byPlayer = attacker && (attacker->isPlayer || (attacker->vehicle && player_ && player_->usingVehicle == attacker->number));
    const std::string playerTeam = player_ ? player_->obj->get("team").toString() : std::string();
    if (!target.isActor && !target.isPlayer) {
        if (target.classname == "script_model") {
            // A drone (makefakeai) falls on its first "damage" (_vehicledroneai.gsc:55, _drones.gsc:882); later hits land on a body.
            const bool fakeAi = target.obj->get("$fakeai").truthy();
            const bool down = fakeAi && target.obj->get("$droneDown").truthy();
            if (hitMarkerTrigger(byPlayer, true, !down, playerTeam, target.obj->get("team").toString(), amount)) {
                hitMarkerMs_ = timeMs_;
                if (fakeAi) hitMarkerKillMs_ = timeMs_;
            }
            if (fakeAi && amount > 0) target.obj->set("$droneDown", Value(true));
        }
        const Value hv = target.obj->get("health");
        int health = (hv.isNumber() ? hv.asInt() : 0) - amount;
        if (health < -999) health = -999;
        target.obj->set("health", Value(int32_t(health)));
        vm_.notify(target.obj, "damage", {Value(int32_t(amount)), attackerValue(attacker), Value(dir), Value(point), Value(mod)});
        if (health < 1) vm_.notify(target.obj, "death", {attackerValue(attacker), Value(mod)});
        // The die callback of the vehicle handlers 9 / 10 (0x512f30): a lethal hit lets the owner out before anything else
        // (VEH_UnlinkPlayer 0x511780 — exit position, rider's using-vehicle word and pm_flags 0xe0000 cleared, vehicle owner
        // cleared). The player-vehicle death scripts kill the rider with dodamage after the "death" notify, which only lands
        // because this ran first (the rider filter 0x512390 would drop it otherwise); docs/spec/vehicles.md.
        if (health < 1 && target.vehicle && target.vehicle->owner >= 0)
            if (Entity* rider = entityByNumber(target.vehicle->owner)) unlinkPlayerFromVehicle(target, *rider);
        if (target.classname == "trigger_damage") triggerDamageHit(target, attacker, amount, mod); // entity type 8 pain / die
        return;
    }
    // Multiplayer: a client's damage goes to CodeCallback_PlayerDamage (0x8101b40 -> 0x81183b8, docs/spec/mp.md); the gametype
    // applies it with finishPlayerDamage. The amount is scaled by the location multiplier of the inflictor's weapon, truncated, and
    // a result of 0 or less does nothing (0x8101bc9..0x8101c02).
    if (mp_ && target.isPlayer) {
        Entity* inf = inflictor ? inflictor : attacker;
        const int scaled = int(float(amount) * hitLocationMultiplier(attacker ? attacker : inf, location, inf));
        if (scaled <= 0) return;
        mpPlayerDamage(target, inf, attacker, scaled, dflags, mod, damageWeapon(inf, attacker), point, dir, location);
        return;
    }
    // 0x5282e7 -> 0x4ff360: an actor held by the animscripted or negotiation state survives a lethal hit at 1 health. The
    // part not taken goes out as "damage_armor" (0x1c7f05a, same arguments as "damage"); +0xb4 asks the think for the
    // delayed death (0x4ff215, actorDelayedDeath). An actor already at 1 health takes nothing and leaves at 0x5283cc.
    // openiw2 hit marker: decided on the amount before the held-back part is taken off, so a lethal hit on a held actor still counts.
    const bool markerHit = hitMarkerTrigger(byPlayer, target.isActor, isAlive(target), playerTeam, target.obj->get("team").toString(), amount);
    if (target.isActor) {
        const auto held = [&](int st) {
            return std::find(target.ai.stack.begin(), target.ai.stack.begin() + target.ai.depth + 1, st) != target.ai.stack.begin() + target.ai.depth + 1;
        };
        const Value allow = target.obj->get("allowdeath");
        const int armor = actorDamageReduction(amount, target.obj->get("health").asInt(), allow.truthy(), held(AiScripted) || held(AiNegotiation));
        if (armor > 0) {
            target.ai.deathPending = true;
            if (markerHit) target.ai.deathPendingMarker = true;
            amount -= armor;
            vm_.notify(target.obj, "damage_armor", {Value(int32_t(armor)), attackerValue(attacker), Value(dir), Value(point), Value(mod)});
            if (amount == 0) return;
        }
    }
    // Debug: IW2_DMG_DEBUG=1 prints every damage credited to the player (friendly-fire mission fails).
    if (attacker && attacker->isPlayer && std::getenv("IW2_DMG_DEBUG"))
        print("DBG player damage " + std::to_string(amount) + " to " + target.classname + " (" + mod + ") at " + std::to_string(timeMs_));
    // G_Damage (0x52835c): a client accumulates the damage; with a direction the direction is kept, else the
    // target's origin and the world flag (P_DamageFeedback turns that into 255/255).
    if (target.isPlayer && std::getenv("IW2_PLAYER_DMG_LOG"))
        std::fprintf(stderr, "[pdmg %lld] %d from #%d %s (%s)\n", (long long)timeMs_, amount, attacker ? attacker->number : -1, attacker ? attacker->classname.c_str() : "-", mod.c_str());
    if (target.isPlayer) {
        damageBlood_ += amount;
        if (dir[0] != 0 || dir[1] != 0 || dir[2] != 0) {
            damageFrom_ = dir;
            damageFromWorld_ = false;
        } else {
            damageFrom_ = target.obj->get("origin").asVector();
            damageFromWorld_ = true;
        }
    }
    // G_Damage (0x5284d3): the target's sentient remembers its attacker (sentient +0x28); the AI events 5/6
    // reveal it to the actors around.
    if (attacker) target.lastAttacker = attacker;
    // openiw2 hit marker (src/game/hitmarker.h): the player's damage to a living enemy actor (markerHit, above).
    if (markerHit) hitMarkerMs_ = timeMs_;
    // FL_DEMI_GODMODE (flags & 2, toggled by the "demigod" cheat 0x4ea030): a hit that would take health to 0 or below is cut to health - 1
    // (0x5283d2..0x5283ec, after the blood accumulation; the "damage" notify carries the cut amount).
    if (target.obj->get("$demigod").truthy()) {
        const int h0 = target.obj->get("health").asInt();
        if (h0 - amount <= 0) amount = h0 - 1;
    }
    const int health = target.obj->get("health").asInt() - amount;
    target.obj->set("health", Value(int32_t(health)));
    target.obj->set("damagetaken", Value(int32_t(amount)));
    target.obj->set("damagedir", Value(dir));
    target.obj->set("damageyaw", Value(float(std::atan2(-dir[1], -dir[0]) * 180.0 / M_PI)));
    target.obj->set("damagelocation", Value(location));
    // damageweapon is the attacker entity's weapon (pain/die callbacks 0x4ff3b0 / 0x4ff530: entity state weapon
    // index → weapon name). Without an attacker G_Damage (0x528050) credits the world entity, whose weapon is index 0,
    // "none" (0x4dc210). A vehicle's entity weapon is its vehicle file's turretWeapon (set at spawn, 0x50d8a3;
    // index 0 "none" without one).
    if (attacker && attacker->vehicle) {
        const std::string tw = attacker->vehicle->info ? attacker->vehicle->info->turretWeapon : std::string();
        target.obj->set("damageweapon", Value(tw.empty() ? std::string("none") : lowerStr(tw)));
    } else {
        const Value w = attacker ? attacker->obj->get(attacker->isPlayer ? "$weapon" : "weapon") : Value();
        target.obj->set("damageweapon", w.isString() && !w.asString().empty() ? w : Value("none"));
    }
    vm_.notify(target.obj, "damage", {Value(int32_t(amount)), attackerValue(attacker), Value(dir), Value(point), Value(mod)});
    if (health > 0) {
        if (target.isActor) actorPain(target, attacker); // pain callback 0x4ff3b0
        return;
    }
    if (target.isActor) {
        ++stats.kills;
        // openiw2 kill marker: this hit killed the enemy (after any demigod cut), or it ends a death the player's hit left pending
        // (the delayed death of a held actor has no attacker): the marker shows again, red, at the moment of death.
        if (markerHit || target.ai.deathPendingMarker) hitMarkerMs_ = hitMarkerKillMs_ = timeMs_;
        target.ai.deathPendingMarker = false;
        // G_Damage notifies "death" (attacker, means-of-death name 0x5a95ac; 0x528474), then the die callback
        // (0x4ff530) sets the death state.
        stopSpeakerVoices(target.number); // OpenIW2 choice (sound.md "A death cuts the speaker's voice"); the death cry comes after
        vm_.notify(target.obj, "death", {attackerValue(attacker), Value(mod)});
        actorDie(target, attacker);
    } else if (target.isPlayer) {
        dropCookedGrenade(target); // OpenIW2 extension: a grenade cooked in the hand is dropped live
        stopSpeakerVoices(target.number); // OpenIW2 choice (sound.md "A death cuts the speaker's voice")
        vm_.notify(target.obj, "death", {attackerValue(attacker)});
        print("player killed at " + std::to_string(timeMs_) + " ms by " +
              (attacker ? attacker->classname + " " + attacker->obj->get("targetname").toString() : std::string("world")) + " (" + mod + ")");
        // player_die (0x527d80) sets the client's respawn time to level time + 1700 ms (0x527e85); the client think
        // opens the death screen once the level time passes it (0x4e7eb7, World::runDeathScreen).
        if (playerRespawnMs_ < 0) playerRespawnMs_ = timeMs_ + 1700;
        // player_die (0x527d80): TossClientItems (0x527bd0, unless the origin is in contents 0x80000000): the current
        // weapon (the next one while dropping, ps+0x85cc) is dropped as its weapon_ item (0x521f70) when owned, not
        // "none", with stock ammo of its ammoName (ps+0x118) and not on a turret. The entity's weapon becomes 0
        // (ent+2), so the client draws no view weapon. LookAtKiller (0x527cd0): the dead yaw ps+0x10c, truncated, faces the
        // attacker unless it is missing or the player itself, then the inflictor under the same rule, else the entity yaw; G_Damage has
        // replaced a missing one by the world entity at (0, 0, 0).
        // The sines and cosines of the view angles at the head of 0x527bd0 are computed and never read.
        Inventory& inv = inventory(target);
        const std::string w = lowerStr(target.obj->get("$weapon").toString());
        const Vec3 po = target.obj->get("origin").asVector();
        const bool noDrop = collision_->trace(po, po, {0, 0, 0}, {0, 0, 0}, 0x80000000u).startSolid; // 0x44c840
        if (!noDrop && !w.empty() && w != "none" && inv.owned.count(w) && inv.ammo[weaponField(w, "ammoName")] != 0 && !playerOnTurret()) {
            Entity& item = spawnEntity("weapon_" + w);
            item.obj->set("origin", target.obj->get("origin"));
            item.obj->set("angles", target.obj->get("angles"));
            const std::string wm = weaponField(w, "worldModel");
            if (!wm.empty()) item.obj->set("model", Value(wm));
            launchItem(item, target); // 0x527bd0 → 0x521f70
        }
        playerDeadWeaponless_ = true;
        Vec3 killerAt{0, 0, 0};
        bool noKiller = false; // attacker and inflictor are both the player itself: the entity's own yaw
        if (!attacker) killerAt = {0, 0, 0};
        else if (attacker != &target) killerAt = attacker->obj->get("origin").asVector();
        else if (!inflictor) killerAt = {0, 0, 0};
        else if (inflictor != &target) killerAt = inflictor->obj->get("origin").asVector();
        else noKiller = true;
        playerDeadYaw_ = lookAtKillerYaw(target.obj->get("origin").asVector(), killerAt, noKiller, target.obj->get("angles").asVector()[1]);
    }
}

// G_LocationalTrace: G_Trace over the world and the entity clips, except that with a priority map the entities
// with hit boxes (actors, ent+0xa2 & 2) are traced against their bones (0x44b840 → FUN_00473d20) after a pre-test
// against origin + (−64, −64, −32)…(64, 64, 72). Start and end go into the entity's space (yaw, as entityBones).
TraceResult World::locationalTrace(const Vec3& start, const Vec3& end, uint32_t mask, const Entity* pass, const uint8_t* priority,
                                   int& location) {
    location = 0;
    const int passNum = pass ? pass->number : -1;
    TraceResult tr = collision_->trace(start, end, {0, 0, 0}, {0, 0, 0}, mask, passNum, priority != nullptr, true);
    if (tr.fraction == 0) return tr;
    const int passOwnerNum = collision_->ownerOf(passNum);
    // Script models (ent+0xa2 & 4, set at spawn 0x533480; contents 0x2080, 0 after notsolid 0x534050) are traced
    // against their xmodel collision surfaces in a locational trace whether or not there is a priority map
    // (0x44b840 → FUN_00474440); the hit names the entity with its contents (ent+0xc0) and the surface's surface
    // flags. FUN_004746b0 (0x44b903 / 0x44bd41) returns whether any model of the DObj has (xmodel +0x5c & mask), where +0x5c is the
    // OR of its surfaces' contents (loader 0x47d0cb): traceCollSurfs' per-surface test implies it, so it needs no separate step.
    // TODO(spec): [stays: a cull before the bone test] the DObj bounds pre-test (FUN_00473800; OpenIW2 culls with a
    // sphere around the xmodel bounds), and the box (r.mins / r.maxs) used by traces that are not locational.
    for (const auto& ep : entities_) {
        Entity& e = *ep;
        // A freed vehicle (script_vehicle_corpse) keeps ent+0xa2 = 4: 0x511c80 does not write it, so its wreck is still hit through the
        // xmodel collision surfaces of its current (wreck) model, while its collmap brush is skipped by this trace.
        if (e.obj->removed || (e.classname != "script_model" && !e.vehicle && e.classname != "script_vehicle_corpse") || e.number == passNum ||
            e.number == passOwnerNum)
            continue;
        if (e.obj->get("$fakeai").truthy()) continue; // makefakeai cleared ent+0xa2 & 6: the box path (entity clips) instead
        const uint32_t entContents = entityContents(e); // ent+0xc0: 0x2080 script_model, a script_vehicle's 0x2080 / collmap 0x800000
        if (!(mask & entContents)) continue;
        const Value mv = e.obj->get("model"), ov = e.obj->get("origin");
        if (!mv.isString() || !ov.isVector()) continue;
        if (!skeleton(mv.asString())) continue;
        auto cs = collSurfs_.find(mv.asString());
        if (cs == collSurfs_.end() || cs->second.empty()) continue;
        const Vec3 o = ov.asVector();
        auto bounds = modelBounds_.find(mv.asString());
        if (bounds != modelBounds_.end()) {
            float r2 = 0;
            for (size_t i = 0; i < 3; ++i) {
                const float m = std::max(std::fabs(bounds->second.first[i]), std::fabs(bounds->second.second[i]));
                r2 += m * m;
            }
            // Closest approach of the segment (up to the current fraction) to the origin.
            const Vec3 d = scale(sub(end, start), tr.fraction);
            const float dd = dot(d, d);
            const float t = dd > 0 ? std::clamp(dot(sub(o, start), d) / dd, 0.0f, 1.0f) : 0.0f;
            const Vec3 c = sub(add(start, scale(d, t)), o);
            if (dot(c, c) > r2) continue;
        }
        const Value a = e.obj->get("angles");
        const Vec3 ang = a.isVector() ? a.asVector() : Vec3{0, 0, 0};
        const assets::Quat er = assets::anglesQuat(ang[0], ang[1], ang[2]);
        const assets::Quat inv = {-er.x, -er.y, -er.z, er.w};
        const Vec3 ls = assets::rotate(inv, sub(start, o)), le = assets::rotate(inv, sub(end, o));
        const CollSurfResult h = traceCollSurfs(entityModels(e), ls, le, mask, tr.fraction);
        if (!h.hit || !(h.fraction < tr.fraction)) continue;
        tr.fraction = h.fraction;
        tr.normal = assets::rotate(er, h.normal);
        tr.surfaceFlags = uint32_t(h.surfaceFlags);
        tr.material = -1;
        tr.contents = entContents;
        tr.entity = e.number;
        tr.startSolid = tr.allSolid = false;
        tr.partHit = true;
        location = 0;
    }
    if (!priority) {
        for (size_t i = 0; i < 3; ++i) tr.endPos[i] = start[i] + (end[i] - start[i]) * tr.fraction;
        return tr;
    }
    const int passOwner = collision_->ownerOf(passNum);
    for (const EntityClip& c : collision_->entityClips()) {
        if (!c.hitBoxes || CollisionWorld::skipClip(c, mask, passNum, passOwner)) continue;
        Entity* e = entityByNumber(c.id);
        if (!e) continue;
        // Segment against the pre-test box up to the current fraction (FUN_00419450).
        float enter = 0, leave = tr.fraction;
        bool miss = false;
        for (size_t i = 0; i < 3 && !miss; ++i) {
            const float lo = c.origin[i] + (i == 2 ? -32.0f : -64.0f), hi = c.origin[i] + (i == 2 ? 72.0f : 64.0f);
            const float d = end[i] - start[i];
            if (d == 0) {
                miss = start[i] < lo || start[i] > hi;
                continue;
            }
            float t0 = (lo - start[i]) / d, t1 = (hi - start[i]) / d;
            if (t0 > t1) std::swap(t0, t1);
            enter = std::max(enter, t0);
            leave = std::min(leave, t1);
            miss = enter > leave;
        }
        if (miss) continue;
        const Value a = e->obj->get("angles");
        const assets::Quat er = anglesQuat(a.isVector() ? a.asVector() : Vec3{0, 0, 0});
        const assets::Quat inv = {-er.x, -er.y, -er.z, er.w};
        const Vec3 ls = assets::rotate(inv, sub(start, c.origin)), le = assets::rotate(inv, sub(end, c.origin));
        const HitBoxResult h = traceHitBoxes(entityModels(*e), ls, le, priority, tr.fraction);
        if (!h.hit || !(h.fraction < tr.fraction)) continue;
        tr.fraction = h.fraction;
        tr.normal = assets::rotate(er, h.normal);
        tr.surfaceFlags = 0;
        tr.material = -1;
        tr.contents = c.contents;
        tr.entity = c.id;
        tr.startSolid = tr.allSolid = false;
        tr.partHit = true;
        location = h.location;
    }
    for (size_t i = 0; i < 3; ++i) tr.endPos[i] = start[i] + (end[i] - start[i]) * tr.fraction;
    return tr;
}

// Fires a weapon bullet from `start` towards `end`: world geometry blocks, the first sentient hit takes damage.
// `damageAmount` is the fallback when the weapon (weaponName, else the shooter's own) has no definition.
bool World::mpSameTeam(const Entity& a, const Entity& b) const {
    if (!a.isPlayer || !b.isPlayer) return false;
    const std::string ta = a.obj->get("sessionteam").toString();
    return !ta.empty() && ta != "none" && ta == b.obj->get("sessionteam").toString();
}

// The weapon of a damage (MP player damage 0x8101b40): the inflictor's entity weapon, else the attacker's, else none. A
// grenade or rocket entity carries the weapon it was fired as, a turret its turret weapon, a client the weapon it holds
// (docs/spec/mp.md).
std::string World::damageWeapon(const Entity* inflictor, const Entity* attacker) const {
    for (const Entity* e : {inflictor, attacker}) {
        if (!e) continue;
        if (e->grenade) return e->grenade->weapon;
        if (e->rocket) return e->rocket->weapon;
        if (e->turret) return e->turret->weapon; // a turret's bullets (the turret is the inflictor, 0x810a982)
        const Value w = e->obj->get("$weapon");
        return w.isString() && !w.asString().empty() ? w.asString() : std::string("none");
    }
    return "none";
}

Entity* World::fireBullet(Entity& shooter, const Vec3& start, const Vec3& end, int damageAmount, Entity* attacker,
                          const std::string& weaponName, int depth, float damageScale, const Entity* passEntity) {
    // More than 12 passes: the exe prints an error and fires nothing (0x531343 / 0x531356).
    if (depth > 12) return nullptr;
    const int baseDamage = damageAmount;
    // Bullet_Fire_Extended (FUN_00531340): mask 0x280e831; the rifleBullet priority map puts the head first.
    const Value wn = shooter.obj->get(shooter.isPlayer ? "$weapon" : "weapon");
    const auto* def = wn.isString() ? weapon(wn.asString()) : nullptr;
    // Turret fire uses the turret's weapon (its rifleBullet / armorPiercing, means of death and pass-through): single player
    // 0x51ada0 hands Bullet_Fire the weapon definition of the turret entity's own weapon (table 0x1c64548 by entity byte +2,
    // read through the shot's +0x3c at 0x531385), multiplayer 0x810a982 -> 0x8120484 in the 1.3 Linux dedicated server.
    if (shooter.turret && !shooter.turret->weapon.empty()) def = weapon(shooter.turret->weapon);
    // A vehicle's turret shot (fireturret 0x514260) hands Bullet_Fire (0x531340) the vehicle's own turret weapon, looked up in the weapon
    // table 0x1c64548 by the entity's weapon index (byte +2) and read through the shot's +0x3c at 0x531385: its rifleBullet (+0x31c)
    // and armorPiercing (+0x320) decide the means of death and the damage flags. Without it the armored car's armor-piercing 20 mm
    // bullets reach a tank as plain pistol bullets with no flag 2 and the vehicle filter drops them (docs/spec/vehicles.md "Damage filter").
    if (shooter.vehicle && !weaponName.empty()) def = weapon(weaponName);
    bool rifle = false;
    if (def) {
        auto it = def->find("riflebullet");
        rifle = it != def->end() && std::atoi(it->second.c_str()) != 0;
    }
    // An AI's bullet that hits a sentient of its own team (an actor or the player: hit entity +0x104 sentient,
    // team at sentient +4) goes on from the hit point ignoring it, up to 12 times ("Ignoring AI shooting teammate").
    int location = 0;
    TraceResult tr;
    Entity* hit = nullptr;
    Vec3 from = start;
    const Entity* pass = passEntity ? passEntity : &shooter; // a pass-through skips the entity it went through
    for (int teammates = 0; teammates <= 12; ++teammates) {
        tr = locationalTrace(from, end, Contents::BulletMask, pass, rifle ? kHitPriorityRifle : kHitPriorityDefault, location);
        hit = tr.entity >= 0 ? entityByNumber(tr.entity) : nullptr;
        if (hit && shooter.isActor && isSentient(*hit) && hit->obj->get("team").toString() == shooter.obj->get("team").toString()) {
            from = tr.endPos;
            pass = hit;
            hit = nullptr;
            continue;
        }
        break;
    }
    // 0x531420…0x531489: when the attacker is a sentient (+0x104) the shot is told to the AI around — a "bullet fired" point
    // event at the muzzle (type 10, 2048²) to the attacker's enemy team (EAX = 1 << enemy team, 0x53144b / 0x53144f) and the
    // suppression line muzzle → impact (type 16, 128², 0x535860 → 0x54b3b0 adds a danger plane) to the same team, plus the
    // attacker's own team when it is the player (entity +0xfc, 0x53145c…0x53147a).
    if (attacker && (attacker->isActor || attacker->isPlayer)) {
        const uint32_t enemies = aiEnemyMask(*attacker);
        aiEventPoint(*attacker, 10, start, 0.0f, enemies);
        aiEventLine(*attacker, 16, start, tr.endPos, 0.0f, attacker->isPlayer ? enemies | aiOwnMask(*attacker) : enemies);
    }
    // 0x5314ac: the trigger_damage brushes the shot crosses (start -> impact) are hit with the weapon's damage.
    triggerDamageSegment(attacker ? attacker : &shooter, start, tr.endPos, damageAmount, rifle ? 2 : 1);
    // A client's bullet that passes close by a bot is heard (a near miss, docs/spec/mp-bots.md "Hearing").
    if (mp_ && depth == 0 && attacker && attacker->isPlayer) mpBotBulletPassed(*attacker, start, Vec3{tr.endPos[0], tr.endPos[1], tr.endPos[2]}, hit);
    bulletImpact(shooter, def, start, end, tr, hit);
    if (depth == 0) { // a pass-through or penetration continuation is the same shot
        ++stats.shots;
        noteAiShot(shooter, attacker);
        if (def && !suppressFireSound_) playWeaponFireSound(shooter, *def, start, playerLastShot_, weaponName);
    }
    // Penetration (0x531665): a hit on contents 0x10 goes on from just behind the hit point towards the same end with the
    // next depth and applies no damage here: start = hit + dir · t, t = 0.25 / cosθ (cosθ = −dir·normal) when cosθ >= 0.125,
    // else 0 (0x5316be…0x531729). The impact event above is still sent.
    if (tr.fraction < 1.0f && (tr.contents & 0x10u) && !tr.startSolid) {
        Vec3 d = sub(end, start);
        const float dl = len(d);
        if (dl > 0) {
            d = scale(d, 1.0f / dl);
            const float cosT = -(d[0] * tr.normal[0] + d[1] * tr.normal[1] + d[2] * tr.normal[2]);
            const float t = cosT >= 0.125f ? 0.25f / cosT : 0.0f;
            ++stats.bulletPenetrations;
            return fireBullet(shooter, add(Vec3{tr.endPos[0], tr.endPos[1], tr.endPos[2]}, scale(d, t)), end, damageAmount, attacker,
                              weaponName, depth + 1, damageScale, pass);
        }
    }
    if (hit && (!takesDamage(*hit) || hit == &shooter)) hit = nullptr; // 0x53173e, 0x53174c
    if (hit) {
        const Vec3 hitPoint{tr.endPos[0], tr.endPos[1], tr.endPos[2]};
        const Vec3 dir = scale(sub(end, start), 1.0f / std::max(1.0f, len(sub(end, start))));
        // 0x5317b1: an actor's bullet does not stop at the entity the actor is linked to (tag info +0x1c8, first field the
        // parent; "AI Shooting through vehicle"): it goes on from the hit point, ignoring that entity.
        const auto link = links_.find(shooter.number);
        if (shooter.isActor && link != links_.end() && link->second.parent == hit->number)
            return fireBullet(shooter, hitPoint, end, damageAmount, attacker, weaponName, depth + 1, damageScale, hit);
        // 0x53186f: a hit on the player counts only within 8 units of the player's vertical axis, measured across the
        // shot in the horizontal plane; farther out the bullet goes on from the hit point ignoring the player. Single player
        // only: the MP server has no such test (docs/spec/mp-pmove.md "Bullets").
        if (!mp_ && hit->isPlayer && bulletMissesPlayerAxis(dir, sub(hitPoint, hit->obj->get("origin").asVector())))
            return fireBullet(shooter, hitPoint, end, damageAmount, attacker, weaponName, depth + 1, damageScale, hit);
        ++stats.hits;
        // Damage by weapon, target and distance start → impact (0x531090, called at 0x531787).
        const auto* dmgDef = weaponName.empty() ? def : weapon(weaponName);
        if (dmgDef) damageAmount = bulletDamageAtDistance(*dmgDef, hit->isPlayer, len(sub(tr.endPos, start)));
        const int scaled = int(float(damageAmount) * damageScale); // the pass's scale (1 for a fresh shot), truncated (0x531797)
        // Bullet_Fire_Extended (0x531379..0x5313a3): rifleBullet (weapon +0x31c) gives MOD_RIFLE_BULLET and dflags 0x40, else
        // MOD_PISTOL_BULLET and 0; armorPiercing (+0x320) adds dflags 2.
        bool ap = false;
        if (def) {
            auto apIt = def->find("armorpiercing");
            ap = apIt != def->end() && std::atoi(apIt->second.c_str()) != 0;
        }
        // Multiplayer (docs/spec/mp-pmove.md, "Bullets"): rifleBullet gives dflags 0x20 (the gametypes' iDFLAGS_PASSTHRU) instead
        // of 0x40. A turret's bullet names the turret as the inflictor.
        damage(*hit, attacker, scaled, dir, tr.endPos, rifle ? "MOD_RIFLE_BULLET" : "MOD_PISTOL_BULLET", hitLocationName(location),
               bulletDamageFlags(rifle, ap, mp_ != nullptr), shooter.turret ? &shooter : nullptr);
        // 0x531938: a rifleBullet hit on an entity that still has a sentient (a dying actor keeps it) goes on from the hit
        // point ignoring that entity with half the damage scale; each pass measures its distance damage from its own start.
        // Multiplayer pass-through (the same rule for a hit client): not when scr_friendlyfire is 0 and the client is on the
        // attacker's team.
        if (rifle && (isSentient(*hit) || (mp_ && hit->isPlayer))) { // every MP client, alive or not (docs/spec/mp-pmove.md)
            bool passThrough = true;
            if (mp_ && hit->isPlayer) {
                const auto ff = cvars.find("scr_friendlyfire");
                const bool ffOff = ff == cvars.end() || std::atoi(ff->second.c_str()) == 0;
                passThrough = !(ffOff && attacker && mpSameTeam(*hit, *attacker));
            }
            if (passThrough) fireBullet(shooter, hitPoint, end, baseDamage, attacker, weaponName, depth + 1, damageScale * 0.5f, hit);
        }
    }
    return hit;
}

// The impact event of Bullet_Fire_Extended (0x531340, 0x531556…0x531661): sent when the trace hit something
// (fraction < 1, 0x591e20) and the surface has no surface flag 4, except when an AI hits a sentient of its own team.
// Surface type = surface flags >> 20 & 0x1f, flesh (7) for a sentient hit with type 0. On a client (the player):
// event 0xbb, 0xbc with rifleBullet (weapon +0x31c); the client (0x4b82f0) plays bullet_small_<surface> /
// bullet_large_<surface> (sound tables 0xf5b85c / 0xf5b8b8, "%s_%s" by 0x4a27b0) at the point. Otherwise event 0xb8,
// 0xb9 with rifleBullet, 0xba with armorPiercing (+0x320; 0x531310) with the trace normal (+4) and the bullet
// direction reflected off it (+3, d − 2(d·n)n of the normalized direction); the client (0x4b81d0) plays the sound
// of bullet_small / bullet_large / bullet_ap (0xf5b914), the impact table's <type>_normal effect along the normal
// and <type>_reflect along the reflection (bullet_small 0/1, bullet_large 2/3, bullet_ap 6/7; FUN_00485220). On flesh
// with cg_blood (0x1040c58, default 1) the table effects play at most once every 330 ms (0x14a, 0xf7e8c0), the
// other hits play fx/impacts/flesh_hit_noblood.efx (0xf5bcc4) along the normal and no reflect effect.
// TODO(spec): [stays: needs the exe's normal table, affects only an effect's direction] the dir-byte quantization (0x420c30).
// (surface flag 0x10, 0x531665), the hit entity of the event (0x531646).
void World::bulletImpact(Entity& shooter, const std::map<std::string, std::string>* def, const Vec3& start,
                         const Vec3& end, const TraceResult& tr, Entity* hit) {
    if (!(tr.fraction < 1.0f) || (tr.surfaceFlags & 4)) return;
    const bool killcam = mp_ && mpLocalInKillcam();
    if (hit && isSentient(*hit) && shooter.isActor && hit->obj->get("team").toString() == shooter.obj->get("team").toString()) return;
    int surface = int((tr.surfaceFlags >> 20) & 0x1f);
    if (hit && isSentient(*hit) && surface == 0) surface = 7;
    if (surface >= 23) return;
    auto flag = [&](const char* key) {
        if (!def) return false;
        auto it = def->find(key);
        return it != def->end() && std::atoi(it->second.c_str()) != 0;
    };
    const bool rifle = flag("riflebullet"), ap = flag("armorpiercing");
    const Vec3 at = tr.endPos;
    // The tracer and the whiz-by: for an actor or vehicle shooter (single player), and in multiplayer for every client but the local
    // one, whose own shots the view model's muzzle draws (the original's 0x4d7a50 skips the tracer of the first-person client).
    const bool localShooter = shooter.isPlayer && (!mp_ || &shooter == player_);
    if (!shooter.isPlayer || !localShooter) bulletTracer(shooter, at, killcam);
    else if (mp_ && !mpRemote_) bulletTracer(shooter, at, true); // archived only: in a killcam replay the local client's body is a puppet
    const Vec3 n{tr.normal[0], tr.normal[1], tr.normal[2]};
    Vec3 d = sub(end, start);
    const float l = len(d);
    if (l > 0) d = scale(d, 1.0f / l);
    const Vec3 reflect = add(d, scale(n, -2.0f * dot(d, n)));
    // The events of the 1.3 server (docs/spec/net.md section 13): Bullet_Fire sends one for a hit on anything but a client; a hit on
    // a client is the damage code's (mpClientHitEvents, from finishPlayerDamage), so a hit the gametype does not apply
    // (a teammate with friendly fire off) shows nothing.
    // A map turret's bullet is sent the same way with the turret as its source entity (0x810a9f4 -> 0x8120484 -> 0x811fe90:
    // the turret is the weapon entity whose number the event gets, 0x8120148).
    const bool clientHit = hit && hit->isPlayer;
    if (mp_ && !mpRemote_ && !clientHit && (shooter.isPlayer || (shooter.turret && shooter.mapIndex > 0))) {
        const bool spread = lowerStr(def && def->count("weaponclass") ? def->at("weaponclass") : std::string()) == "spread";
        MpState::BulletHit h;
        h.shooter = shooter.isPlayer ? mpClientOf(shooter) : -1;
        h.turretMapIndex = shooter.isPlayer ? 0 : shooter.mapIndex;
        h.at = at;
        h.event = spread ? 0xb5 : rifle ? 0xb7 : 0xb6;
        h.surface = surface;
        h.normal = n;
        h.reflect = reflect;
        mpPushBulletHit(h);
    }
    if (clientHit) {
        if (mp_ && !mpRemote_) return; // the damage code's
        // A network client's prediction of its own shot (docs/spec/net.md section 13 "Bullet hit events"): nothing here; the
        // server's hit event draws the flesh impact, in the snapshot that brings the hit marker.
        if (mpRemote_ && firePredicted && hit != player_) {
            ++stats.predictedPlayerHits;
            return;
        }
        const std::string sound = rifle ? "bullet_large_" : "bullet_small_";
        // A shot traced in a network client's world (a followed client's, in the killcam): the flesh impact at the point.
        if (mp_ && hit != player_) playBulletImpact(rifle ? 2 : 0, 7, sound, at, d, d, killcam);
        else playBulletImpact(-1, surface, sound, at, d, d, killcam);
        return;
    }
    playBulletImpact(ap ? 6 : rifle ? 2 : 0, surface, ap ? "bullet_ap_" : rifle ? "bullet_large_" : "bullet_small_", at, n, reflect, killcam);
}

void World::mpPushBulletHit(const MpState::BulletHit& h) {
    ArchivedEvent ev; // the killcam of a network client shows the impacts of the archived frames
    ev.kind = ArchivedEvent::BulletHit;
    ev.a = h.at, ev.b = h.normal, ev.c = h.reflect;
    ev.surface = h.surface, ev.shooter = h.shooter, ev.owner = h.turretMapIndex;
    ev.hitEvent = h.event, ev.hitOnly = h.only, ev.hitHidden = h.hidden;
    mpArchiveEvent(std::move(ev));
    mp_->bulletHits.push_back(h);
    if (mp_->bulletHits.size() > 512) mp_->bulletHits.erase(mp_->bulletHits.begin(), mp_->bulletHits.begin() + 256);
}

// The two events of a damaged client (docs/spec/net.md section 13 "Bullet hit events"; the damage code
// 0x80fb533..0x80fb6d2): for a weapon of weapon type bullet, whatever the means of death, the flesh impact at the damage's
// point for everybody but the victim and the victim's own sound, both with the damage's direction. The listen server's
// own view plays its part here.
// TODO(spec): the 1.3 event's source is the attacker's entity; a map turret's bullet keeps the turret as its source here
// (the clients start its tracer at the gun), what the 1.3 client draws for such an event was not read.
void World::mpClientHitEvents(Entity& victim, const Entity* inflictor, const Entity* attacker, const std::string& weaponName,
                              const Vec3& at, const Vec3& dir) {
    if (!mp_ || mpRemote_ || !victim.isPlayer) return;
    const auto* def = weapon(weaponName);
    if (!def) return;
    const auto field = [&](const char* key) {
        const auto it = def->find(key);
        return it == def->end() ? std::string() : lowerStr(it->second);
    };
    if (field("weapontype") != "bullet") return;
    const bool rifle = std::atoi(field("riflebullet").c_str()) != 0;
    const int victimClient = mpClientOf(victim);
    MpState::BulletHit h;
    if (inflictor && inflictor->turret && inflictor->mapIndex > 0) h.turretMapIndex = inflictor->mapIndex;
    else if (attacker && attacker->isPlayer) h.shooter = mpClientOf(*attacker);
    h.at = at;
    h.surface = 7;
    h.normal = h.reflect = dir;
    h.event = rifle ? 0xb7 : 0xb6;
    h.hidden = victimClient;
    mpPushBulletHit(h);
    h.event = rifle ? 0xba : 0xb9;
    h.hidden = -1;
    h.only = victimClient;
    mpPushBulletHit(h);
    const std::string sound = rifle ? "bullet_large_" : "bullet_small_";
    playBulletImpact(&victim != player_ ? (rifle ? 2 : 0) : -1, 7, sound, at, dir, dir, mpLocalInKillcam());
}

// The tracer of a shot and the whiz-by of a bullet passing the view (the client's 0x4b8140 / 0x4d7a50). The start is the shooter's
// tag_flash (0x4abb20, 0x4d7930), else the entity origin raised by the stance's eye height (60 stand, 40 crouched, 11 prone; the actor's
// eFlags are not tracked here). The whiz-by (0x4b79f0) plays the "whizby" alias, with entity number 0x7fe, 16 units back along the path
// from the closest point to the view origin when that point is at least 64 units from both the start and the end of the path and
// within 140 units of the view.
// TODO(spec): [stays: the fallback applies only to a model without tag_flash] the actor's eFlags, which no field here tracks.
void World::bulletTracer(const Entity& shooter, const Vec3& at, bool killcam) {
    Vec3 from{};
    if (!entityTagPosition(shooter.number, "tag_flash", from)) {
        from = shooter.obj->get("origin").isVector() ? shooter.obj->get("origin").asVector() : Vec3{0, 0, 0};
        float height = 60.0f;
        if (mp_ && shooter.isPlayer)
            if (const int c = mpClientOf(shooter); c >= 0 && mp_->clients[size_t(c)].animInput.valid) {
                const int target = mp_->clients[size_t(c)].animInput.move.viewHeightTarget;
                height = target <= 11 ? 11.0f : target <= 40 ? 40.0f : 60.0f;
            }
        from[2] += height;
    }
    // No tracer for the live vehicles (the vehicle spawn 0x50d863 stores entity type 0xc, the dead vehicle 0xb); actors are 9 and draw
    // tracers (after the cg_tracerchance roll in the viewer).
    if (!shooter.vehicle) {
        mpArchiveEvent({ArchivedEvent::Tracer, {}, {}, from, at});
        if (!killcam) tracerEvents_.push_back({from, at});
    }
    // The cg_tracerchance > 0 gate of 0x4b8140 always passes (default 0.4, nothing shipped changes it).
    if (player_) {
        const Vec3 view = eyePosition(*player_);
        const Vec3 dv = sub(at, from);
        const float total = len(dv);
        if (total > 0.0f) {
            const Vec3 dir = scale(dv, 1.0f / total);
            const float t = dot(sub(view, from), dir);
            if (t >= 64.0f && t + 64.0f <= total) {
                const Vec3 q = add(from, scale(dir, t));
                if (len(sub(q, view)) <= 140.0f) {
                    const Vec3 at16 = sub(q, scale(dir, 16.0f));
                    if (!killcam) startSound("whizby", &at16);
                }
            }
        }
    }
}

// The sound and the effects of one bullet impact (the table of the impact effects, docs/spec/effects.md "Bullet impacts"). `type` -1
// plays the sound only (a hit on the hit client itself).
void World::playBulletImpact(int type, int surface, const std::string& soundBase, const Vec3& at, const Vec3& n, const Vec3& reflect,
                             bool killcam) {
    static const char* const kSurfaceAlias[] = {"default", "bark", "brick", "carpet", "cloth", "concrete", "dirt", "flesh",
                                                "foliage", "glass", "grass", "gravel", "ice", "metal", "mud", "paper",
                                                "plaster", "rock", "sand", "snow", "water", "wood", "asphalt"};
    if (surface < 0 || surface >= 23) return;
    // The killcam (docs/spec/mp-hud.md "Killcam"): the events are archived with the server frame and replayed from the
    // archive; a client in the killcam does not see the live ones.
    const std::string alias = soundBase + kSurfaceAlias[surface];
    if (!marksOnlyImpact_) {
        mpArchiveEvent({ArchivedEvent::Sound, alias, {}, at, {}, -1, -1});
        if (!killcam) startSound(alias, &at);
    }
    if (type < 0) return;
    std::string normalFx = impactEffect(type, surface), reflectFx = impactEffect(type + 1, surface);
    // cg_blood (cgame bool, default 1, read at 0x4b823d): off, every flesh hit plays flesh_hit_noblood.efx along the normal and no
    // reflect effect, and the 330 ms timer is not touched.
    const auto bloodIt = cvars.find("cg_blood");
    const bool blood = bloodIt == cvars.end() || std::atoi(bloodIt->second.c_str()) != 0;
    if (surface == 7 && !blood) {
        normalFx = "fx/impacts/flesh_hit_noblood.efx";
        reflectFx.clear();
    } else if (surface == 7 && !mp_) { // the multiplayer handler (MP 0x4d7ae0) has no spacing of the blood, only cg_blood
        if (timeMs_ - lastBloodMs_ < 330) {
            normalFx = "fx/impacts/flesh_hit_noblood.efx";
            reflectFx.clear();
        } else {
            lastBloodMs_ = timeMs_;
        }
    }
    for (const auto& [fx, dirv] : {std::pair<const std::string&, Vec3>{normalFx, n}, {reflectFx, reflect}}) {
        if (fx.empty()) continue;
        if (marksOnlyImpact_) {
            fxEvents_.push_back({fx, at, dirv, -1, {}, false, true, marksAgeMs_});
            continue;
        }
        mpArchiveEvent({ArchivedEvent::Fx, fx, {}, at, dirv});
        if (!killcam) fxEvents_.push_back({fx, at, dirv});
    }
    // The mark the effect data omits (docs/spec/material.md, impactMarkFallback): a mark-only event, archived with the shot so that
    // the killcam makes the marks of its moment too.
    if (const std::string mark = impactMarkFallback(type, surface); !mark.empty()) {
        if (marksOnlyImpact_) {
            fxEvents_.push_back({mark, at, n, -1, {}, false, true, marksAgeMs_});
            return;
        }
        ArchivedEvent ev{ArchivedEvent::Fx, mark, {}, at, n};
        ev.marksOnly = true;
        mpArchiveEvent(std::move(ev));
        if (!killcam) fxEvents_.push_back({mark, at, n, -1, {}, false, true});
    }
    if (marksOnlyImpact_) return;
    ++stats.bulletImpacts;
    if (surface == 7) ++stats.fleshImpacts; // a hit on a player drawn here (tests)
}

std::vector<MpState::EntitySound> World::mpTakeEntitySounds() {
    if (!mp_) return {};
    return std::exchange(mp_->entitySounds, {});
}

void World::mpPushScriptFx(const MpState::ScriptFx& f) {
    mp_->scriptFx.push_back(f);
    if (mp_->scriptFx.size() > 256) mp_->scriptFx.erase(mp_->scriptFx.begin());
}

std::vector<MpState::ScriptFx> World::mpTakeScriptFx() {
    if (!mp_) return {};
    return std::exchange(mp_->scriptFx, {});
}

std::vector<MpState::BulletHit> World::mpTakeBulletHits() {
    if (!mp_) return {};
    return std::exchange(mp_->bulletHits, {});
}

const AccuracyGraph* World::accuracyGraph(const std::string& weaponName, bool targetClient) {
    const auto* def = weapon(weaponName);
    if (!def) return nullptr;
    auto f = def->find(targetClient ? "aivsplayeraccuracygraph" : "aivsaiaccuracygraph");
    if (f == def->end() || f->second.empty()) return nullptr;
    const std::string path = std::string("accuracy/") + (targetClient ? "aivsplayer/" : "aivsai/") + f->second;
    auto it = accuracyGraphs_.find(path);
    if (it == accuracyGraphs_.end()) {
        std::optional<AccuracyGraph> g;
        if (auto d = vfs_.read(path)) {
            AccuracyGraph parsed;
            if (parseAccuracyGraph(std::string(d->begin(), d->end()), parsed)) g = std::move(parsed);
        }
        it = accuracyGraphs_.emplace(path, std::move(g)).first;
    }
    return it->second ? &*it->second : nullptr;
}

int World::weaponDamage(const std::string& weaponName) {
    const auto* w = weapon(weaponName);
    if (!w) return 35;
    auto it = w->find("damage");
    return it == w->end() ? 35 : std::max(1, std::atoi(it->second.c_str()));
}

// EV_FIRE_WEAPON sound (0x4b7800), played for every weapon type (bullet, grenade, projectile): fireSound (weapon info 0xf48e60)
// is the base, the player's fireSoundPlayer (0xf48e64) replaces it only when set, and on the last round of the clip
// lastShotSoundPlayer (0xf48e6c, player) or lastShotSound (0xf48e68) replaces that when set. A weapon without a player variant
// (panzerschreck, panzerfaust) therefore plays its fireSound for the player too.
void World::playWeaponFireSound(Entity& shooter, const std::map<std::string, std::string>& def, const Vec3& start, bool lastShot,
                                const std::string& weaponName) {
    // The fire event of an MP player (EV_FIRE_WEAPON / _LASTSHOT): counted for the network game's entity events.
    if (mp_ && !mpRemote_ && shooter.isPlayer)
        if (const int c = mpClientOf(shooter); c >= 0) {
            ++mp_->clients[size_t(c)].fireCount;
            mp_->clients[size_t(c)].lastShot = lastShot;
            mp_->clients[size_t(c)].animInput.fired = true; // the third-person fire animation (the local client's body in the killcam)
            const std::string w = weaponName.empty() ? shooter.obj->get("$weapon").toString() : weaponName;
            mp_->clients[size_t(c)].events.push(lastShot ? mpev::kFireWeaponLastShot : mpev::kFireWeapon, w);
            mp_->clients[size_t(c)].psEvents.push(lastShot ? mpev::kFireWeaponLastShot : mpev::kFireWeapon, w);
        }
    const auto field = [&](const char* k) -> const std::string* {
        auto it = def.find(k);
        return it != def.end() && !it->second.empty() ? &it->second : nullptr;
    };
    // The player variants only for the local view's own shots (MP 0x4d70b0: weapon info +0xe0 / +0xe8 only when the
    // snapshot is first person, flags 0xc00000, and the event entity is the player state's clientNum): another player's
    // shot plays fireSound / lastShotSound at its position (the _plr aliases are 2D "local" sounds without falloff).
    const bool viewShooter = shooter.isPlayer && (!mp_ || &shooter == player_);
    const auto pick = [&](bool player) {
        const std::string* s = field("firesound");
        if (player)
            if (const std::string* p = field("firesoundplayer")) s = p;
        if (lastShot) {
            const std::string* ls = player ? field("lastshotsoundplayer") : nullptr;
            if (!ls) ls = field("lastshotsound");
            if (ls) s = ls;
        }
        return s;
    };
    const std::string* snd = pick(viewShooter);
    if (!snd) return;
    float seconds = 0;
    // The owner is the shooter's entity number (0x4b7800 pushes word [es+8] as the owner of 0x4a35c0 -> 0x4423d0): the weapon channel then
    // replaces the shooter's previous shot (0x44250a -> 0x441b50), so a burst holds one sample slot.
    // Multiplayer: only the local client's own shots are its "player" sound without a position; another client's shot is a
    // positional entity sound (docs/spec/mp-hud.md).
    const bool localShooter = shooter.isPlayer && (!mp_ || &shooter == player_);
    if (mp_ && shooter.isPlayer) // heard by the bots (docs/spec/mp-bots.md "Memory and hearing")
        if (const int cl = mpClientOf(shooter); cl >= 0) {
            mp_->clients[size_t(cl)].lastShotMs = timeMs_;
            mp_->clients[size_t(cl)].lastShotPos = start;
        }
    // Archived for the killcam with both aliases: the one the others hear at the muzzle and the shooter's own. The replay plays
    // the followed client's shots as its own sound without a position and everybody else's at the muzzle, the local client's
    // too (its body is a puppet of the replay).
    if (mp_ && shooter.isPlayer) {
        const std::string* world = pick(false);
        const std::string* own = pick(true);
        mpArchiveEvent({ArchivedEvent::Sound, world ? *world : *snd, own ? *own : std::string(), start, {}, mpClientOf(shooter), shooter.number});
    }
    if (!(mp_ && mpLocalInKillcam())) notedPlay(*snd, localShooter ? nullptr : &start, &seconds, shooter.number);
    // EV_FIRE_WEAPON (0x4b7800): for an actor (entity type 9, 0x4b79ac) whose fire alias resolved (0x4b792a), 0x4c0e20 pings
    // the compass with the length of the started sound (0x4a35c0 -> 0x4423d0, ms) at the sound position (0x4b79b7).
    if (!shooter.isPlayer && shooter.obj->kind == "actor") compassPing(shooter, start, int(std::max(0.0f, seconds) * 1000.0f));
    // MP (0x4d72a3 -> 0x4daed0): a player entity's fire sound pings the compass too, except for the local client.
    else if (mp_ && shooter.isPlayer && !localShooter) compassPing(shooter, start, int(std::max(0.0f, seconds) * 1000.0f));
    // MP 0x4d70fa: the event sets the entity's flash flag (cent +0x1e2); the player entity's weapon draw then plays the
    // weapon's worldFlashEffect on the world model's tag_flash, as 0x4b6660 does for the SP actors. The local view has its
    // own view model flash.
    if (mp_ && shooter.isPlayer && !localShooter && !mpLocalInKillcam()) {
        const std::string* flash = field("worldflasheffect");
        if (flash) fxEvents_.push_back({*flash, start, {0, 0, 0}, shooter.number, "tag_flash"});
    }
}

float World::weaponFireSpread(const std::string& weaponName, float viewHeight, float aimSpread, float adsFrac) {
    const auto* def = weapon(weaponName);
    if (!def) return 0.0f;
    const auto number = [&](const char* key) {
        const auto it = def->find(key);
        return it == def->end() ? 0.0f : float(std::atof(it->second.c_str()));
    };
    HipSpread hs;
    hs.standMin = number("hipspreadstandmin");
    hs.duckedMin = number("hipspreadduckedmin");
    hs.proneMin = number("hipspreadpronemin");
    hs.max = number("hipspreadmax");
    hs.duckedMax = number("hipspreadduckedmax");
    hs.proneMax = number("hipspreadpronemax");
    return fireSpreadDegrees(hs, viewHeight, aimSpread, adsFrac, number("adsspread"));
}

Vec3 World::playerFire(const Vec3& eye, const Vec3& forward, bool lastShot, float spreadDeg, const Vec3& gunOffset) {
    if (!player_) return {0, 0, 0};
    return clientFire(*player_, eye, forward, lastShot, spreadDeg, gunOffset);
}

Vec3 World::clientFire(Entity& shooter, const Vec3& eye, const Vec3& forward, bool lastShot, float spreadDeg, const Vec3& gunOffset) {
    // The muzzle point is the eye (0x4e8b70) plus the usercmd gun offset (0x531bff, client +0x864c..0x8654). The caller supplies the
    // forward and offset of the command's gun pose (computeGunAim, docs/spec/weapons.md); a network client's or bot's command carries
    // the view angles and no offset.
    return fireWeaponShot(shooter, std::string(), add(eye, gunOffset), forward, lastShot, spreadDeg);
}

Vec3 World::fireWeaponShot(Entity& shooter, const std::string& weaponName, const Vec3& origin, const Vec3& forward, bool lastShot,
                           float spreadDeg) {
    const int64_t seed = std::exchange(fireSpreadSeed, int64_t(-1)); // this shot's alone: a shot fired from inside it draws its own
    if (!isAlive(shooter)) return {0, 0, 0};
    playerLastShot_ = lastShot;
    const Value held = shooter.obj->get("$weapon");
    const Value w = weaponName.empty() ? held : Value(weaponName);
    const std::string wn = w.isString() ? w.asString() : std::string();
    // FireWeapon (0x531c40) dispatches on weaponType (+0x78): 0 bullet (0x5312b0), 1 grenade (0x531990), 2 projectile
    // (0x531a40 -> G_FireRocket 0x527810). The axes come from AngleVectors of the gun angles (0x531b90): forward, right, up.
    const float pitch = -std::asin(std::clamp(forward[2], -1.0f, 1.0f)) * 180.0f / float(M_PI);
    const float yaw = std::atan2(forward[1], forward[0]) * 180.0f / float(M_PI);
    const Axis axes = anglesAxis({pitch, yaw, 0});
    // 0x531170: the angle uniform over 360 degrees (rand * 0.010986328125), the radius rand / 32768 (0x5a56f4 sequence,
    // angle first), as cos, sin scaled by the radius. Both the bullet (0x531210, tan(spread) * 8192) and the projectile
    // (0x531a40, tan(spread) on the unit forward, normalised afterwards) start from the same disc.
    // A network client's shot draws from its own sequence of the same form, started by the caller's seed, on the server
    // and in the client's prediction alike (docs/spec/net.md section 13 "Shot direction and spread").
    uint32_t shotSeed = uint32_t(seed);
    const auto rnd = [&]() {
        if (seed < 0) return nextRand();
        shotSeed = shotSeed * 0x343fd + 0x269ec3;
        return int(shotSeed >> 0x11 & 0x7fff);
    };
    const auto note = [&](const Vec3& end) {
        if (firedBulletLog) firedBulletLog->push_back({shooter.number, origin, end, seed});
        return end;
    };
    const float ang = float(rnd()) * 0.010986328125f * 0.01745329238474369f;
    const float rad = float(rnd()) * 3.0517578125e-05f;
    const float dx = std::cos(ang) * rad, dy = std::sin(ang) * rad;
    const float t = std::tan(spreadDeg * 0.01745329238474369f);
    const auto offset = [&](float k) { return spreadDiscOffset(axes, dx * t * k, dy * t * k); };
    if (!wn.empty() && weaponField(wn, "weaponType") == "projectile") {
        Vec3 dir = add(axes[0], offset(1.0f));
        const float l = len(dir);
        if (l > 0) dir = scale(dir, 1.0f / l);
        spawnRocket(shooter, wn, origin, dir);
        if (const auto* wd = weapon(wn)) playWeaponFireSound(shooter, *wd, origin, lastShot, wn); // EV_FIRE_WEAPON also for projectiles
        playerLastShot_ = false;
        // 0x531b1b: the shooter's velocity loses the unperturbed forward * 64 (0x56f6e0); the caller owns the velocity.
        return scale(axes[0], 64.0f);
    }
    const int dmg = weaponDamage(!wn.empty() ? wn : "kar98k");
    // The antilag rewind around the bullet traces (0x8120484 -> 0x811fc76 / 0x811fdec; docs/spec/mp-hud.md "Antilag").
    struct AntilagScope {
        World& w;
        explicit AntilagScope(World& w_) : w(w_) { if (w.fireAntilagTime >= 0) w.mpAntilagRewind(w.fireAntilagTime); }
        ~AntilagScope() { w.mpAntilagRestore(); }
    } antilag(*this);
    // weaponClass "spread" (weapondef +0x7c == 3; the multiplayer shotgun, docs/spec/mp-pmove.md "Spread weapons"): shotCount
    // (+0x1dc) pellets, each with its own disc offset of the same spread angle and a range of minDamageRange (+0x59c) instead
    // of 8192; every pellet is a full bullet with the distance damage. The shot sends one fire event (one sound).
    if (!wn.empty() && lowerStr(weaponField(wn, "weaponClass")) == "spread") {
        const int count = std::atoi(weaponField(wn, "shotCount").c_str());
        const float range = float(std::atof(weaponField(wn, "minDamageRange").c_str()));
        for (int i = 0; i < count; ++i) {
            if (i > 0) { // the first pellet uses the disc drawn above; later ones draw their own (angle, then radius)
                const float a2 = float(rnd()) * 0.010986328125f * 0.01745329238474369f;
                const float r2 = float(rnd()) * 3.0517578125e-05f;
                const float px = std::cos(a2) * r2 * t * range, py = std::sin(a2) * r2 * t * range;
                suppressFireSound_ = true;
                fireBullet(shooter, origin, note(add(add(origin, scale(axes[0], range)), add(scale(axes[1], px), scale(axes[2], py)))), dmg,
                           &shooter, wn);
                suppressFireSound_ = false;
            } else {
                fireBullet(shooter, origin, note(add(add(origin, scale(axes[0], range)), offset(range))), dmg, &shooter, wn);
            }
        }
        playerLastShot_ = false;
        return {0, 0, 0};
    }
    fireBullet(shooter, origin, note(add(add(origin, scale(axes[0], 8192.0f)), offset(8192.0f))), dmg, &shooter, wn);
    playerLastShot_ = false;
    return {0, 0, 0};
}

void World::registerCombatBuiltins() {
    vm_.registerBuiltin("gettagorigin", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("gettagorigin on a non-entity");
        const auto bones = entityBones(*e);
        auto it = bones.find(lowerStr(c.arg(0).toString()));
        if (it == bones.end()) throw std::runtime_error("tag '" + c.arg(0).toString() + "' does not exist in model '" + (e->obj->get("model").isString() ? e->obj->get("model").asString() : std::string()) + "' (or any attached submodels)");
        return Value(it->second.position);
    });
    vm_.registerBuiltin("gettagangles", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("gettagangles on a non-entity");
        Vec3 origin, angles;
        if (!scriptTagFrame(*e, lowerStr(c.arg(0).toString()), origin, angles))
            throw std::runtime_error("tag '" + c.arg(0).toString() + "' does not exist in model '" + (e->obj->get("model").isString() ? e->obj->get("model").asString() : std::string()) + "' (or any attached submodels)");
        return Value(angles);
    });
    vm_.registerBuiltin("geteye", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("geteye on a non-entity");
        // 0x4eee60: an actor's eye is its tag_eye (0x500910, actor +0x174; sightEye), the player's 0x4e8b70. Any other entity (no
        // sentient, ent+0x104 zero) is a script error naming its classname (string 0x5871b0).
        if (!e->isActor && !e->isPlayer)
            throw std::runtime_error("getEye must be called on an AI or player, not on a '" + e->classname + "'");
        if (e->isActor) return Value(sightEye(*e, nullptr));
        return Value(eyePosition(*e));
    });
    // cansee(entity [, seconds]) (0x53d930) on an actor: for a sentient target the cached sight of 0x54ce10 no older
    // than the seconds × 1000 (0x591e50, truncated by _ftol2 0x565994), else 250 ms (0x53da00). TODO(spec) [stays: the shipped calls pass sentients]: a non-sentient
    // target goes straight to 0x54ca60 (0x53da1f; it aims at the centre of the entity's absolute bounds, 0x54cc87),
    // here still the eye-to-eye trace.
    vm_.registerBuiltin("cansee", [this](CallContext& c) {
        Entity* a = entityOf(c.self);
        Entity* b = entityOf(c.arg(0));
        if (!a || !b) return Value(false);
        if (a->isActor && isSentient(*b)) {
            const int64_t within = c.argc() > 1 ? int64_t(c.arg(1).asFloat() * 1000.0f) : kCanSeeDefaultMs;
            return Value(seesWithin(*a, *b, within));
        }
        return Value(canSee(*a, *b));
    });
    // canshoot(target [, offset]) (0x53d800): from the muzzle (0x500b40, "Couldn't find tag_flash in entity %d" when the
    // model has none) plus the optional offset vector (second argument) to the target, by 0x54cf40.
    vm_.registerBuiltin("canshoot", [this](CallContext& c) {
        Entity* a = entityOf(c.self);
        if (!a || !a->isActor) throw std::runtime_error("not an actor");
        const Vec3 target = c.arg(0).asVector();
        Vec3 muzzle;
        if (!muzzlePosition(*a, muzzle)) throw std::runtime_error("Couldn't find tag_flash in entity " + std::to_string(a->number));
        if (c.argc() > 1) {
            const Vec3 off = c.arg(1).asVector();
            muzzle = {muzzle[0] + off[0], muzzle[1] + off[1], muzzle[2] + off[2]};
        }
        return Value(muzzleTraceOk(*a, muzzle, target));
    });
    vm_.registerBuiltin("shoot", [this](CallContext& c) {
        Entity* a = entityOf(c.self);
        if (!a || !isAlive(*a)) return Value();
        const float accMod = c.arg(0).isNumber() ? c.arg(0).asFloat() : 1.0f;
        const auto bones = entityBones(*a);
        Vec3 start = eyePosition(*a);
        if (auto it = bones.find("tag_flash"); it != bones.end()) start = it->second.position;
        Entity* enemy = entityOf(a->obj->get("enemy"));
        Vec3 target;
        if (c.arg(1).isVector()) target = c.arg(1).asVector();
        else if (enemy) target = enemy->isPlayer ? eyePosition(*enemy) : sightEye(*enemy, nullptr); // 0x54ff90: 0x4e8b70 / 0x500910
        else return Value();
        // Hit or miss (0x550a70 → 0x54fde0): the shot hits when graph(distance) · accuracy · accMod (clamped to 0..1)
        // beats a random number; then 0x54ff90 aims at a random point of the target's body box, else 0x550390 beside it
        // A shoot() with an explicit position fires straight at it (0x550af6). The shot
        // has spread 0 (0x550bee passes 0 to 0x5312b0). The target point of an actor is its tag_eye (actor +0x174
        // from 0x500910, origin + 64 without the tag; sightEye), the up axis the shooter's look frame (AngleVectors of its look
        // pitch +0xd8 and look yaw +0xdc, actor +0xf8 written at 0x504a00 by 0x5049a0, copied into the shot context by 0x54fee0).
        if (!c.arg(1).isVector()) {
            // Firing at the current enemy is an AI event (type 4) at the shooter's origin, heard by its own team
            // (0x550b5f: EAX 1 << the shooter's team; 0x535ba0 passes the shooter's enemy knowledge on).
            if (enemy) aiEventPoint(*a, 4, a->obj->get("origin").asVector(), 0.0f, aiOwnMask(*a));
            const Value accV = a->obj->get("accuracy");
            const float actorAcc = accV.isNumber() ? accV.asFloat() : 0.5f;
            const Value wnv = a->obj->get("weapon");
            const AccuracyGraph* graph = wnv.isString() ? accuracyGraph(wnv.asString(), enemy->isPlayer) : nullptr;
            float accuracy;
            if (graph) {
                const Vec3 ao = a->obj->get("origin").asVector(), eo = enemy->obj->get("origin").asVector();
                accuracy = aiHitChance(*graph, len(sub(eo, ao)), actorAcc, accMod);
            } else {
                accuracy = std::clamp(actorAcc * accMod, 0.0f, 1.0f); // no graph: previous model
            }
            std::uniform_real_distribution<float> u(0.0f, 1.0f);
            const bool hitRoll = accuracy > u(rng_);
            if (static const bool dbg = std::getenv("IW2_ACC_DEBUG") != nullptr; dbg)
                print("ACC #" + std::to_string(a->number) + " " + a->obj->get("origin").toString() + " " + a->obj->get("weapon").toString() + " " + (enemy->isPlayer ? "player" : "ai") + " dist " +
                      std::to_string(int(len(sub(enemy->obj->get("origin").asVector(), a->obj->get("origin").asVector())))) + " chance " +
                      std::to_string(accuracy) + (hitRoll ? " hit" : " miss") + " clip " + a->obj->get("bulletsinclip").toString());
            Vec3 T = target;
            if (enemy->isPlayer) T = eyePosition(*enemy); // the player's eye (0x4e8b70)
            Vec3 v = sub(T, start);
            const float vl = len(v);
            if (vl > 0) v = scale(v, 1.0f / vl);
            if (!a->ai.facingInit) initActorFacing(*a);
            const Vec3f up = aiShooterUp(a->ai.lookAngles[0], a->ai.lookAngles[1]); // 0x5049a0: the look frame, not the body angles
            const Vec3f cs = aiSideAxis({v[0], v[1], v[2]}, up);
            const Vec3f Tf{T[0], T[1], T[2]};
            const Vec3f p = hitRoll ? aiHitPoint(Tf, cs, up, enemy->isPlayer, accuracy, u(rng_), u(rng_))
                                    : aiMissPoint(Tf, {v[0], v[1], v[2]}, cs, up, enemy->isPlayer, u(rng_), u(rng_), u(rng_));
            target = {p.x, p.y, p.z};
        }
        const Vec3 dir = sub(target, start);
        const Value wpn = a->obj->get("weapon");
        // 0x550bfd: the shot follows the weaponType (+0x78). 0 bullet (0x5312b0); 2 projectile (0x550c36 -> 0x531a40 with
        // spread 0 -> G_FireRocket 0x527810 along the aim, no recoil without a client, 0x531b0d); any other type fires nothing and sends no event (0x550c32).
        const std::string wtype = wpn.isString() ? lowerStr(weaponField(wpn.asString(), "weaponType")) : std::string();
        if (wtype == "projectile") {
            const float dl = len(dir);
            spawnRocket(*a, wpn.asString(), start, dl > 0 ? scale(dir, 1.0f / dl) : dir);
            if (const auto* wd = weapon(wpn.asString())) playWeaponFireSound(*a, *wd, start, false);
        } else if (wtype.empty() || wtype == "bullet") {
            fireBullet(*a, start, add(start, scale(dir, 8192.0f / std::max(1.0f, len(dir)))), weaponDamage(wpn.isString() ? wpn.asString() : ""), a);
        } else {
            vm_.notify(a->obj, "weapon_fired");
            return Value();
        }
        // The shot adds EV_FIRE_WEAPON (0x9e, 0xa0 without a bullet: 0x550c46 / 0x550c1b) to the actor; the client handler
        // 0x4b7800 plays, for an entity that is not the local client, the weapon's worldFlashEffect (0xf48e48) via
        // 0x4b6660 at the entity's tag_flash (0x4b78de). The effect is bolted to the tag, which also gives its axes.
        if (wpn.isString()) {
            const std::string flash = weaponField(wpn.asString(), "worldFlashEffect");
            if (!flash.empty() && bones.count("tag_flash")) fxEvents_.push_back({flash, start, dir, a->number, "tag_flash"});
            // The same handler ejects the brass (CG_EjectWeaponBrass 0x4b7730, cg_brass 0xf48cfc default 1): the weapon's
            // shellEjectEffect (+0x160; lastShotEjectEffect +0x164 for event 0xa0) played bolted (0x4853f0) on the
            // weapon model's tag_brass, nothing when the tag is missing (0x47eec0 < 0). The script shoot passes 1 to 0x550a70 at both
            // calls (0x53c645, 0x53c66b), so the event is always 0x9e and lastShotEjectEffect is never chosen.
            const std::string brass = weaponField(wpn.asString(), "shellEjectEffect");
            // 0x4b79d1: no brass when the weapon def has boltAction (+0x328 of the table at 0x5a86c0) set.
            if (!brass.empty() && brass != "none" && std::atoi(weaponField(wpn.asString(), "boltAction").c_str()) == 0 && bones.count("tag_brass")) fxEvents_.push_back({brass, start, dir, a->number, "tag_brass"});
        }
        vm_.notify(a->obj, "weapon_fired");
        return Value();
    });
    vm_.registerBuiltin("dodamage", [this](CallContext& c) {
        Entity* t = entityOf(c.self);
        if (!t) return Value();
        const Vec3 from = c.arg(1).isVector() ? c.arg(1).asVector() : t->obj->get("origin").asVector();
        damage(*t, nullptr, c.arg(0).asInt(), sub(t->obj->get("origin").asVector(), from), from, "MOD_UNKNOWN");
        return Value();
    });
    // setaimanims(aimDown, aimStraight, aimUp, shootDown, shootStraight, shootUp) and aimatpos(pos): the engine
    // blends the three aim animations by the pitch to the target. Returns the time the turn takes (inferred 0.2 s).
    vm_.registerBuiltin("setaimanims", [](CallContext& c) {
        auto o = c.self.asObject();
        const char* keys[] = {"$aim_down", "$aim_straight", "$aim_up", "$shoot_down", "$shoot_straight", "$shoot_up"};
        for (size_t i = 0; i < 6; ++i) o->set(keys[i], c.arg(i));
        return Value();
    });
    // aimatpos(point) (0x53cf00): the aim and shoot weights come from the unit vector from the eye to the point (0x4210d0 normalises it
    // in place): the vertical component z decides, a look down gives the down nodes -z, a look up the up nodes z, and the straight
    // nodes 1 - |z| (see aimWeightsForDirectionZ). The nodes are the six set by setaimanims, the shoot ones with weights below 0.001
    // dropped to 0, all with blend time 0.1; the script gets 0.1 back (0x53d194). The eye is the actor's tag_eye (0x500910).
    vm_.registerBuiltin("aimatpos", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->anim || !c.arg(0).isVector()) return Value(0.1f);
        const Vec3 from = e->isActor ? sightEye(*e, nullptr) : eyePosition(*e), to = c.arg(0).asVector();
        const Vec3 d = sub(to, from);
        const float len2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        const float len = std::sqrt(len2);
        const float unitZ = len != 0.0f ? d[2] * (1.0f / len) : 0.0f; // 0x421132: a zero vector stays zero
        const AimWeights w = aimWeightsForDirectionZ(unitZ);
        auto setW = [&](const char* key, float wt) {
            const Value a = e->obj->get(key);
            if (!std::holds_alternative<script::AnimRef>(a.v)) return;
            const int n = e->anim->tree().find(std::get<script::AnimRef>(a.v).name);
            if (n < 0) return;
            AnimState::SetArgs args;
            args.weight = wt;
            args.blendTime = 0.1f; // 0x3dcccccd in all six calls of 0x53cf00
            e->anim->set(n, args);
        };
        setW("$aim_down", w.down);
        setW("$aim_straight", w.straight);
        setW("$aim_up", w.up);
        // The shoot nodes (0x478f10 + 0x4794b0) take the same three weights, a weight below 0.001 (0x591e30) becoming 0. Without the
        // shoot weights a shooting actor has no weighted leaf under %stand_shoot and shows the bind pose (T-pose).
        auto thin = [](float wt) { return wt >= 0.001f ? wt : 0.0f; };
        setW("$shoot_down", thin(w.down));
        setW("$shoot_straight", thin(w.straight));
        setW("$shoot_up", thin(w.up));
        // Face the target. TODO(spec) [guess]: 0x53cf00 itself does not write the angles; the actor's facing is set by the facing modes
        // (0x504aa0, 0x505630), which are not modelled, so this yaw stands in for them.
        const float yaw = std::atan2(d[1], d[0]) * 180.0f / float(M_PI);
        e->obj->set("angles", Value(Vec3{0, yaw, 0}));
        return Value(0.1f);
    });
    // Stances are allowed unless scripts restricted them with allowedstances() (inferred defaults).
    vm_.registerBuiltin("isstanceallowed", [](CallContext& c) {
        const Value allowed = c.self.asObject()->get("$allowedstances");
        if (!allowed.isString()) return Value(true);
        return Value(allowed.asString().find(c.arg(0).toString()) != std::string::npos);
    });
    vm_.registerBuiltin("allowedstances", [](CallContext& c) {
        std::string s;
        for (const auto& a : c.args) s += a.toString() + " ";
        c.self.asObject()->set("$allowedstances", Value(s));
        return Value();
    });
    vm_.registerBuiltin("localtoworldcoords", [](CallContext& c) {
        const auto o = c.self.asObject();
        const Vec3 origin = o->get("origin").asVector();
        const float yaw = o->get("angles").isVector() ? o->get("angles").asVector()[1] * float(M_PI) / 180.0f : 0.0f;
        const Vec3 v = c.arg(0).isVector() ? c.arg(0).asVector() : Vec3{0, 0, 0};
        return Value(Vec3{origin[0] + v[0] * std::cos(yaw) - v[1] * std::sin(yaw), origin[1] + v[0] * std::sin(yaw) + v[1] * std::cos(yaw), origin[2] + v[2]});
    });
    vm_.registerBuiltin("getmovedelta", [this](CallContext& c) {
        if (!std::holds_alternative<script::AnimRef>(c.arg(0).v)) return Value(Vec3{0, 0, 0});
        const assets::XAnim* a = animLib_.anim(std::get<script::AnimRef>(c.arg(0).v).name);
        if (!a || a->deltaTrans.keys.empty()) return Value(Vec3{0, 0, 0});
        const float t0 = c.arg(1).isNumber() ? c.arg(1).asFloat() : 0.0f, t1 = c.arg(2).isNumber() ? c.arg(2).asFloat() : 1.0f;
        const float frames = float(std::max(1, a->numFrames - 1));
        const auto p0 = assets::sampleTrans(a->deltaTrans, t0 * frames, a->keyCount());
        const auto p1 = assets::sampleTrans(a->deltaTrans, t1 * frames, a->keyCount());
        return Value(Vec3{p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]});
    });
    // maymovetopoint(point) (0x53dce0): docs/spec/ai.md "maymovetopoint".
    vm_.registerBuiltin("maymovetopoint", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("not an actor");
        return Value(mayMoveToPoint(*e, c.arg(0).asVector()));
    });
    // isingoal(point) (0x540c00 -> 0x5026d0): the point is within the working goal's height (|dz| <= height) and radius (2D).
    // The working goal volume (+0x75c: block +0x748 + 0x14, 0x447830 at 0x50273f) must contain the point too.
    vm_.registerBuiltin("isingoal", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (c.argc() != 1) throw std::runtime_error("isingoal: one argument");
        if (!e || !e->isActor || !c.arg(0).isVector()) return Value(true);
        Vec3 g{};
        float r = 0, h = 0;
        if (!actorGoal(*e, g, r, h)) return Value(true);
        const Vec3 p = c.arg(0).asVector();
        const float dz = p[2] - g[2];
        if (h * h < dz * dz) return Value(false);
        const float dx = g[0] - p[0], dy = g[1] - p[1];
        if (r * r < dx * dx + dy * dy) return Value(false);
        return Value(workGoalVolumeHolds(*e, p));
    });
    // Player-only builtins (0x590ab8 "entity %i is not a player" otherwise).
    auto playerSelf = [this](CallContext& c) -> Entity& {
        Entity* e = entityOf(c.self);
        if (!e || !e->isPlayer) throw std::runtime_error("entity " + std::to_string(e ? e->number : -1) + " is not a player");
        return *e;
    };
    // allowstand/crouch/prone/leanleft/leanright (0x538c90 …): a zero argument sets the pm_flags bit that disables the
    // stance (0x400000 stand, 0x800000 crouch, 0x1000000 prone, 0x2000000 lean left, 0x4000000 lean right), non-zero
    // clears it. The lean bits gate updateLean (0x50ae13); the stance bits replace a request for a forbidden stance in the player
    // move (events 0x8c..0x8e, 0x509eea / 0x50a2f3: PlayerInput::stanceDisallow, stanceRequestAllowed).
    const std::pair<const char*, uint32_t> allows[] = {{"allowstand", 0x400000u}, {"allowcrouch", 0x800000u}, {"allowprone", 0x1000000u},
                                                      {"allowleanleft", 0x2000000u}, {"allowleanright", 0x4000000u}};
    for (const auto& allow : allows)
        vm_.registerBuiltin(allow.first, [this, playerSelf, bit = allow.second](CallContext& c) {
            playerSelf(c);
            if (c.arg(0).isNumber() && c.arg(0).asInt() != 0) pmFlags_ &= ~bit;
            else pmFlags_ |= bit;
            return Value();
        });
    // getstance (0x4ee330): player only; client pm_flags (ps+0xc) bit 1 -> "prone", bit 2 -> "crouch", else "stand".
    vm_.registerBuiltin("getstance", [this, playerSelf](CallContext& c) {
        playerSelf(c);
        const int s = playerCmd_.stance;
        return Value(std::string(s == 2 ? "prone" : s == 1 ? "crouch" : "stand"));
    });
    // bullettracer (0x4ee830): reads two vectors and queues a temp entity of event 0xb2 (entity type 0xb2 + 0xf = 0xc1, 0x4d7f40) at the
    // first one, carrying the second at +0x64. The client event switch (0x4cbea9: event - 9, byte table 0x4cc04c, jump table 0x4cc02c)
    // maps 0xc1 (index 0xb8, byte 7) to the default exit 0x4cc023: the event has no handler in the SP exe, so the call is a proven no-op.
    vm_.registerBuiltin("bullettracer", [](CallContext&) { return Value(); });
    // magicbullet (0x4ee880): (weapon, start, end); exactly 3 arguments. Weapon type 0 (bullet): direction = normalize(end - start),
    // bulletspread(0, 8192) then the bullet fire 0x531340 with the world entity (0x7fe) as attacker and ignore entity, then client
    // event 0x9e with the weapon index. Weapon type 1 errors "MagicBullet only handle weapons of type bullet currently."
    vm_.registerBuiltin("magicbullet", [this](CallContext& c) {
        const std::string wn = c.arg(0).toString();
        const auto* w = weapon(wn);
        if (!w) throw std::runtime_error("unknown weapon " + wn);
        auto it = w->find("weapontype");
        const std::string type = it == w->end() ? std::string("bullet") : it->second;
        if (type != "bullet") throw std::runtime_error("MagicBullet only handle weapons of type bullet currently.");
        const Vec3 s = c.arg(1).asVector(), e = c.arg(2).asVector();
        Vec3 d{e[0] - s[0], e[1] - s[1], e[2] - s[2]};
        const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l > 0) d = {d[0] / l, d[1] / l, d[2] / l};
        Entity worldEnt;
        worldEnt.number = 2046;
        worldEnt.obj = attackerValue(nullptr).asObject();
        fireBullet(worldEnt, s, {s[0] + d[0] * 8192.0f, s[1] + d[1] * 8192.0f, s[2] + d[2] * 8192.0f}, weaponDamage(wn), nullptr, wn);
        return Value();
    });
    auto actorSelf = [this](CallContext& c) -> Entity& {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("not an actor");
        return *e;
    };
    // pushplayer (0x5407a0): actor +0x28c bit 0x2000000; a zero argument sets it, non-zero clears it.
    vm_.registerBuiltin("pushplayer", [actorSelf](CallContext& c) {
        Entity& a = actorSelf(c);
        a.ai.noPush = !(c.arg(0).isNumber() && c.arg(0).asInt() != 0);
        return Value();
    });
    // setpotentialthreat (0x540dd0): exactly 1 argument (degrees); actor +0x20b4 = 1, +0x20b8 / +0x20bc = cos / sin.
    vm_.registerBuiltin("setpotentialthreat", [actorSelf](CallContext& c) {
        Entity& a = actorSelf(c);
        if (c.argc() != 1) throw std::runtime_error("setpotentialthreat: usage");
        const float r = c.arg(0).asFloat() * 0.017453292f;
        a.ai.potentialThreat = true;
        a.ai.potentialThreatDir[0] = std::cos(r);
        a.ai.potentialThreatDir[1] = std::sin(r);
        return Value();
    });
    // clearpotentialthreat (0x540e70): no arguments; actor +0x20b4 = 0.
    vm_.registerBuiltin("clearpotentialthreat", [actorSelf](CallContext& c) {
        Entity& a = actorSelf(c);
        if (c.argc() != 0) throw std::runtime_error("clearpotentialthreat: usage");
        a.ai.potentialThreat = false;
        return Value();
    });
    // traversemode (0x53f360): actor +0x210 = 1 "gravity" (script string 0x1c7f080), 2 "nogravity" (0x1c7f0a4), 3 "noclip"
    // (0x1c7f0a2); anything else errors (0x591464). TODO(spec): [stays: negotiation is not implemented] the mode's effect (negotiation is not implemented).
    vm_.registerBuiltin("traversemode", [actorSelf](CallContext& c) {
        Entity& a = actorSelf(c);
        const std::string m = c.arg(0).toString();
        if (m == "gravity") a.ai.traverseMode = 1;
        else if (m == "nogravity") a.ai.traverseMode = 2;
        else if (m == "noclip") a.ai.traverseMode = 3;
        else throw std::runtime_error("traversemode: illegal mode " + m);
        return Value();
    });
    // animmode (0x53f410): actor +0x21c (the anim mode override, read by setActorAnimScript): "nophysics" 8 and sets gentity
    // flag 0x1000 (+0x128), every other name clears that flag first: "gravity" 4, "nogravity" 6, "angle deltas" 3,
    // "zonly_physics" 7, "none" 0; otherwise the error "illegal call to animmode()".
    vm_.registerBuiltin("animmode", [actorSelf](CallContext& c) {
        Entity& a = actorSelf(c);
        const std::string m = c.arg(0).toString();
        a.ai.noPhysicsFlag = m == "nophysics";
        if (m == "nophysics") a.ai.animModeOverride = 8;
        else if (m == "gravity") a.ai.animModeOverride = 4;
        else if (m == "nogravity") a.ai.animModeOverride = 6;
        else if (m == "angle deltas") a.ai.animModeOverride = 3;
        else if (m == "zonly_physics") a.ai.animModeOverride = 7;
        else if (m == "none") a.ai.animModeOverride = 0;
        else throw std::runtime_error("illegal call to animmode()");
        return Value();
    });
    // setcontents (0x4efd70): entity +0xc0 = the argument (the old value is returned), then the entity is relinked.
    // The entity clips (syncEntityClips) and the vehicle touch scan read the stored value (World::entityContents); 0 unlinks the entity.
    // TODO(spec): [stays: shipped setcontents calls target actors, drones and script models] the contents of entity classes other than actors, the player and script movers are not modelled.
    vm_.registerBuiltin("setcontents", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("setcontents: not an entity");
        const uint32_t old = entityContents(*e);
        e->obj->set("$contents", Value(int32_t(c.arg(0).asInt())));
        return Value(int32_t(old));
    });
    // setsunlight (0x4f5750): 3 arguments, config string 9 = "%g %g %g"; resetsunlight (0x4f57c0): no arguments, config string 9 reset.
    vm_.registerBuiltin("setsunlight", [this](CallContext& c) {
        if (c.argc() != 3) throw std::runtime_error("setsunlight: usage");
        sunlight_ = Vec3{c.arg(0).asFloat(), c.arg(1).asFloat(), c.arg(2).asFloat()};
        return Value();
    });
    vm_.registerBuiltin("resetsunlight", [this](CallContext&) {
        sunlight_.reset();
        return Value();
    });
    // setsoundblend (0x4f7d10): the entity must be a sound_blend (eType 6, else the error "Entity is not a sound_blend", checked first),
    // two sound aliases (indexed in the sound configstrings, 0x4d5860) and a blend 0..1 (error "Lerp must be between 0.0f and 1.0f"
    // otherwise); stores the aliases at +0x8c / +0x8e and the blend at +0x94, then relinks. The shipped rain loops (_fx.gsc) call it.
    // The client side (cgame 0x4ac8a0 → 0x442900) is World::updateSoundBlend.
    vm_.registerBuiltin("setsoundblend", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("setsoundblend: not an entity");
        if (e->classname != "sound_blend") throw std::runtime_error("Entity is not a sound_blend");
        const float b = c.arg(2).asFloat();
        if (!(b >= 0.0f && b <= 1.0f)) throw std::runtime_error("Lerp must be between 0.0f and 1.0f");
        e->obj->set("$soundblend1", Value(c.arg(0).toString()));
        e->obj->set("$soundblend2", Value(c.arg(1).toString()));
        e->obj->set("$soundblend", Value(b));
        return Value();
    });
    // isfiring (0x539aa0) weapon state 3, 4, 10, 11; ismeleeing (0x539c10) 10, 11; isthrowinggrenade (0x539b60) 12..16.
    vm_.registerBuiltin("isfiring", [this, playerSelf](CallContext& c) {
        playerSelf(c);
        const int s = playerCmd_.weaponState;
        return Value(s == 3 || s == 4 || s == 10 || s == 11);
    });
    vm_.registerBuiltin("ismeleeing", [this, playerSelf](CallContext& c) {
        playerSelf(c);
        const int s = playerCmd_.weaponState;
        return Value(s == 10 || s == 11);
    });
    vm_.registerBuiltin("isthrowinggrenade", [this, playerSelf](CallContext& c) {
        playerSelf(c);
        const int s = playerCmd_.weaponState;
        return Value(s >= 12 && s <= 16);
    });
    // setfriendlychain (0x4eeb10): src/game/friendlychain.cpp.
    vm_.registerBuiltin("setfriendlychain", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isPlayer) throw std::runtime_error("Entity must be a player");
        if (c.argc() != 1) throw std::runtime_error("sentient SetFriendlyChain <node>, where <none> is on a friendly chain.");
        int node = -1;
        for (size_t i = 0; i < nodes_.size(); ++i)
            if (c.arg(0).isObject() && nodes_[i].obj == c.arg(0).asObject()) node = int(i);
        if (node < 0) throw std::runtime_error("setfriendlychain: not a pathnode");
        setFriendlyChain(*e, node);
        return Value();
    });
    // bulletspread (start, end, degrees) (0x4ee760 → 0x531210): the point 8192 units along end-start with a random
    // offset in the disc of radius tan(spread)*8192 (angle uniform, radius uniform = rand/32768; the exe's own LCG
    // 0x5a56f4, the game's shared rand state: the same sequence as every other game-side draw; its start value is the argument of G_InitGame
    // (0x4d99c1) or the value a save restores (0x4e553a), here the fixed default of the data section). The disc axes come from
    // 0x4217f0 (any rotation about the direction is equivalent).
    vm_.registerBuiltin("bulletspread", [this](CallContext& c) {
        const Vec3 s = c.arg(0).asVector(), t = c.arg(1).asVector();
        const float deg = c.arg(2).asFloat();
        Vec3 f = sub(t, s);
        const float l = len(f);
        if (l > 0) f = scale(f, 1.0f / l);
        Vec3 right{f[1], -f[0], 0};
        if (len(right) < 1e-4f) right = {1, 0, 0};
        else right = scale(right, 1.0f / len(right));
        const Vec3 up{f[1] * right[2] - f[2] * right[1], f[2] * right[0] - f[0] * right[2], f[0] * right[1] - f[1] * right[0]};
        const uint32_t r1 = uint32_t(nextRand());
        const uint32_t r2 = uint32_t(nextRand());
        const float ang = float(r1) * 0.010986328125f * 0.01745329238474369f, rad = float(r2) * 3.0517578125e-05f;
        const float k = std::tan(deg * 0.01745329238474369f) * 8192.0f * rad;
        Vec3 out = add(s, scale(f, 8192.0f));
        out = add(out, add(scale(right, k * std::cos(ang)), scale(up, k * std::sin(ang))));
        return Value(out);
    });
    // isturretready (0x5148e0): only on a player-controlled vehicle ("Must be called on a player controlled vehicle", vehicle
    // +0x174 bit 0); true when the fire timer (+0x184) is <= 0.
    vm_.registerBuiltin("isturretready", [this](CallContext& c) {
        VehicleState& v = vehicleState(c.self);
        if (v.owner < 0) throw std::runtime_error("Must be called on a player controlled vehicle");
        return Value(v.fireTimerMs <= 0);
    });
    // dontinterpolate (0x4edf90): toggles bit 2 (the teleport bit) of the client's eFlags (+0x7c) or the entity's (+0x128) so the
    // renderer skips interpolation for one snapshot. The client case is the request takePlayerNoInterp hands to the front end. The entity case xors
    // bit 2 of the gentity flags, the very bit the demigod cheat uses (0x4edfe1, G_Damage 0x5283d2), so on an entity without a client
    // (an actor) the call toggles demigod: the port reproduces that through `$demigod`. (0x526540 is no flag user: it xors bit 2 of the
    // entityState eFlags, ent+0x10, of a recycled missile.)
    vm_.registerBuiltin("dontinterpolate", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (e && !e->isPlayer) e->obj->set("$demigod", Value(!e->obj->get("$demigod").truthy()));
        // The client's eFlags bit 2 toggles: CG_InterpolatePlayerState (0x4b9940) compares the toggle bits of the two snapshots and skips the
        // origin and view angle interpolation when they differ, so the next view change shows at once. The front end takes the request.
        if (e && e->isPlayer) playerNoInterp_ = true;
        return Value();
    });
    // earthquake(scale, duration, origin, radius) (0x4f4330): scale, duration and radius must be > 0; event 0xc7 goes to the clients.
    vm_.registerBuiltin("earthquake", [this](CallContext& c) {
        const float scale = c.arg(0).asFloat(), dur = c.arg(1).asFloat(), radius = c.arg(3).asFloat();
        if (scale <= 0) throw std::runtime_error("Scale must be greater than 0");
        const int ms = int(dur * 1000.0f);
        if (ms <= 0) throw std::runtime_error("duration must be greater than 0");
        if (radius <= 0) throw std::runtime_error("Radius must be greater than 0");
        earthquakes_.push_back({scale, ms, c.arg(2).asVector(), radius, timeMs_});
        // event 0xc7 -> cgame 0x4bf5e0; not while the local client watches a killcam (TODO(spec): the shakes of the shown frames
        // are not replayed).
        if (!mpLiveEffectsHidden()) shakeEvents_.push_back({c.arg(2).asVector(), scale, ms, radius, timeMs_});
        return Value();
    });
    // viewkick(damage percent, origin) (0x4f7a40): client +0x8658 = (percent * maxhealth + 50) / 100 (error "viewkick: damage %g < 0"),
    // +0x865c = player origin - origin. The consumer is P_DamageFeedback (0x4e7040, World::damageFeedback), which also feeds the damage
    // into the aim spread (ps+0x5b0): the fields are the ones G_Damage fills (0x52835c), so a viewkick looks like a hit with no damage.
    vm_.registerBuiltin("viewkick", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isPlayer) throw std::runtime_error("not a player");
        const int pct = c.arg(0).asInt();
        if (pct < 0) throw std::runtime_error("viewkick: damage " + std::to_string(pct) + " < 0");
        const Value mh = e->obj->get("maxhealth");
        const int maxHealth = mh.isNumber() ? mh.asInt() : 100;
        damageBlood_ = (pct * maxHealth + 50) / 100; // client +0x8658 is replaced, not added to (0x4f7a9f)
        damageFrom_ = sub(e->obj->get("origin").asVector(), c.arg(1).asVector()); // +0x865c..0x8664 = player origin - origin; 0x8668 is left alone
        return Value();
    });
    // setlookattext(name [, subtext]) (0x4f8370): the crosshair name (+0x1b4) and sub line (+0x1b6) of an entity without its own look-at
    // strings (script_model drones); a localized reference keeps just its key; the second string only with a second argument (as
    // setvehiclelookattext, 0x513d4e). Read by the crosshair scan (World::updateCrosshairTarget, 0x534c03).
    vm_.registerBuiltin("setlookattext", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("setlookattext on a non-entity");
        auto text = [](const Value& v) { return std::holds_alternative<LocalizedString>(v.v) ? std::get<LocalizedString>(v.v).key : v.toString(); };
        if (c.argc() > 0) e->obj->set("$lookatname", Value(text(c.arg(0))));
        if (c.argc() > 1) e->obj->set("$lookatsub", Value(text(c.arg(1))));
        return Value();
    });
    // trackscriptstate(state, reason) (0x540280): actor only (0x591798); exactly two arguments, else the usage error (0x5911e8); the
    // old state moves to lastscriptstate (+0x2142), the new one to +0x2140, the reason to +0x2144.
    vm_.registerBuiltin("trackscriptstate", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("not an actor");
        if (c.argc() != 2) throw std::runtime_error("trackScriptState newStateName, reasonForTransition");
        e->lastScriptState = e->scriptState;
        e->scriptState = c.arg(0).toString();
        e->stateChangeReason = c.arg(1).toString();
        return Value();
    });
    for (const char* noop : {"setdefaultdroppitch", "restoredefaultdroppitch"})
        vm_.registerBuiltin(noop, [](CallContext&) { return Value(); });
    // Traces (result keys as used by the shipped scripts and present as strings in the exe: "fraction",
    // "position", "entity", "normal", "surfacetype"). surfacetype: bulletTraceSurfaceType; on a miss the normal is the
    // normalized trace direction (0x4f245f).
    // bullettrace (FUN_004f2230): G_Trace, mask 0x280e831 (0x802831 without characters), locational with no priority
    // map, so characters are boxes.
    vm_.registerBuiltin("bullettrace", [this](CallContext& c) {
        const Vec3 a = c.arg(0).asVector(), b = c.arg(1).asVector();
        int location = 0;
        const TraceResult tr = locationalTrace(a, b, c.arg(2).truthy() ? Contents::BulletMask : Contents::BulletMaskNoCharacters,
                                               entityOf(c.arg(3)), nullptr, location);
        auto arr = std::make_shared<Array>();
        auto put = [&](const char* k, Value v) { arr->set(ArrayKey{true, 0, k}, std::move(v)); };
        put("fraction", Value(tr.fraction));
        put("position", Value(Vec3{tr.endPos[0], tr.endPos[1], tr.endPos[2]}));
        Vec3 n{tr.normal[0], tr.normal[1], tr.normal[2]};
        if (tr.fraction == 1.0f) {
            n = sub(b, a);
            const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (len > 0) n = {n[0] / len, n[1] / len, n[2] / len};
        }
        put("normal", Value(n));
        put("surfacetype", Value(bulletTraceSurfaceType(tr.fraction, tr.surfaceFlags)));
        if (tr.entity >= 0)
            if (Entity* e = entityByNumber(tr.entity)) put("entity", Value(e->obj));
        return Value(arr);
    });
    // getfxvisibility(start, end) (0x4f53b0 → 0x48b090).
    vm_.registerBuiltin("getfxvisibility", [this](CallContext& c) {
        const Vec3 start = c.arg(0).asVector();
        return Value(fxVisibility(start, c.arg(1).asVector()));
    });
    // bullettracepassed (FUN_004f24c0 → 0x4db890): a sight trace with the bullet masks.
    vm_.registerBuiltin("bullettracepassed", [this](CallContext& c) {
        const Entity* ignore = entityOf(c.arg(3));
        return Value(!collision_->sightBlocked(c.arg(0).asVector(), c.arg(1).asVector(), {0, 0, 0}, {0, 0, 0},
                                               c.arg(2).truthy() ? Contents::BulletMask : Contents::BulletMaskNoCharacters,
                                               ignore ? ignore->number : -1));
    });
    // sighttracepassed (FUN_004f2580 → 0x44c3c0): a clear trace is still blocked when the visibility through
    // effects (0x48b090) is below 0.2 (0x592020).
    vm_.registerBuiltin("sighttracepassed", [this](CallContext& c) {
        const Entity* ignore = entityOf(c.arg(3));
        const Vec3 start = c.arg(0).asVector(), end = c.arg(1).asVector();
        const bool blocked = collision_->sightBlocked(start, end, {0, 0, 0}, {0, 0, 0},
                                                      c.arg(2).truthy() ? Contents::SightMask : Contents::SightMaskNoCharacters,
                                                      ignore ? ignore->number : -1);
        const bool ok = !blocked && !(fxVisibility(start, end) < 0.2f);
        if (static const char* log = std::getenv("IW2_SIGHTTRACE_LOG"); log) {
            const Entity* self = entityOf(c.self);
            if (std::atoi(log) < 0 || (self && self->number == std::atoi(log))) {
                const TraceResult tr = collision_->trace(start, end, {0, 0, 0}, {0, 0, 0},
                                                         c.arg(2).truthy() ? Contents::SightMask : Contents::SightMaskNoCharacters,
                                                         ignore ? ignore->number : -1);
                std::fprintf(stderr, "[sighttrace %lld] self %d (%.0f %.0f %.0f) -> (%.0f %.0f %.0f) chars %d ignore %d blocked %d fraction %.3f hit %d -> %d\n",
                             (long long)timeMs_, self ? self->number : -1, start[0], start[1], start[2], end[0], end[1], end[2],
                             int(c.arg(2).truthy()), ignore ? ignore->number : -1, int(blocked), tr.fraction, tr.entity, int(ok));
            }
        }
        return Value(ok);
    });
    vm_.registerBuiltin("physicstrace", [this](CallContext& c) {
        const TraceResult tr = collision_->trace(c.arg(0).asVector(), c.arg(1).asVector(), {0, 0, 0}, {0, 0, 0}, Contents::Solid);
        return Value(Vec3{tr.endPos[0], tr.endPos[1], tr.endPos[2]});
    });
    // dropweapon(weapon, hand, throwSpeed) (0x53da50): hand "left"/"right" picks tag_weapon_left/right, other
    // values no tag; the weapon item is spawned there by 0x5220f0. The throw velocity is applied below (exe-checked);
    // the item falls under G_RunItem (World::runItems).
    vm_.registerBuiltin("dropweapon", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("not an entity");
        const std::string w = lowerStr(c.arg(0).toString());
        if (w.empty() || w == "none" || !weapon(w)) return Value();
        const std::string hand = lowerStr(c.arg(1).toString());
        Vec3 at = e->obj->get("origin").asVector();
        if (hand == "left" || hand == "right") {
            const auto bones = entityBones(*e);
            if (auto it = bones.find(hand == "left" ? "tag_weapon_left" : "tag_weapon_right"); it != bones.end()) at = it->second.position;
        }
        Entity& item = spawnEntity("weapon_" + w);
        item.obj->set("origin", Value(at));
        item.obj->set("angles", e->obj->get("angles"));
        const auto* def = weapon(w);
        if (auto it = def->find("worldmodel"); it != def->end() && !it->second.empty()) item.obj->set("model", Value(it->second));
        // 0x5220f0 → 0x521f70: the item is launched and falls (G_RunItem).
        launchItem(item, *e);
        // A non-player dropper fixes the item's ammunition at drop time (0x5220f0, 0x522185..0x52231f: actorDropAmmo), so the
        // pickup does not resolve it again.
        if (!e->isPlayer) {
            const ItemAmmo a = actorDropAmmo(weaponInt(w, "dropAmmoMin"), weaponInt(w, "dropAmmoMax"), weaponInt(w, "clipSize"), meleeSeed_);
            item.obj->set("$ammoStock", Value(a.stock));
            item.obj->set("$ammoClip", Value(a.clip));
        }
        // 0x53da50 / 0x5220f0: the item starts where a 0x491 trace from the body centre
        // (origin + half the box height) to the hand tag ends (the dropper passes), and flies with dir × throwSpeed, dir =
        // normalize(tag − centre) with 2.0 added to z; throwSpeed 0 gives a zero velocity (it just falls).
        // TODO(spec): [stays: the pose box is not read] the box height is the 72/70 of launchItem (the slide and the 50 ms ease on a hit, 0x5231b2..0x52327f, are in World::runItem).
        if (hand == "left" || hand == "right") {
            const float height = e->isPlayer ? 70.0f : e->isActor ? 72.0f : 0.0f;
            const Vec3 o = e->obj->get("origin").asVector();
            const Vec3 centre{o[0], o[1], o[2] + height * 0.5f};
            const TraceResult st = collision_->trace(centre, at, {-1, -1, -1}, {1, 1, 1}, 0x491, e->number);
            const Vec3 start{st.endPos[0], st.endPos[1], st.endPos[2]};
            item.obj->set("origin", Value(start));
            item.obj->set("$trbase", Value(start));
            const float speed = c.arg(2).isNumber() ? c.arg(2).asFloat() : 0.0f;
            Vec3 d{at[0] - centre[0], at[1] - centre[1], at[2] - centre[2] + 2.0f};
            const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (speed != 0 && dl > 0) d = {d[0] / dl * speed, d[1] / dl * speed, d[2] / dl * speed};
            else d = {0, 0, 0};
            item.obj->set("$trdelta", Value(d));
        }
        return Value(item.obj);
    });
    // issuppressed (0x53e6a0): actor only; true when one of the 4 danger plane slots (actor +0x2050, stride 0x18) is in use
    // (+0x0 time != 0) and not short-lived (+0x14 == 0), i.e. a hostile suppression line is currently held.
    // setstablemissile(bool) (0x4efde0): only eType 9 (actor), 0xc (vehicle) or 1 (player), else the script error "Type should be a
    // sentient or a vehicle" (0x586e80); sets (true) or clears entity flag 0x20000 (+0x128), which G_FireRocket copies to the missile
    // (0x527979) and which keeps it from destabilizing (0x527053).
    vm_.registerBuiltin("setstablemissile", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !(e->isActor || e->isPlayer || e->vehicle)) throw std::runtime_error("Type should be a sentient or a vehicle");
        e->obj->set("$stablemissile", Value(c.arg(0).truthy()));
        return Value();
    });
    // enablegrenadetouchdamage() (0x4f8000): only on a trigger_damage (classname 0x1c7f0ea), else the script error "Currently on
    // supported on damage triggers" (0x58542c); sets +0x128 |= 0x4000, the gate of the grenade path test 0x5297b0.
    vm_.registerBuiltin("enablegrenadetouchdamage", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || e->classname != "trigger_damage") throw std::runtime_error("Currently on supported on damage triggers");
        e->obj->set("$grenadetouchdamage", Value(true));
        return Value();
    });
    vm_.registerBuiltin("issuppressed", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("not an actor");
        const bool s = isSuppressed(*e);
        e->lastSuppressedAnswer = s ? 1 : 0; // read by the fire monitor only
        return Value(s);
    });
    // getclosestenemysqdist (0x53c290): self must be a sentient ("not a sentient", 0x590bd8); the smallest squared distance from self's origin
    // to the origin of an enemy-team sentient (team mask table 0x53c2e7: allies 2, axis 1) that self has a known record of (+0x1784 > 0),
    // skipping notarget (flags & 4, 0x53c37b) and ignoreme (sentient byte +0xc) ones; 1e8 (0x4cbebc20) when there is none.
    vm_.registerBuiltin("getclosestenemysqdist", [this](CallContext& c) {
        Entity* a = entityOf(c.self);
        if (!a || !isSentient(*a)) throw std::runtime_error("not a sentient");
        float best = 1e8f;
        const std::string myTeam = a->obj->get("team").toString(); const std::string other = myTeam == "axis" ? "allies" : myTeam == "allies" ? "axis" : std::string(); // table {0, 2, 1, 0, 0}
        if (!other.empty()) {
            const Vec3 ao = a->obj->get("origin").asVector();
            for (const auto& ep : entities_) {
                Entity& t = *ep;
                if (!isSentient(t) || t.obj->get("team").toString() != other) continue;
                const auto it = a->sentientInfo.find(t.obj.get());
                if (it == a->sentientInfo.end() || it->second.lastKnownMs <= 0) continue;
                if (t.obj->get("$notarget").truthy() || t.obj->get("ignoreme").truthy()) continue;
                const Vec3 d = sub(t.obj->get("origin").asVector(), ao);
                best = std::min(best, dot(d, d));
            }
        }
        return Value(best);
    });
    vm_.registerBuiltin("enablehealthshield", [](CallContext&) { return Value(); });
    vm_.registerBuiltin("setnormalhealth", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (e) {
            const Value mh = e->obj->get("maxhealth");
            const int max = mh.isNumber() ? mh.asInt() : 100;
            e->obj->set("health", Value(int32_t(std::lround(c.arg(0).asFloat() * float(max)))));
        }
        return Value();
    });
    vm_.registerBuiltin("getnormalhealth", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) return Value(0.0f);
        const Value mh = e->obj->get("maxhealth");
        const float max = mh.isNumber() ? mh.asFloat() : 100.0f;
        return Value(e->obj->get("health").asFloat() / std::max(1.0f, max));
    });
}

// Visibility through sight-blocking effects (0x48b090): 1 without blockers or when the points are closer than
// fx_visMinTraceDist (0x617eb0: default 80, range 0..1000, 0x40e544). Otherwise each blocker whose projection on the
// segment lies within it (|t − len/2| ≤ len/2) and whose distance² from the segment is below its radius² multiplies
// the result by its visibility.
float World::fxVisibility(const Vec3& start, const Vec3& end) const {
    if (fxSightBlockers_.empty()) return 1.0f;
    Vec3 dir{end[0] - start[0], end[1] - start[1], end[2] - start[2]};
    const float len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (len != 0.0f)
        for (float& d : dir) d *= 1.0f / len;
    const auto it = cvars.find("fx_visMinTraceDist");
    const float minDist = it != cvars.end() && !it->second.empty() ? float(std::atof(it->second.c_str())) : 80.0f;
    if (len < minDist) return 1.0f;
    const float half = len * 0.5f;
    float vis = 1.0f;
    for (const FxSightBlocker& b : fxSightBlockers_) {
        const float t = (b.origin[0] - start[0]) * dir[0] + (b.origin[1] - start[1]) * dir[1] + (b.origin[2] - start[2]) * dir[2];
        if (std::fabs(t - half) > half) continue;
        const float dx = dir[0] * t + start[0] - b.origin[0], dy = dir[1] * t + start[1] - b.origin[1],
                    dz = dir[2] * t + start[2] - b.origin[2];
        if (dx * dx + dy * dy + dz * dz < b.radiusSq) vis *= b.visibility;
    }
    return vis;
}

} // namespace iw2::game

namespace iw2::game {

// The feedback of one frame's damage (P_DamageFeedback 0x4e7040): count = damage * 100 / maxhealth (at most 127), the
// direction as pitch and yaw bytes (255 / 255 for damage from the world), the event counter advanced.
static void feedbackOf(int blood, int maxHealth, const Vec3& from, bool fromWorld, int& event, int& pitchOut, int& yawOut,
                       int& countOut) {
    countOut = 0;
    if (blood <= 0 || maxHealth <= 0) return;
    if (fromWorld) {
        pitchOut = yawOut = 0xff;
    } else {
        float yaw = std::atan2(from[1], from[0]) * 180.0f / float(M_PI); // vectoangles (0x421b30)
        if (yaw < 0) yaw += 360.0f;
        float pitch = std::atan2(from[2], std::sqrt(from[0] * from[0] + from[1] * from[1])) * 180.0f / float(M_PI);
        pitch = pitch > 0 ? 360.0f - pitch : -pitch;
        pitchOut = int(pitch * 0.7111111283302307f);
        yawOut = int(yaw * 0.7111111283302307f);
    }
    countOut = std::min(127, blood * 100 / maxHealth);
    ++event;
}

void World::mpClientDamageFeedback() {
    if (!mp_) return;
    for (MpClient& cl : mp_->clients) {
        Entity* p = cl.ent;
        if (!p || p == player_ || p->obj->removed) continue;
        if (!isAlive(*p)) {
            cl.damageBlood = 0;
            continue;
        }
        const Value mh = p->obj->get("maxhealth");
        feedbackOf(cl.damageBlood, mh.isNumber() ? mh.asInt() : 100, cl.damageFrom, cl.damageFromWorld, cl.damageEvent,
                   cl.damagePitch, cl.damageYaw, cl.damageCount);
        cl.damageBlood = 0;
        cl.damageFromWorld = false;
    }
}

void World::mpSetRemoteDamageFeedback(int event, int yaw, int pitch, int count) {
    if (!mpRemote_ || event == remoteDamageEvent_) return;
    const bool first = remoteDamageEvent_ < 0;
    remoteDamageEvent_ = event;
    if (first) return; // the first snapshot's counter is no new damage
    damageFeedback_.yaw = yaw;
    damageFeedback_.pitch = pitch;
    damageFeedback_.count = count;
    ++damageFeedback_.event;
}

void World::mpRemoteIdentityChanged(int event) {
    if (!mpRemote_) return;
    remoteDamageEvent_ = event;
    damageFeedbackReset_ = true;
    ++respawnResets_;
}

void World::damageFeedback() {
    if (mpRemote_) return; // a network client's feedback is its snapshots' (mpSetRemoteDamageFeedback): nothing to clear or count here
    if (!player_ || !isAlive(*player_)) return;
    damageFeedback_.count = 0;
    const Value mh = player_->obj->get("maxhealth");
    const int maxHealth = mh.isNumber() ? mh.asInt() : 100;
    if (damageBlood_ <= 0 || maxHealth <= 0) return;
    const int count = std::min(127, damageBlood_ * 100 / maxHealth);
    if (damageFromWorld_) {
        damageFeedback_.pitch = damageFeedback_.yaw = 0xff;
        damageFromWorld_ = false;
    } else {
        const Vec3& d = damageFrom_; // vectoangles (0x421b30)
        float yaw = std::atan2(d[1], d[0]) * 180.0f / float(M_PI);
        if (yaw < 0) yaw += 360.0f;
        float pitch = std::atan2(d[2], std::sqrt(d[0] * d[0] + d[1] * d[1])) * 180.0f / float(M_PI);
        pitch = pitch > 0 ? 360.0f - pitch : -pitch;
        damageFeedback_.pitch = int(pitch * 0.7111111283302307f);
        damageFeedback_.yaw = int(yaw * 0.7111111283302307f);
    }
    damageFeedback_.count = count;
    ++damageFeedback_.event;
    damageBlood_ = 0;
}

} // namespace iw2::game

namespace iw2::game {
std::pair<int, std::string> World::debugBulletLocation(const Vec3& start, const Vec3& end, const Entity* pass) {
    syncEntityClips();
    int loc = 0;
    const TraceResult tr = locationalTrace(start, end, Contents::BulletMask, pass, kHitPriorityDefault, loc);
    return {tr.entity, hitLocationName(loc)};
}
} // namespace iw2::game
