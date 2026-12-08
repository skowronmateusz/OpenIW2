// Third-person multiplayer players: the animation driver on the "multiplayer" tree and the weapon in the hands.
// Implemented from the spec in docs/spec/mp-players.md. The original keeps this state in the client game; this
// offline port keeps it on the server's client entity (its AnimState steps with every other entity in World::frame).

#include "game/mpplayers.h"
#include "game/world.h"
#include "game/axis.h"
#include "game/poseslide.h"
#include "util/log.h"

#include <cctype>
#include <cmath>

namespace iw2::game {

using script::Value;

namespace {

constexpr float kTurretPoseBlendS = 0.1f; // the blend of the turret pose: two 50 ms world frames (the first is stepped at once, the drawn frames between world frames run the rest)
constexpr int kAnimToggleBit = 0x200;  // legsAnim / torsoAnim: started again (MP 0x4f98af, docs/spec/mp-players.md)
constexpr int kAnimEventJumpBack = 4, kAnimEventLand = 5; // the EVENTS numbers of the movement's legs events

int animLengthMs(AnimLibrary& lib, const std::string& name) {
    const assets::XAnim* a = lib.anim(name);
    return a ? int(a->length() * 1000.0f + 0.5f) : 0;
}

} // namespace

const PlayerAnimScript* World::mpAnimScript() {
    if (!mp_) return nullptr;
    MpAnimData& d = mp_->animData;
    if (!d.loaded) {
        d.loaded = true;
        if (const auto bytes = vfs_.read("mp/playeranim.script")) {
            auto s = std::make_unique<PlayerAnimScript>();
            std::string err;
            if (s->parse(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()), &err))
                d.script = std::move(s);
            else
                mp_->prints.push_back("mp/playeranim.script: " + err);
        }
    }
    return d.script.get();
}

// The weapon conditions (playeranimtype, weaponclass) of `weapon` ("" or "none": none).
void World::mpAnimWeapon(PaContext& ctx, const std::string& weapon) {
    ctx.playerAnimType.clear();
    ctx.weaponClass.clear();
    if (weapon.empty() || weapon == "none") return;
    const std::string type = weaponField(weapon, "playerAnimType");
    ctx.playerAnimType = type.empty() ? "none" : type;
    ctx.weaponClass = weaponField(weapon, "weaponClass");
    for (char& c : ctx.playerAnimType) c = char(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : ctx.weaponClass) c = char(std::tolower(static_cast<unsigned char>(c)));
}

PaContext World::mpAnimContext(int client) {
    MpClient& cl = mp_->clients[size_t(client)];
    PaContext ctx;
    // The weapon the conditions read: the offhand grenade while the client holds one (MP server 0x80ebd22: the offhand
    // weapon while the player state's offhand flag 0x10 is set), else the weapon in hand (docs/spec/mp-players.md "Grenade throws").
    std::string weapon = cl.ent ? cl.ent->obj->get("$weapon").toString() : std::string();
    if (!cl.animInput.offhand.empty()) weapon = cl.animInput.offhand;
    mpAnimWeapon(ctx, weapon);
    PaMovement mv = cl.animInput.move;
    if (!cl.animInput.valid && cl.ent) { // no mover filled the input: the entity's velocity, standing, forward
        mv = PaMovement{};
        mv.xySpeed = std::sqrt(cl.ent->velocity[0] * cl.ent->velocity[0] + cl.ent->velocity[1] * cl.ent->velocity[1]);
        mv.forwardMove = mv.xySpeed > 0 ? 1.0f : 0.0f;
    }
    mv.damageTimerMs = cl.damageTimerMs;
    mv.damageDurationMs = cl.damageDurationMs;
    mv.stumbleTimeMs = int(cvarFloat("player_dmgtimer_stumbleTime", 500.0f));
    mv.flinchYaw = cl.flinchYaw;
    // Ladder and mantle (docs/spec/mp-players.md "Ladder and mantle move types"). The server's clients: from the recorded
    // view state their mover fills every move. A network client's puppet: the animation the server sends in legsAnim.
    // On a map turret the movement does not run, so neither does the mantle move that plays the mantle types (MP 0x80de260
    // is called from the move): the turret rule of the footsteps step decides. The recorded climb or mantle of the move
    // before the client got on (a jump into a mantle with the use press of the same command) is stale there.
    const bool mountedNow = mpTurretOf(client) != nullptr;
    if (!mpRemote_ && !mountedNow) {
        mv.climb = cl.view.climb;
        if (cl.view.mantling)
            if (const MantleAnims* m = mpMantleAnims()) {
                PlayerState ps;
                ps.mantling = true;
                ps.mantleTrans = cl.view.mantleTrans;
                ps.mantleTimeMs = cl.view.mantleTimeMs;
                mv.mantleAnim = mantleAnimIndex(ps, *m);
            }
        ctx.holdMoveType = cl.view.climb != 0 && cl.view.climbHold;
    }
    ctx.moveType = paMoveType(mv);
    if (const int serverNode = cl.animInput.serverLegsNode & ~kAnimToggleBit; mpRemote_ && serverNode > 0)
        if (const PlayerAnimScript* script = mpAnimScript())
            if (const AnimTree* tree = animLib_.tree("multiplayer"); tree && size_t(serverNode) < tree->nodes().size()) {
                // The climb or mantle move type whose animation the server plays (the one the entity state names).
                const std::string& anim = tree->nodes()[size_t(serverNode)].name;
                static const char* const kTypes[] = {"climbup", "climbdown", "mantle_up_57", "mantle_up_51", "mantle_up_45", "mantle_up_39",
                                                     "mantle_up_33", "mantle_up_27", "mantle_up_21", "mantle_over_high", "mantle_over_mid",
                                                     "mantle_over_low"};
                for (const char* t : kTypes) {
                    PaContext probe = ctx;
                    probe.moveType = t;
                    const PaItem* it = script->animation(t, probe);
                    bool plays = false;
                    for (const PaCommand& c : it ? it->commands : std::vector<PaCommand>{})
                        for (const PaPart& p : c.parts) plays |= p.body != PaBody::Torso && p.anim == anim;
                    if (plays) {
                        ctx.moveType = t;
                        break;
                    }
                }
            }
    ctx.strafing = paStrafing(mv);
    ctx.weaponPosition = cl.animInput.ads ? "ads" : "hip";
    // On a map turret (lnxded 0x80d9afc..0x80d9b5d: condition mounted from eFlags 0x300) and the attack held (condition
    // firing from the command's attack button, 0x80d9b9f..0x80d9bfb); a puppet from its entity state.
    ctx.mounted = mountedNow;
    ctx.firing = mpRemote_ ? cl.animInput.remoteFiring : (mpClientButtons(client) & 1u) != 0;
    return ctx;
}

int World::mpPlayCommand(Entity& e, const PaItem& item, bool restart, bool forced) {
    if (item.commands.empty() || !e.anim) return -1;
    MpAnimData& d = mp_->animData;
    d.seed = d.seed * 1103515245u + 12345u;
    return mpPlayPaCommand(e, item.commands[size_t((d.seed >> 16) % item.commands.size())], restart, forced);
}

int World::mpPlayPaCommand(Entity& e, const PaCommand& cmd, bool restart, bool forced) {
    if (!e.anim) return -1;
    MpPlayerAnim* st = nullptr;
    if (const int c = mpClientOf(e); c >= 0) st = &mp_->clients[size_t(c)].anim;
    return playPaCommand(*e.anim, animLib_, st, cmd, restart, timeMs(), forced);
}

int paBlendMs(int lerpMs, bool hasNew, bool newMoves, bool oldMoves, int stanceLeftMs) {
    int base = hasNew ? lerpMs : 200, floor = -1;
    if (!hasNew || lerpMs <= 0) floor = hasNew && newMoves ? 120 : oldMoves ? 250 : 170;
    floor = std::max(floor, stanceLeftMs);
    return std::max(base, floor);
}

void paTorsoWeights(AnimState& anim, bool torsoPlays, float blendS) {
    const AnimTree& tree = anim.tree();
    const int torso = tree.find("torso"), legs = tree.find("legs");
    AnimState::SetArgs a;
    a.blendTime = blendS;
    if (legs > 0) {
        a.weight = torsoPlays ? 0.01f : 1.0f;
        anim.set(legs, a);
    }
    if (torso <= 0) return;
    if (torsoPlays) {
        a.weight = 1.0f;
        anim.set(torso, a);
    } else {
        anim.clear(torso, blendS);
    }
}

namespace {

int stanceLeftMs(const MpPlayerAnim* st, int64_t now) { return st ? int(std::clamp<int64_t>(st->stanceBlendUntilMs - now, 0, 400)) : 0; }
bool nodeMoves(AnimLibrary& lib, const AnimTree& tree, int node) { return node > 0 && animNodeMoveSpeed(lib, &tree, node) != 0.0f; }

} // namespace

void paEndTorso(AnimState& anim, AnimLibrary& lib, MpPlayerAnim& st, int64_t now) {
    const bool oldMoves = st.torsoActive && nodeMoves(lib, anim.tree(), st.torsoNode);
    paTorsoWeights(anim, false, float(paBlendMs(-1, false, false, oldMoves, stanceLeftMs(&st, now))) / 1000.0f);
    st.torsoActive = false;
}

int playPaCommand(AnimState& anim, AnimLibrary& lib, MpPlayerAnim* st, const PaCommand& cmd, bool restart, int64_t now, bool forced) {
    const AnimTree& tree = anim.tree();
    int duration = cmd.durationMs;
    for (const PaPart& p : cmd.parts) {
        const int n = tree.find(p.anim);
        if (n < 0) continue; // a name the tree lacks plays nothing
        const bool torsoPart = p.body == PaBody::Torso;
        // The torso takes nothing unforced while its hold has more than 49 ms left (MP server 0x80d91e4..0x80d91f6).
        const bool torsoFree = !st || forced || now + 49 >= st->torsoHeldUntilMs;
        if (torsoPart && !torsoFree) continue;
        // The part's blend time (MP 0x4f9850): the legs' first animation comes at once; a change of the legs' stance groups
        // starts the 400 ms of the stance change, which both parts' blends then last at least.
        int blendMs = cmd.blendMs;
        if (!torsoPart && st) {
            if (p.stance != st->legsStance) st->stanceBlendUntilMs = now + 400;
            st->legsStance = p.stance;
        }
        if (blendMs < 0) {
            const int old = !st ? 0 : torsoPart ? (st->torsoActive ? st->torsoNode : 0) : st->legsNode;
            blendMs = !torsoPart && st && st->legsNode == 0 ? 0 : paBlendMs(p.blendMs, true, nodeMoves(lib, tree, n), nodeMoves(lib, tree, old), stanceLeftMs(st, now));
        }
        const float blend = float(blendMs) / 1000.0f;
        AnimState::SetArgs a;
        a.blendTime = blend;
        a.knob = true;
        a.restart = restart;
        anim.set(n, a);
        const int len = duration >= 0 ? duration : animLengthMs(lib, p.anim);
        if (!torsoPart && st) st->legsNode = n, st->legsTurretAnim = cmd.turretAnim, st->legsBlendMs = blendMs;
        if (torsoPart) {
            paTorsoWeights(anim, true, blend);
            if (st) st->torsoHeldUntilMs = now + len + kPaHoldPadMs, st->torsoActive = true, st->torsoNode = n;
        } else if (p.body == PaBody::Both && torsoFree) {
            // The torso part goes to no animation (nothing to do when it has none); an event's command holds it there for
            // the duration (0x80d91d3..0x80d9241).
            if (!st) paTorsoWeights(anim, false, float(paBlendMs(-1, false, false, false, 0)) / 1000.0f);
            else {
                if (st->torsoActive) paEndTorso(anim, lib, *st, now);
                if (restart) st->torsoHeldUntilMs = now + len + kPaHoldPadMs;
            }
        }
        if (duration < 0) duration = len;
    }
    return duration;
}

bool paTorsoWaits(const PaItem& item, const MpPlayerAnim& st, int64_t now) {
    if (now + 49 >= st.torsoHeldUntilMs) return false;
    bool any = false;
    for (const auto& c : item.commands)
        for (const auto& p : c.parts) {
            if (p.body != PaBody::Torso) return false;
            any = true;
        }
    return any;
}

bool paEventAllowed(const PaItem& item, const MpPlayerAnim& st, int64_t now, bool forced) {
    bool legs = false, torsoPart = false;
    for (const auto& c : item.commands)
        for (const auto& p : c.parts) (p.body == PaBody::Torso ? torsoPart : legs) = true;
    return forced || !((legs && now + 49 < st.legsHeldUntilMs) || (torsoPart && now + 49 < st.torsoHeldUntilMs));
}

int World::mpTurretPoseNode(int client) const {
    if (!mp_ || client < 0 || size_t(client) >= mp_->clients.size()) return 0;
    const MpPlayerAnim& st = mp_->clients[size_t(client)].anim;
    return st.legsTurretAnim ? st.legsNode : 0;
}

Entity* World::mpTurretOf(int client) {
    if (!mp_ || client < 0 || size_t(client) >= mp_->clients.size()) return nullptr;
    if (!mpRemote_) {
        uint32_t bits = 0;
        int lock = 0;
        return const_cast<Entity*>(mpClientTurretUse(client, bits, lock));
    }
    const int index = mp_->clients[size_t(client)].animInput.remoteTurretMapIndex;
    if (index <= 0) return nullptr;
    for (const auto& e : entities_)
        if (e->mapIndex == index && e->turret && !e->obj->removed) return e.get();
    return nullptr;
}

// tag_weapon of a turret's model with its bone controls (MP 0x4ccd00 / 0x50f470): its place in the turret model's space and its
// yaw (atan2 of its forward axis). False without the tag (0x4dbf1c: no pose).
bool World::turretTagWeapon(Entity& t, std::array<float, 3>& pos, float& yaw) {
    const auto models = entityModels(t);
    if (models.empty()) return false;
    const HitBoxModel& m = models.front();
    for (size_t i = 0; i < m.parts->bones.size(); ++i) {
        std::string n = m.parts->bones[i].name;
        for (char& ch : n) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if (n != "tag_weapon") continue;
        const std::array<float, 3> fwd = assets::rotate(m.rotation[i], {1.0f, 0.0f, 0.0f});
        yaw = (fwd[0] == 0.0f && fwd[1] == 0.0f) ? 0.0f : std::atan2(fwd[1], fwd[0]) * 180.0f / 3.14159274f;
        pos = m.position[i];
        return true;
    }
    return false;
}

// The place of a client on a turret (docs/spec/mp-players.md "On a turret", "The gunner's place"): the delta of the turret
// animation node at its weights, turned by the tag yaw, plus tag_weapon's x and y; the client's own height in the turret's
// frame; the yaw is the delta's plus the tag's; all in the turret's frame. The server (MP 0x51c53c..0x51c6e6) then sets the
// client on the ground: a point trace from its eye height down to 60 below; the client's drawing (MP 0x4dc567..0x4dc6bb)
// instead keeps the body from going below the turret's height through the world. False when nothing is posed.
bool World::mpTurretPlace(Entity& e, Entity& t, int top, bool server, float viewHeight, Vec3& origin, Vec3& angles) {
    if (!e.anim || !t.turret || top <= 0 || size_t(top) >= e.anim->tree().nodes().size()) return false;
    std::array<float, 3> tagPos{};
    float tagYaw = 0.0f;
    if (!turretTagWeapon(t, tagPos, tagYaw)) return false;
    const Value tov = t.obj->get("origin"), tav = t.obj->get("angles"), eov = e.obj->get("origin");
    if (!tov.isVector() || !eov.isVector()) return false;
    const Vec3 tOrigin = tov.asVector();
    const Axis tAxis = anglesAxis(tav.isVector() ? tav.asVector() : Vec3{0, 0, 0});
    float qz = 0.0f, qw = 1.0f;
    std::array<float, 3> trans{0, 0, 0};
    e.anim->nodeDelta(top, qz, qw, trans); // 0x4dc576 / 0x51c54b
    const float r = tagYaw * 0.0174532924f, c = std::cos(r), s = std::sin(r); // 0x429190
    const Vec3 local{c * trans[0] - s * trans[1] + tagPos[0], s * trans[0] + c * trans[1] + tagPos[1],
                     axisLocal(tOrigin, tAxis, eov.asVector())[2]};
    Vec3 pos = axisApply(tOrigin, tAxis, local);
    angles = axisAngles(axisMul(yawAxis(pose::deltaYaw(qz, qw) + tagYaw), tAxis));
    if (collision_) {
        // openiw2: the server's trace leaves out the client bodies (0x2000000; 0x810011 is the original's own body-less clip
        // mask, see pmove.cpp kProneMask). The original's mask 0x2810011 stops on a client standing in the gunner's place
        // (the place slides with the gun's yaw without a test of room, and a client that starts a move inside the gunner's
        // box walks through it, 0x507b00); the gunner was set on that client's head, rode up with its jump and, once it
        // had left, hung there for good: nothing is within 60 below (docs/spec/mp-players.md "The gunner's place").
        const uint32_t mask = server ? 0x810011u : 0x2810011u;
        const Vec3 start = server ? Vec3{pos[0], pos[1], pos[2] + viewHeight} : Vec3{pos[0], pos[1], tOrigin[2]};
        const Vec3 end = server ? Vec3{pos[0], pos[1], pos[2] - 60.0f} : pos;
        const TraceResult tr = collision_->trace(start, end, {0, 0, 0}, {0, 0, 0}, mask, e.number);
        if (tr.fraction < 1.0f) pos[2] = start[2] + (end[2] - start[2]) * tr.fraction;
    }
    origin = pos;
    return true;
}

// The pose of a client on a turret (MP 0x4dbe60, docs/spec/mp-players.md "On a turret"): the probe of the single-player
// gunner pose step over the height children of the turret animation node and their turret-yaw grandchildren, without
// the actor's pitch bound.
void World::mpTurretPose(Entity& e, Entity& t, int top) {
    if (!e.anim || !t.turret || top <= 0) return;
    AnimState& an = *e.anim;
    const auto& nodes = an.tree().nodes();
    if (size_t(top) >= nodes.size() || nodes[size_t(top)].children.empty()) return;
    std::array<float, 3> tagPos{};
    float tagYaw = 0.0f;
    if (!turretTagWeapon(t, tagPos, tagYaw)) return;
    const float rotInc = weaponFloat(t.turret->weapon, "animHorRotateInc"); // turret weapon +0x564
    const Value tov = t.obj->get("origin"), tav = t.obj->get("angles"), eov = e.obj->get("origin");
    if (!tov.isVector() || !eov.isVector()) return;
    const Axis tAxis = anglesAxis(tav.isVector() ? tav.asVector() : Vec3{0, 0, 0});
    const float h = axisLocal(tov.asVector(), tAxis, eov.asVector())[2] - tagPos[2];
    auto setNode = [&](int n, float goal, float blendTime) {
        AnimState::SetArgs a;
        a.weight = goal;
        a.blendTime = blendTime;
        an.set(n, a);
    };
    // The weights the nodes under the turret node had before the probe zeroed them.
    std::vector<std::pair<int, float>> before;
    {
        std::vector<int> stack(nodes[size_t(top)].children.begin(), nodes[size_t(top)].children.end());
        while (!stack.empty()) {
            const int n = stack.back();
            stack.pop_back();
            before.emplace_back(n, an.nodeStates()[size_t(n)].weight);
            for (const int c : nodes[size_t(n)].children) stack.push_back(c);
        }
    }
    auto rateSet = [&](int n, float goal) { setNode(n, goal < 0.001f ? 0.0f : goal, 0.0f); };
    auto exeChild = [&](int n, int j) { // the exe's child order is the reverse of the file's (docs/spec/animtree.md)
        const auto& c = nodes[size_t(n)].children;
        return c[c.size() - 1 - size_t(j)];
    };
    an.clearChildren(top, 0.0f);
    const int count = int(nodes[size_t(top)].children.size());
    int i = 0, child = 0, k = 0, prevK = 0;
    float frac = 0.0f, prevFrac = 0.0f, z = 0.0f, prevZ = 0.0f, qz = 0.0f, qw = 1.0f;
    std::array<float, 3> trans{0, 0, 0};
    for (; i < count; ++i) {
        child = exeChild(top, i);
        setNode(child, 1.0f, 1.0f);
        const int gc = int(nodes[size_t(child)].children.size());
        if (gc == 0) return;
        float f = float(gc) * 0.5f - (rotInc != 0.0f ? tagYaw / rotInc : 0.0f);
        if (f < 0.0f) f = 0.0f;
        else if (!(f < float(gc - 1))) f = float(gc - 1);
        k = int(f);
        frac = f - float(k);
        setNode(exeChild(child, k), 1.0f - frac < 0.001f ? 0.0f : 1.0f - frac, 1.0f);
        if (frac != 0.0f) setNode(exeChild(child, k + 1), frac < 0.001f ? 0.0f : frac, 1.0f);
        an.nodeDelta(child, qz, qw, trans);
        z = trans[2];
        if (!(z < h)) break;
        prevZ = z;
        prevK = k;
        prevFrac = frac;
    }
    an.clearChildren(top, 0.0f);
    rateSet(exeChild(child, k), 1.0f - frac);
    if (frac != 0.0f) rateSet(exeChild(child, k + 1), frac);
    if (i != 0 && i != count) {
        const float tw = (h - prevZ) / (z - prevZ);
        rateSet(child, tw);
        const int prevChild = exeChild(top, i - 1);
        rateSet(prevChild, 1.0f - tw);
        rateSet(exeChild(prevChild, prevK), 1.0f - prevFrac);
        if (prevFrac != 0.0f) rateSet(exeChild(prevChild, prevK + 1), prevFrac);
    } else {
        rateSet(child, 1.0f); // 0x4dc502..0x4dc55f
    }
    // The goals are set; the weights start from where they were and reach the goals in one world frame (docs/spec/mp-players.md
    // "On a turret"). Left at the probe's zero they started again from nothing every frame, and the mix of the sibling
    // animations the body was drawn with swung with the frame (see the spec).
    for (const auto& [n, w] : before) {
        AnimNodeState& s = an.nodeStates()[size_t(n)];
        const float goal = s.goalWeight;
        s.weight = w == 0.0f && goal != 0.0f ? goal * 0.001f : w;
        s.blendLeft = s.weight != goal ? kTurretPoseBlendS : 0.0f;
    }
}

bool World::mpPlayerDrawn(const Entity& e) const {
    if (!mp_ || !e.isPlayer || (&e == player_ && !killcamSwapped_)) return false; // the killcam draws the local body too
    const int c = mpClientOf(e);
    if (c < 0 || mp_->clients[size_t(c)].state != MpClientState::Active) return false;
    // The client the local spectator follows is the view itself (its state replaces the spectator's, docs/spec/mp-spectate.md).
    if (c == mpFollowing(mp_->localClient)) return false;
    return e.obj->get("sessionstate").toString() == "playing";
}

std::string World::mpPlayerWeaponModel(const Entity& e) const {
    if (!mp_) return {};
    const int c = mpClientOf(e);
    return c < 0 ? std::string() : mp_->clients[size_t(c)].anim.weaponModel;
}

void World::mpPlayersFrame() {
    const PlayerAnimScript* script = mpAnimScript();
    const AnimTree* tree = animLib_.tree("multiplayer");
    if (!script || !tree) return;
    const int64_t now = timeMs();
    for (size_t ci = 0; ci < mp_->clients.size(); ++ci) {
        MpClient& cl = mp_->clients[ci];
        Entity* e = cl.ent;
        if (cl.state != MpClientState::Active || !e) continue; // the local client too: its body is drawn in the killcam
        MpPlayerAnim& st = cl.anim;
        if (e->obj->get("sessionstate").toString() != "playing") {
            st.legsItem = nullptr; // a new life starts from its move-type animation
            st.legsNode = st.torsoNode = st.eventLegsNode = st.serverLegsPlayed = 0;
            st.moveType.clear();
            st.rateSampled = false;
            st.legsHeldUntilMs = st.torsoHeldUntilMs = st.stanceBlendUntilMs = st.throwUntilMs = st.throwSwingUntilMs = 0;
            st.legsStance = 0;
            cl.animInput = MpPlayerInput{};
            cl.damageTimerMs = 0;
            continue;
        }
        cl.damageTimerMs = std::max(cl.damageTimerMs - 50, 0); // decays one server frame (ps+0x90 in the move, 0x80e2700)
        if (!e->anim || &e->anim->tree() != tree) {
            e->anim = std::make_unique<AnimState>(*tree, animLib_);
            st.legsItem = nullptr;
        }
        const std::string weapon = e->obj->get("$weapon").toString();
        st.weaponModel = weapon.empty() || weapon == "none" ? std::string() : weaponField(weapon, "worldModel");
        if (e == player_) cl.animInput.ads = playerCmd_.adsFrac >= 0.5f; // the local client's aim (its body is drawn in the killcam)
        // The grenade is held while the weapon state machine is in its offhand states (12..16); a hold it left without a throw
        // (a cancelled throw) ends there. A network client's puppet keeps it until the throw event or the death.
        if (!mpRemote_ && !(cl.view.weaponState >= 12 && cl.view.weaponState <= 16)) cl.animInput.offhand.clear();
        PaContext ctx = mpAnimContext(int(ci));
        // On a turret the body is built without the hand weapon (MP 0x4fb266..0x4fb273: entity state weapon unused with
        // eFlags 0x300).
        if (ctx.mounted) st.weaponModel.clear();
        // The footsteps step chooses no move type just after a jump on a ladder, nor in the air while neither climbing nor
        // mantling (lnxded 0x80e58e9..0x80e58f8, 0x80e5a26..0x80e5a34): the animation that plays goes on. A network client's
        // puppet gets that from the server's legsAnim instead.
        // On a map turret the step chooses the stance's idle before it looks at the ground at all (lnxded 0x80e57ff, ahead
        // of the air test 0x80e58b8): a client that left the ground in the frame it got on (a jump with the use press) plays
        // the turret animation like any other, and is then put at the gun by its pose ("The gunner's place").
        const bool airborne = !mpRemote_ && !ctx.mounted && cl.animInput.onGround == 0 && cl.view.climb == 0 && !cl.view.mantling;
        const bool hold = !st.moveType.empty() && (ctx.holdMoveType || airborne);
        if (hold) ctx.moveType = st.moveType;
        // The conditions the step stores (lnxded 0x80d958f): the move type only when one of its items matches; nothing
        // while the step chooses no move type. The death event reads them (World::mpDeathAnim).
        if (!hold) {
            st.condStrafing = ctx.strafing;
            if (script->animation(ctx.moveType, ctx)) st.condMoveType = ctx.moveType;
        }
        // Events of this frame (docs/spec/mp-players.md, "Events"). An unforced one is refused while the legs or the torso
        // it plays on are held for more than 49 ms (0x80d90d6).
        int eventMs = -1; // the duration of the last event command played
        auto event = [&](const char* name, const PaContext& ec, bool forced) -> bool {
            eventMs = -1;
            const PaItem* it = script->event(name, ec);
            if (!it) return false;
            bool legs = false;
            for (const auto& c : it->commands)
                for (const auto& p : c.parts) legs |= p.body != PaBody::Torso;
            if (!paEventAllowed(*it, st, now, forced)) return false;
            if (static const bool rt = std::getenv("IW2_REMOTE_TRACE") != nullptr; rt) // debug: the event's animations (docs/debug-flags.md)
                for (const auto& c : it->commands)
                    for (const auto& p : c.parts)
                        log::tracef("remote", "remotetrace t=%lld client=%zu animevent=%s body=%d anim=%s\n", (long long)now, ci, name, int(p.body), p.anim.c_str());
            const int d = mpPlayCommand(*e, *it, true, forced);
            eventMs = d;
            // An event's animation on the legs replaces the jump or landing animation the other clients were sent (the jump
            // and land events set theirs after this).
            if (legs) st.legsHeldUntilMs = now + std::max(d, 0) + kPaHoldPadMs, st.legsItem = nullptr, st.eventLegsNode = 0;
            return legs;
        };
        // The movement's jump or landing (docs/spec/mp-players.md "Jumps and landings"): called inside the move, so the
        // conditions see the move type of the previous step. Its legs animation is sent to the other clients until a move
        // type is chosen again.
        if (const int ev = cl.animInput.legsEvent; ev != 0) {
            PaContext ec = ctx;
            if (!st.moveType.empty()) ec.moveType = st.moveType;
            if (event(ev == kAnimEventJumpBack ? "jumpbk" : ev == kAnimEventLand ? "land" : "jump", ec, cl.animInput.legsEventForced)) {
                st.eventLegsNode = st.legsNode;
                st.legsToggle ^= kAnimToggleBit;
            }
            cl.animInput.legsEvent = 0;
            cl.animInput.legsEventForced = false;
        }
        st.moveType = ctx.moveType;
        if (cl.animInput.reloaded) event("reload", ctx, true);
        if (cl.animInput.fired) {
            ctx.firing = true;
            event("fireweapon", ctx, true);
        }
        // A grenade throw (MP server 0x80efb12: the offhand flag set, then the fireweapon event, forced): the grenade's
        // fireweapon item (the throw animations of mp/playeranim.script).
        if (!cl.animInput.thrown.empty()) {
            PaContext ec = ctx;
            mpAnimWeapon(ec, cl.animInput.thrown);
            ec.firing = true;
            const bool onLegs = event("fireweapon", ec, true);
            if (eventMs > 0) st.throwUntilMs = now + eventMs, st.throwSwingUntilMs = now + eventMs * 3 / 5, st.throwOnLegs = onLegs;
            cl.animInput.thrown.clear();
        }
        if (cl.animInput.shocked) event("shellshock", ctx, true);
        cl.animInput.fired = cl.animInput.reloaded = cl.animInput.shocked = false;
        // The torso falls back to the legs' animation when its hold ends.
        if (st.torsoActive && now >= st.torsoHeldUntilMs) paEndTorso(*e->anim, animLib_, st, now);
        // A puppet whose server sends a legs animation that is no climb or mantle (a jump, a landing): played as it is,
        // started again when the number or its toggle bit changes; no move type meanwhile.
        const int serverLegs = mpRemote_ && (cl.animInput.serverLegsNode & ~kAnimToggleBit) > 0 && !paServerOnlyMoveType(ctx.moveType)
                                   ? cl.animInput.serverLegsNode : 0;
        if (serverLegs != 0) {
            if (serverLegs != st.serverLegsPlayed) {
                const int node = serverLegs & ~kAnimToggleBit;
                if (size_t(node) < tree->nodes().size()) {
                    PaCommand cmd;
                    PaPart part{PaBody::Legs, tree->nodes()[size_t(node)].name};
                    if (const PaCommand* c = script->legsCommand(part.anim, {"jump", "jumpbk", "land"}))
                        for (const PaPart& p : c->parts)
                            if (p.anim == part.anim) part = p;
                    cmd.parts.push_back(part);
                    mpPlayPaCommand(*e, cmd, true);
                }
                st.serverLegsPlayed = serverLegs;
                st.legsItem = nullptr;
            }
        } else {
            st.serverLegsPlayed = 0;
            // The move type's animation, re-chosen when its item changes; not while the step chooses nothing.
            // A move-type animation waits for the legs' hold to run out to its last 49 ms (0x80d913f).
            if (!hold && now + 49 >= st.legsHeldUntilMs) {
                const PaItem* it = script->animation(ctx.moveType, ctx);
                // An item of torso commands only (a flinch) waits for the torso's hold (docs/spec/mp-players.md "Events").
                if (it && it != st.legsItem && !paTorsoWaits(*it, st, now)) {
                    mpPlayCommand(*e, *it, false);
                    st.legsItem = it;
                    st.eventLegsNode = 0;
                }
            }
        }
        // A turret animation (a command with `turretanim`) on the legs of a client on a turret: its pose from the turret
        // (MP 0x4dc789..0x4dc797 -> 0x4dbe60, which needs the legs animation's turret flag 4, 0x4dbec1, that the parser sets
        // for the `turretanim` modifier, 0x4f812c..0x4f8155).
        if (ctx.mounted && st.legsTurretAnim)
            if (Entity* t = mpTurretOf(int(ci))) {
                mpTurretPose(*e, *t, st.legsNode);
                // The posed body faces as its pose does (MP 0x4dc6e6, the server 0x51c6e6); the server's place is the turret
                // think's (World::thinkPlayerTurret). A network client's puppet keeps the place and the angles of its entity
                // state in every drawn frame: they are the server's pose place (the same rule, run in its turret think), and
                // placed here as well, once per world frame from this client's own pose, the body jumped between the two
                // while they differed (docs/spec/mp-players.md "The gunner's place").
                Vec3 o{}, a{};
                if (!mpRemote_ && mpTurretPlace(*e, *t, st.legsNode, false, 0.0f, o, a)) e->obj->set("angles", Value(a));
            }
        // The animation rate from the movement (docs/spec/mp-players.md "Animation rate from the movement", MP 0x4f9d80):
        // the legs' and the torso's animation play at the body's speed over the animation's move speed, sampled once per
        // world frame.
        if (const Value ov = e->obj->get("origin"); ov.isVector() && (!st.rateSampled || now != st.rateSampleMs)) {
            const Vec3 o = ov.asVector();
            const float dtS = st.rateSampled ? float(now - st.rateSampleMs) * 0.001f : 0.0f;
            const float dx = o[0] - st.rateSampleOrigin[0], dy = o[1] - st.rateSampleOrigin[1], dz = o[2] - st.rateSampleOrigin[2];
            for (const int n : {st.legsNode, st.torsoActive ? st.torsoNode : 0}) {
                if (n <= 0 || size_t(n) >= e->anim->nodeStates().size()) continue;
                const float moveSpeed = mpAnimMoveSpeed(n);
                float rate = 1.0f;
                if (moveSpeed > 0 && dtS > 0) {
                    const bool ladder = script->ladderAnimation(tree->nodes()[size_t(n)].name);
                    const float dist = ladder ? std::fabs(dz) : std::sqrt(dx * dx + dy * dy + dz * dz);
                    rate = paMoveRate(dist / dtS / moveSpeed, moveSpeed, ladder);
                }
                e->anim->nodeStates()[size_t(n)].rate = rate;
            }
            st.rateSampled = true;
            st.rateSampleMs = now;
            st.rateSampleOrigin = {o[0], o[1], o[2]};
        }
        // debug: every change of a client's legs and torso animation, and a throw animation's progress (docs/debug-flags.md)
        if (static const bool at = std::getenv("IW2_ANIM_TRACE") != nullptr; at) {
            static std::map<size_t, std::pair<int, int>> last;
            auto nm = [&](int n) { return n > 0 && size_t(n) < tree->nodes().size() ? tree->nodes()[size_t(n)].name.c_str() : "-"; };
            const int tn = st.torsoActive ? st.torsoNode : 0;
            auto& [ll, lt] = last[ci];
            if (ll != st.legsNode || lt != tn) {
                log::tracef("remote", "animtrace t=%lld client=%zu legs=%s torso=%s legsHold=%lld torsoHold=%lld move=%s weapon=%s offhand=%s\n",
                            (long long)now, ci, nm(st.legsNode), nm(tn), (long long)std::max<int64_t>(st.legsHeldUntilMs - now, 0),
                            (long long)std::max<int64_t>(st.torsoHeldUntilMs - now, 0), st.moveType.c_str(), weapon.c_str(), cl.animInput.offhand.c_str());
                ll = st.legsNode, lt = tn;
            }
            for (const int n : {st.legsNode, tn})
                if (n > 0 && size_t(n) < e->anim->nodeStates().size() && tree->nodes()[size_t(n)].name.find("grenade_throw") != std::string::npos) {
                    const AnimNodeState& ns = e->anim->nodeStates()[size_t(n)];
                    const int torsoNode = tree->find("torso"), legsNode = tree->find("legs");
                    log::tracef("remote", "animtrace t=%lld client=%zu throw=%s time=%.3f rate=%.2f weight=%.2f goal=%.2f torsonode=%.3f legsnode=%.3f\n",
                                (long long)now, ci, nm(n), double(ns.time), double(ns.rate), double(ns.weight), double(ns.goalWeight),
                                torsoNode > 0 ? double(e->anim->weight(torsoNode)) : 0.0, legsNode > 0 ? double(e->anim->weight(legsNode)) : 0.0);
                }
        }
    }
}

float animNodeMoveSpeed(AnimLibrary& lib, const AnimTree* tree, int node) {
    float speed = 0.0f;
    if (tree && node > 0 && size_t(node) < tree->nodes().size() && tree->nodes()[size_t(node)].children.empty())
        if (const assets::XAnim* a = lib.anim(tree->nodes()[size_t(node)].name); a && a->length() > 0 && !a->deltaTrans.keys.empty()) {
            const int keys = a->keyCount();
            const auto p0 = assets::sampleTrans(a->deltaTrans, 0.0f, keys), p1 = assets::sampleTrans(a->deltaTrans, float(keys - 1), keys);
            const float d0 = p1[0] - p0[0], d1 = p1[1] - p0[1], d2 = p1[2] - p0[2];
            speed = std::sqrt(d0 * d0 + d1 * d1 + d2 * d2) / a->length();
        }
    return speed;
}

float World::mpAnimMoveSpeed(int node) {
    if (!mp_) return 0.0f;
    auto& cache = mp_->animData.moveSpeed;
    if (const auto it = cache.find(node); it != cache.end()) return it->second;
    const float speed = animNodeMoveSpeed(animLib_, animLib_.tree("multiplayer"), node);
    cache[node] = speed;
    return speed;
}

} // namespace iw2::game

namespace iw2::game {

int World::mpDeathAnim(Entity& e) {
    const int c = mpClientOf(e);
    const PlayerAnimScript* script = mpAnimScript();
    if (c < 0 || !script) return -1;
    MpPlayerAnim& st = mp_->clients[size_t(c)].anim;
    st.deathAnim.clear();
    // The death matches the conditions stored by the last footsteps step (0x80d96ee -> 0x80d9068 with the client
    // number), so the fatal hit's damage timer (a stumble or flinch type) does not change the move type it sees.
    PaContext ctx = mpAnimContext(c);
    if (!st.condMoveType.empty()) ctx.moveType = st.condMoveType;
    if (!st.condStrafing.empty()) ctx.strafing = st.condStrafing;
    const PaItem* it = script->event("death", ctx);
    if (!it || it->commands.empty()) return -1;
    MpAnimData& d = mp_->animData;
    d.seed = d.seed * 1103515245u + 12345u;
    const PaCommand& cmd = it->commands[size_t((d.seed >> 16) % it->commands.size())];
    if (cmd.parts.empty()) return -1;
    st.deathAnim = cmd.parts.front().anim;
    return cmd.durationMs >= 0 ? cmd.durationMs : animLengthMs(animLib_, st.deathAnim);
}

} // namespace iw2::game

namespace iw2::game {

MpPlayerInput* World::mpPlayerInput(int client) {
    if (!mp_ || client < 0 || size_t(client) >= mp_->clients.size()) return nullptr;
    return &mp_->clients[size_t(client)].animInput;
}

} // namespace iw2::game

namespace iw2::game {

int World::mpServerOnlyLegsNode(int client, const MpViewState& v) {
    const PlayerAnimScript* script = mpAnimScript();
    const AnimTree* tree = animLib_.tree("multiplayer");
    if (!script || !tree || !mp_ || client < 0 || size_t(client) >= mp_->clients.size()) return 0;
    PaMovement mv;
    mv.climb = v.climb;
    if (v.mantling)
        if (const MantleAnims* m = mpMantleAnims()) {
            PlayerState ps;
            ps.mantling = true;
            ps.mantleTrans = v.mantleTrans;
            ps.mantleTimeMs = v.mantleTimeMs;
            mv.mantleAnim = mantleAnimIndex(ps, *m);
        }
    const std::string type = paMoveType(mv);
    if (!paServerOnlyMoveType(type)) return 0;
    PaContext ctx = mpAnimContext(client);
    ctx.moveType = type;
    const PaItem* it = script->animation(type, ctx);
    for (const PaCommand& c : it ? it->commands : std::vector<PaCommand>{})
        for (const PaPart& p : c.parts)
            if (p.body != PaBody::Torso)
                if (const int n = tree->find(p.anim); n > 0) return n;
    return 0;
}

int World::mpLegsAnimWire(int client, const MpViewState* archived) {
    if (!mp_ || client < 0 || size_t(client) >= mp_->clients.size()) return 0;
    if (archived) return mpServerOnlyLegsNode(client, *archived);
    const MpPlayerAnim& st = mp_->clients[size_t(client)].anim;
    if (st.eventLegsNode > 0) return st.eventLegsNode | st.legsToggle;
    return paServerOnlyMoveType(st.moveType) ? st.legsNode : 0;
}

} // namespace iw2::game
