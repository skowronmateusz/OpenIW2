// Multiplayer frame archive and killcam, implemented from the spec in docs/spec/mp-hud.md "Killcam".
// VAs in the comments are VAs in the 1.3 Linux dedicated server.
#include "audio/sound.h"
#include "game/mpkillcam.h"
#include "game/playerevents.h"
#include "game/clienttime.h"
#include "game/mpbots.h"
#include "game/mpchat.h"
#include "game/mphud.h"
#include "game/playerweapon.h"
#include "game/pmove.h"
#include "game/world.h"
#include "util/log.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace iw2::game {

using script::CallContext;
using script::Value;

namespace {
// sv_fps (int dvar registered at 0x8093ed7, default 20, 10..1000). This port's server always runs 50 ms frames.
constexpr int kServerFps = kMpServerFps;

// archivetime is a float field kept as integer milliseconds (setter 0x80f8420: seconds * 1000 truncated; getter
// 0x80f8460: ms * 0.001).
int archiveMsOf(const Value& v) { return v.isNumber() ? int(std::trunc(v.asFloat() * 1000.0f)) : 0; }
Value archiveValue(int ms) { return Value(float(ms) * 0.001f); }

// The archived HUD elements of a frame (docs/spec/mp-hud.md "What the killcam client draws"). The elements and the
// records of the frame before are both in creation (object id) order.
bool scalarField(const Value& v) { return !v.isObject() && !std::holds_alternative<script::ArrayPtr>(v.v); }
bool sameElem(const script::Object& record, const script::Object& live) {
    size_t n = 0;
    for (const auto& [key, v] : live.fields) {
        if (!scalarField(v)) continue;
        const auto it = record.fields.find(key);
        if (it == record.fields.end() || !(it->second.v == v.v)) return false;
        ++n;
    }
    return n == record.fields.size();
}
void archiveHudElems(const std::vector<script::ObjectPtr>& elems, const ArchivedFrame* prev, ArchivedFrame& out) {
    size_t at = 0;
    for (const auto& h : elems) {
        if (h->removed || !mpHudElemArchived(*h)) continue;
        while (prev && at < prev->hud.size() && prev->hud[at]->id < h->id) ++at;
        if (prev && at < prev->hud.size() && prev->hud[at]->id == h->id && sameElem(*prev->hud[at], *h)) {
            out.hud.push_back(prev->hud[at]);
            continue;
        }
        auto record = std::make_shared<script::Object>();
        record->kind = h->kind;
        record->id = h->id;
        for (const auto& [key, v] : h->fields)
            if (scalarField(v)) record->fields.emplace(key, v);
        out.hud.push_back(std::move(record));
    }
}

float lerpAngle(float a, float b, float f) { return a + std::remainder(b - a, 360.0f) * f; }
} // namespace

int viewAnimKeyIndex(const std::string& key) {
    for (int i = 0; i < kViewAnimKeyCount; ++i)
        if (key == kViewAnimKeys[i]) return i;
    return 0;
}

const char* viewAnimKeyName(int index) { return index > 0 && index < kViewAnimKeyCount ? kViewAnimKeys[index] : kViewAnimKeys[0]; }

// The view state of a client as its movers record it: the weapon state machine's weapon, state, animation (by key, with
// its own elapsed time: animTime * animRate) and aim, the movement state's bob cycle, velocity, lean and view heights.
MpViewState mpViewStateOf(const PlayerWeapon& w, const PlayerState& ps) {
    MpViewState v;
    v.weapon = w.equipped() ? w.name() : std::string();
    v.viewWeapon = w.viewWeaponName();
    if (v.viewWeapon.empty()) v.viewWeapon = v.weapon;
    v.weaponState = w.stateNumber();
    v.animKey = w.animKey();
    v.animMs = int(w.animTime() * w.animRate() * 1000.0f);
    v.adsFrac = w.adsFrac();
    v.adsHeld = w.adsHeld();
    v.bobCycle = ps.bobCycle;
    v.velocity = {ps.velocity[0], ps.velocity[1], ps.velocity[2]};
    v.viewHeightTarget = ps.viewHeightTarget;
    v.viewHeight = ps.viewHeight;
    v.lean = ps.lean;
    v.aimSpread = ps.aimSpread;
    // The footsteps step's ladder branch (MP 0x80e58b8..0x80e59b6): in the air, not linked, on a ladder.
    if (!ps.onGround && ps.onLadder && ps.pmType != 1) {
        v.climb = ps.velocity[2] >= 0 ? 1 : -1;
        v.climbHold = ps.timeMs - ps.lastJumpMs < 300;
    }
    v.mantling = ps.mantling;
    v.mantleTrans = ps.mantleTrans;
    v.mantleTimeMs = ps.mantleTimeMs;
    v.onGround = ps.onGround;
    v.animEvent = ps.animEvent;
    v.animEventForced = ps.animEventForced;
    v.animEventSeq = ps.animEventSeq;
    return v;
}

std::string mpViewStateText(const MpViewState& v) {
    char b[512];
    std::snprintf(b, sizeof b, "weapon '%s' view '%s' state %d anim %s@%d ads %.4f%s bob %d vel %.3f,%.3f,%.3f heights %d/%.3f lean %.3f spread %.1f",
                  v.weapon.c_str(), v.viewWeapon.c_str(), v.weaponState, v.animKey.c_str(), v.animMs, double(v.adsFrac), v.adsHeld ? " held" : "",
                  v.bobCycle, double(v.velocity[0]), double(v.velocity[1]), double(v.velocity[2]), v.viewHeightTarget, double(v.viewHeight),
                  double(v.lean), double(v.aimSpread));
    return b;
}

void World::mpSetViewState(int client, const MpViewState& v) {
    if (!mp_ || client < 0 || size_t(client) >= mp_->clients.size()) return;
    MpClient& cl = mp_->clients[size_t(client)];
    cl.view = v;
    // The body's lean and stance (World::leanedPose): the entity state's leanf, and the stance of the view height (60 / 40 / 11).
    if (cl.ent) cl.ent->leanf = v.lean, cl.ent->leanStance = v.viewHeightTarget <= 11 ? 2 : v.viewHeightTarget <= 40 ? 1 : 0;
    // The movement's ground state and legs event for the third-person animation (docs/spec/mp-players.md "Jumps and
    // landings"): a new event (the movement's count changed) is kept until the driver plays it, replacing an older one.
    MpPlayerInput& in = cl.animInput;
    in.onGround = v.onGround ? 1 : 0;
    if (v.animEventSeq != in.animEventSeq) {
        in.animEventSeq = v.animEventSeq;
        if (v.animEvent != 0) {
            in.legsEvent = v.animEvent;
            in.legsEventForced = v.animEventForced;
        }
    }
}

void World::mpSetLocalViewState(const MpViewState& v) {
    if (!mp_) return;
    mpSetViewState(mp_->localClient, v);
    // The third-person animation of the local client's body (the killcam of a bot that killed it, the death animation)
    // takes its stance and movement from the same state: nothing else fills the host's animation input, so without this
    // the body is always standing. The dead state's view height target (8) is not a stance and is skipped, so the stance
    // of the moment of death stays for the body's height.
    if (v.viewHeightTarget < 11 || size_t(mp_->localClient) >= mp_->clients.size()) return;
    MpClient& cl = mp_->clients[size_t(mp_->localClient)];
    MpPlayerInput& in = cl.animInput;
    in.valid = true;
    in.move.viewHeightTarget = v.viewHeightTarget;
    in.move.xySpeed = std::sqrt(v.velocity[0] * v.velocity[0] + v.velocity[1] * v.velocity[1]);
    in.move.forwardMove = in.move.xySpeed > 0 ? 1.0f : 0.0f;
    in.move.rightMove = 0;
    if (cl.ent && in.move.xySpeed > 0) { // backwards: the velocity against the body's yaw
        const Value a = cl.ent->obj->get("angles");
        if (a.isVector()) {
            const float yaw = a.asVector()[1] * 3.14159265f / 180.0f;
            if (v.velocity[0] * std::cos(yaw) + v.velocity[1] * std::sin(yaw) < 0) in.move.forwardMove = -1.0f;
        }
    }
    in.ads = v.adsHeld;
    in.move.slow = mpRemoteSlow(v.adsHeld, v.viewHeightTarget, v.lean);
}

void World::mpPushClientEvent(int client, int event, const std::string& weapon) {
    if (!mp_ || mpRemote_ || client < 0 || size_t(client) >= mp_->clients.size()) return;
    mp_->clients[size_t(client)].events.push(event, weapon);
    mp_->clients[size_t(client)].psEvents.push(event, weapon);
    mpNoteOffhandEvent(mp_->clients[size_t(client)].animInput, event, weapon);
    // A reload begins (the bots hear it, docs/spec/mp-bots.md "Hearing").
    if (event == mpev::kReload || event == mpev::kReloadFromEmpty || event == mpev::kReloadStart) mpNoteReload(client);
}

// A movement event of a client's player state (pmove's ring): every one goes to its player state ring, those the server
// copies to the entity (playerStateEventSentToEntity) also to the entity ring.
void World::mpPushClientMoveEvent(int client, int event, int parm) {
    if (!mp_ || mpRemote_ || client < 0 || size_t(client) >= mp_->clients.size()) return;
    MpClient& cl = mp_->clients[size_t(client)];
    if (playerStateEventSentToEntity(event)) cl.events.push(event, std::string());
    cl.psEvents.push(event, std::string(), parm);
}

void World::mpPushLocalClientEvent(int event, const std::string& weapon) {
    if (mp_) mpPushClientEvent(mp_->localClient, event, weapon);
}

const MpEventRing* World::mpClientEvents(int client) const {
    if (!mp_ || client < 0 || size_t(client) >= mp_->clients.size()) return nullptr;
    return &mp_->clients[size_t(client)].events;
}

// spectatorclient is a client number; the scripts store the killer's entity number (_killcam.gsc:46), which is the same
// in the original (client entities are 0..sv_maxclients-1). This port numbers entities differently, so the client is the
// one whose entity has that number.
int World::mpClientOfNumber(int number) const {
    if (!mp_ || number < 0) return -1;
    for (size_t i = 0; i < mp_->clients.size(); ++i)
        if (mp_->clients[i].ent && mp_->clients[i].state != MpClientState::Free && mp_->clients[i].ent->number == number) return int(i);
    return -1;
}

const ArchivedEntity* ArchivedFrame::find(int number) const {
    const auto it = std::lower_bound(entities.begin(), entities.end(), number,
                                     [](const ArchivedEntity& e, int n) { return e.number < n; });
    return it != entities.end() && it->number == number ? &*it : nullptr;
}

// 0x8099c04.
int64_t archiveLookup(const MpArchive& a, int& ms, int fps) {
    if (!a.enabled || ms <= 0) return -1;
    int64_t start = a.count - int64_t(ms) * fps / 1000;
    if (start < a.count - MpArchive::kFrames) {
        start = a.count - MpArchive::kFrames;
        ms = int((a.count - start) * 1000 / fps);
    }
    if (start < 0) {
        start = 0;
        ms = int(a.count * 1000 / fps);
    }
    for (int64_t n = start; n < a.count; ++n)
        if (a.frame(n)) return n;
    ms = 0;
    return -1;
}

std::pair<int64_t, int64_t> killcamReplayRange(int64_t replayed, int64_t shown) {
    if (shown < 0) return {0, -1};
    if (replayed < 0 || replayed > shown) return {shown, shown};
    return {replayed + 1, shown};
}

std::vector<PastEffect> killcamPastEffects(const MpArchive& a, int64_t beforeMs, int64_t refTimeMs) {
    std::vector<PastEffect> out;
    for (const MpArchive::LoggedEffect& e : a.effects) {
        const int64_t age = refTimeMs - e.timeMs;
        if (e.timeMs >= beforeMs || age < 0 || age > MpArchive::kEffectLogMs) continue;
        out.push_back({&e.event, int(std::min<int64_t>(age, INT32_MAX)), e.timeMs});
    }
    return out;
}

int killcamFireAge(const MpArchive& a, int64_t n, int client, int maxFrames) {
    const ArchivedFrame* cur = a.frame(n);
    if (!cur || client < 0) return -1;
    for (int64_t m = n; m > n - maxFrames; --m) {
        const ArchivedFrame* f = a.frame(m);
        const ArchivedFrame* p = a.frame(m - 1);
        if (!f || !p) return -1;
        if (size_t(client) >= f->clients.size() || size_t(client) >= p->clients.size()) return -1;
        const ArchivedClient& fc = f->clients[size_t(client)];
        const ArchivedClient& pc = p->clients[size_t(client)];
        if (fc.active && pc.active && fc.fireCount != pc.fireCount) return int(cur->timeMs - f->timeMs);
    }
    return -1;
}

void World::registerKillcamBuiltins() {
    // setarchive(enable) (0x81178ea -> 0x8093312): turns the frame archive on or off.
    vm_.registerBuiltin("setarchive", [this](CallContext& c) {
        mp_->archive.enabled = c.argc() > 0 && c.arg(0).truthy();
        return Value();
    });
}

// The end of the server frame: the spectator's followed player state (0x80f69c4..0x80f6ad7), the snapshot's trimming of
// archivetime (0x809a408 -> 0x8099c04), then the frame is archived (0x809b016).
void World::mpKillcamEndFrame() {
    MpArchive& ar = mp_->archive;
    for (MpClient& cl : mp_->clients) {
        if (cl.state == MpClientState::Free || !cl.ent) continue;
        const auto& o = cl.ent->obj;
        int ms = archiveMsOf(o->get("archivetime"));
        const int follow = mpClientOfNumber(o->get("spectatorclient").isNumber() ? o->get("spectatorclient").asInt() : -1);
        if (ms < 0) ms = 0;
        if (o->get("sessionstate").toString() == "spectator" && o->get("spectatorclient").isNumber() &&
            o->get("spectatorclient").asInt() >= 0) {
            const int offset = o->get("psoffsettime").isNumber() ? o->get("psoffsettime").asInt() : 0;
            for (;;) {
                bool found = false;
                int t = ms - offset;
                if (t <= 0) { // the live state of an active client (0x8099d30)
                    found = size_t(follow) < mp_->clients.size() && mp_->clients[size_t(follow)].state == MpClientState::Active;
                } else if (const int64_t n = archiveLookup(ar, t, kServerFps); n >= 0) {
                    const ArchivedFrame* f = ar.frame(n);
                    found = size_t(follow) < f->clients.size() && f->clients[size_t(follow)].active;
                }
                if (found) break;
                if (ms == 0) {
                    o->set("spectatorclient", Value(int32_t(-1)));
                    break;
                }
                ms = std::max(0, ms - kServerFrameMs);
            }
        }
        if (ms > 0) archiveLookup(ar, ms, kServerFps); // the snapshot trims it to the archived history
        if (archiveMsOf(o->get("archivetime")) != ms) o->set("archivetime", archiveValue(ms));
    }
    if (!ar.enabled) {
        ar.pending.clear();
        return;
    }
    ArchivedFrame f;
    f.timeMs = timeMs_;
    f.events = std::exchange(ar.pending, {});
    for (const auto& up : entities_) {
        const Entity& e = *up;
        if (e.obj->removed || e.isSpawner || e.number < 0) continue;
        const Value m = e.obj->get("model");
        if (!m.isString() || m.asString().empty()) continue;
        const Value o = e.obj->get("origin"), a = e.obj->get("angles");
        if (!o.isVector()) continue;
        ArchivedEntity ae;
        ae.number = e.number;
        ae.origin = o.asVector();
        ae.angles = a.isVector() ? a.asVector() : Vec3{0, 0, 0};
        ae.model = m.asString();
        for (const auto& at : e.attachments) ae.attachments.emplace_back(at.model, at.tag);
        if (e.anim) {
            ae.tree = &e.anim->tree();
            const auto& ns = e.anim->nodeStates();
            for (size_t i = 0; i < ns.size(); ++i)
                if (ns[i].weight > 0 || ns[i].goalWeight > 0) ae.anim.emplace_back(int(i), ns[i]);
        }
        ae.hidden = e.obj->get("$hidden").truthy();
        if (e.classname.rfind("weapon_", 0) == 0) ae.itemWeapon = e.classname.substr(7);
        if (e.isPlayer) {
            ae.sessionstate = e.obj->get("sessionstate").toString();
            ae.weaponModel = mpPlayerWeaponModel(e);
        }
        if (const Value sl = e.obj->get("$bodyslot"); e.classname == "playercorpse" && sl.isNumber()) {
            const Value bc = e.obj->get("$bodyclient"), da = e.obj->get("$deathanim");
            ae.bodySlot = sl.asInt();
            ae.bodyClient = bc.isNumber() ? bc.asInt() : 0;
            ae.bodyAnim = da.isNumber() ? da.asInt() : -1;
            ae.bodyFlip = e.obj->get("$bodyflip").asInt();
            ae.bodyBornMs = e.obj->get("$bodyborn").asInt();
            ae.bodyThinkMs = e.obj->get("$bodythink").isNumber() ? e.obj->get("$bodythink").asInt() : ae.bodyBornMs;
        }
        if (e.turret) { // its entity state: the aim, the loop sound and the event counts
            const TurretState& ts = *e.turret;
            ae.turret = true;
            ae.turretWeapon = ts.weapon;
            ae.turretLoop = ts.loopSound;
            ae.turretPitch = ts.pitch;
            ae.turretYaw = ts.yaw;
            ae.turretFiring = ts.firing;
            ae.turretFires = ts.fireCount;
            ae.turretStops = ts.stopSounds;
            if (ts.inUse && ts.owner)
                if (const Entity* u = entityOf(Value(ts.owner))) ae.turretUser = u->number;
        }
        // Missiles: the trajectories of their entity state (the archive keeps whole entity states, 0x809b016).
        if (e.grenade) {
            const GrenadeState& g = *e.grenade;
            ae.missile = 1;
            ae.bounces = int(g.bounceEvents.size());
            ae.impactSurface = g.impactSurface;
            ae.trType = g.trType;
            ae.trTime = g.trTime;
            ae.trBase = g.trType == 5 ? g.trBase : ae.origin;
            ae.trDelta = g.trType == 5 ? g.trDelta : Vec3{0, 0, 0};
            if (g.trType != 0 && !g.inHand) {
                ae.aType = 2;
                ae.aTime = g.aTime;
                ae.aBase = g.aBase;
                ae.aDelta = g.aDelta;
            }
        } else if (e.rocket) {
            const RocketState& r = *e.rocket;
            ae.missile = 2;
            ae.trType = 2;
            ae.trTime = r.trTime;
            ae.trBase = r.trBase;
            ae.trDelta = r.trDelta;
        }
        f.entities.push_back(std::move(ae));
    }
    std::sort(f.entities.begin(), f.entities.end(), [](const ArchivedEntity& x, const ArchivedEntity& y) { return x.number < y.number; });
    f.clients.resize(mp_->clients.size());
    for (size_t i = 0; i < mp_->clients.size(); ++i) mpFillArchivedClient(i, f.clients[i]);
    archiveHudElems(hudElems_, ar.frames.empty() ? nullptr : &ar.frames.back(), f);
    // Debug: IW2_KILLCAM_TRACE=1 logs every archived client state (docs/debug-flags.md); the killcam view logs its own
    // lines, so what the killcam shows can be compared with what the client did at that server time.
    static const bool trace = std::getenv("IW2_KILLCAM_TRACE") != nullptr;
    if (trace)
        for (size_t i = 0; i < f.clients.size(); ++i) {
            const ArchivedClient& ac = f.clients[i];
            if (!ac.active) continue;
            const ArchivedEntity* ae = f.find(ac.entity);
            log::tracef("killcam", "kctrace srv t=%lld c=%zu ent=%d org=%.1f,%.1f,%.1f eye=%.1f,%.1f,%.1f ang=%.1f,%.1f fire=%d clip=%d ss=%s hidden=%d\n",
                        static_cast<long long>(f.timeMs), i, ac.entity, double(ac.origin[0]), double(ac.origin[1]), double(ac.origin[2]),
                        double(ac.eye[0]), double(ac.eye[1]), double(ac.eye[2]), double(ac.viewAngles[0]), double(ac.viewAngles[1]),
                        ac.fireCount, ac.clip, ae ? ae->sessionstate.c_str() : "-", ae ? int(ae->hidden) : -1);
        }
    for (const ArchivedEvent& ev : f.events)
        if (ev.kind == ArchivedEvent::Explosion || ev.kind == ArchivedEvent::ScriptFx) ar.effects.push_back({f.timeMs, ev});
    while (!ar.effects.empty() && f.timeMs - ar.effects.front().timeMs > MpArchive::kEffectLogMs) ar.effects.pop_front();
    ar.frames.push_back(std::move(f));
    ++ar.count;
    while (ar.frames.size() > size_t(MpArchive::kFrames)) ar.frames.pop_front();
    mpKillcamReplayEvents();
}

// One client's record of a frame: the view and the rest of the player state the followed client's copy carries. Filled for the
// frame archive and, live, for a network spectator that follows the client (docs/spec/mp-spectate.md "Following over the network").
void World::mpFillArchivedClient(size_t i, ArchivedClient& ac) {
    const MpClient& cl = mp_->clients[i];
    if (cl.state != MpClientState::Active || !cl.ent) return;
    ac.active = true;
    ac.entity = cl.ent->number;
    const Value o = cl.ent->obj->get("origin"), a = cl.ent->obj->get("angles");
    const Vec3 org = o.isVector() ? o.asVector() : Vec3{0, 0, 0};
    float pitch = 0, yaw = a.isVector() ? a.asVector()[1] : 0.0f, viewHeight = 60.0f;
    const MpBot* bot = nullptr;
    if (bots_)
        for (const MpBot& b : bots_->bots)
            if (b.client == int(i)) bot = &b;
    if (cl.ent == player_) {
        pitch = playerCmd_.viewAngles[0];
        yaw = playerCmd_.viewAngles[1];
        viewHeight = playerCmd_.viewHeight;
    } else if (bot) {
        pitch = bot->pitch;
        yaw = bot->yaw;
        if (bot->psValid) viewHeight = bot->ps.viewHeight;
    } else { // a network client: its newest command's angles and its movement's view height (mpSetView)
        pitch = cl.viewAngles[0];
        yaw = cl.viewAngles[1];
        viewHeight = cl.viewHeight;
        ac.kickInView = true;
    }
    // The archived place is the one the snapshots of this frame carry (docs/spec/net.md section 10 "Player
    // positions in a snapshot"): the antilag tests a shot where the shooter's snapshots had the player.
    ac.origin = mpSnapshotOrigin(int(i));
    ac.eye = {org[0], org[1], org[2] + viewHeight};
    ac.viewAngles = {pitch, yaw, 0};
    ac.weapon = cl.ent->obj->get("$weapon").toString();
    if (const Value vm = cl.ent->obj->get("$viewmodel"); vm.isString()) ac.hands = vm.asString();
    // The rest of the player state the client's HUD reads (0x80f6916 copies the whole player state).
    ac.team = mpTeamOf(cl.ent);
    ac.fireCount = cl.fireCount;
    ac.lastShot = cl.lastShot;
    const Value hv = cl.ent->obj->get("health"), mv = cl.ent->obj->get("maxhealth");
    ac.health = hv.isNumber() ? hv.asInt() : 0;
    ac.maxHealth = mv.isNumber() ? mv.asInt() : 100;
    // The weapon side the original's whole player state carries (weapon state and time, aim fraction, bob cycle,
    // velocity, view heights): the recorded view state of the client's mover, and its event ring.
    // A client that is not playing (dead, spectating) has nothing in hand (its mover does not record it any more).
    ac.view = cl.ent->obj->get("sessionstate").toString() == "playing" ? cl.view : MpViewState{};
    ac.legsWire = mpLegsAnimWire(int(i));
    if (ac.view.weapon == "none") ac.view.weapon.clear();
    if (ac.view.viewWeapon.empty() || !(ac.view.weaponState >= 12 && ac.view.weaponState <= 16)) ac.view.viewWeapon = ac.view.weapon;
    // The weapon in hand is the weapon state machine's (the player state's weapon changes when a raise completes,
    // not when a script or the bot selects the next one); a client without a record keeps the entity's.
    if (!ac.view.weapon.empty()) ac.weapon = ac.view.weapon;
    ac.ring = cl.events;
    ac.psRing = cl.psEvents;
    ac.pinged = mpPingFlag(cl.pingEndMs, timeMs_);
    if (const Entity* t = mpClientTurretUse(int(i), ac.turretBits, ac.viewLocked)) ac.turretEntity = t->number; // 0x80f6916 copies eFlags too
    ac.shockIndex = cl.shockIndex;
    ac.shockStartMs = cl.shockStartMs;
    ac.shockDurationMs = cl.shockDurationMs;
    ac.damageEvent = cl.damageEvent;
    ac.damageYaw = cl.damageYaw;
    ac.damagePitch = cl.damagePitch;
    ac.damageCount = cl.damageCount;
    ac.spawnCount = cl.spawnCount;
    if (!ac.weapon.empty() && ac.weapon != "none") {
        Inventory& inv = inventory(*cl.ent);
        std::string k = ac.weapon;
        for (char& ch : k) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if (inv.owned.count(k)) {
            const auto ci = inv.clip.find(weaponField(k, "clipName"));
            const auto si = inv.ammo.find(weaponField(k, "ammoName"));
            ac.clip = ci == inv.clip.end() ? 0 : ci->second;
            ac.stock = si == inv.ammo.end() ? 0 : si->second;
        }
    }

}

// The local client in the killcam (a spectator following a client with a positive archivetime): the frame it is shown.
int64_t World::mpKillcamFrame() const {
    if (!mp_ || mp_->localClient < 0 || size_t(mp_->localClient) >= mp_->clients.size()) return -1;
    const MpClient& lc = mp_->clients[size_t(mp_->localClient)];
    if (!lc.ent || lc.ent->obj->get("sessionstate").toString() != "spectator") return -1;
    const Value sc = lc.ent->obj->get("spectatorclient");
    if (mpClientOfNumber(sc.isNumber() ? sc.asInt() : -1) < 0) return -1;
    int ms = archiveMsOf(lc.ent->obj->get("archivetime"));
    if (ms <= 0) return -1;
    return archiveLookup(mp_->archive, ms, kServerFps);
}

// The killcam's client receives the archived snapshots with their entity events, so the shots of the replayed frames
// are seen and heard again: the fire sounds (the followed client's own as its player sound without a position), the
// impact effects and the tracers.
void World::mpKillcamReplayEvents() {
    if (!mp_ || mp_->localClient < 0) return; // a dedicated server has no local client to show a killcam
    MpArchive& ar = mp_->archive;
    const int64_t shown = mpKillcamFrame();
    if (shown < 0) {
        // The killcam ended: the effects on screen are those of the live world again (docs/spec/mp-hud.md "Effects in the killcam").
        if (ar.replayed >= 0) mpKillcamFxResync(false, INT64_MAX, timeMs_);
        ar.replayed = -1;
        mpKillcamTurretLoops(nullptr);
        killcamStopVoices();
        return;
    }
    // A new killcam (or the view jumped back): the effects that were running before the shown frame, at their age then.
    if (const ArchivedFrame* sf = ar.frame(shown); sf && (ar.replayed < 0 || shown < ar.replayed)) mpKillcamFxResync(true, sf->timeMs, sf->timeMs);
    mpKillcamTurretLoops(ar.frame(shown));
    const KillcamVoiceScope voices(*this); // every sound the replayed frames start ends with the killcam
    const auto [from, to] = killcamReplayRange(ar.replayed, shown);
    ar.replayed = shown;
    const MpClient& lc = mp_->clients[size_t(mp_->localClient)];
    const Value sc = lc.ent->obj->get("spectatorclient");
    const int follow = mpClientOfNumber(sc.isNumber() ? sc.asInt() : -1);
    for (int64_t n = from; n <= to; ++n)
        if (const ArchivedFrame* f = ar.frame(n)) {
            // The followed client's other events of the frame (its ring against the frame before: reload, rechamber, raise and
            // put away, melee swipe, pull-back, throw) as the own view's sounds; the shots are the archived sound events below.
            if (const ArchivedFrame* p = ar.frame(n - 1); p && size_t(follow) < f->clients.size() && size_t(follow) < p->clients.size()) {
                const MpEventRing& r = f->clients[size_t(follow)].ring;
                const int prev = p->clients[size_t(follow)].ring.sequence;
                int first = prev;
                if (((r.sequence - prev) & 0xff) > 4) first = (r.sequence - 4) & 0xff;
                for (int q = first; q != r.sequence; q = (q + 1) & 0xff)
                    if (const int ev = r.events[size_t(q & 3)]; ev != mpev::kFireWeapon && ev != mpev::kFireWeaponLastShot)
                        mpFollowEventSound(ev, r.weapons[size_t(q & 3)]);
            }
            // The other players' steps, jumps and landings of the frame (their rings against the frame before), at their place
            // in that frame; the local client's own are among them (its body is a puppet of the replay).
            if (const ArchivedFrame* p = ar.frame(n - 1))
                for (size_t c = 0; c < f->clients.size() && c < p->clients.size(); ++c) {
                    const ArchivedClient& ac = f->clients[c];
                    if (int(c) == follow || !ac.active || !p->clients[c].active) continue;
                    const MpEventRing& r = ac.ring;
                    int first = p->clients[c].ring.sequence;
                    if (((r.sequence - first) & 0xff) > 4) first = (r.sequence - 4) & 0xff;
                    for (int q = first; q != r.sequence; q = (q + 1) & 0xff) moveEventSoundAt(ac.origin, r.events[size_t(q & 3)]);
                }
            for (const ArchivedEvent& ev : f->events) {
                if (ev.kind == ArchivedEvent::Explosion) { // the explosion's sounds and effects, not logged again
                    killcamReplay_ = true;
                    if (ev.rocket) missileExplosionEvent(ev.name, ev.a, ev.b, ev.surface);
                    else grenadeExplosionEffects(ev.name, ev.a, ev.b, ev.surface);
                    killcamReplay_ = false;
                } else if (ev.kind == ArchivedEvent::TurretShot) { // a turret's shot: its muzzle flash, fire sound and view shake
                    const std::string& flash = ev.shooter >= 0 && ev.shooter == follow ? ev.viewName : ev.name;
                    if (!flash.empty()) fxEvents_.push_back({flash, ev.a, ev.b, ev.owner, "tag_flash"});
                    if (!ev.playerName.empty()) startSound(ev.playerName, &ev.a);
                    if (const Entity* t = entityByNumber(ev.owner); t && !t->obj->removed)
                        shakeEvents_.push_back({t->obj->get("origin").asVector(), 0.05f, 100, 100.0f, timeMs_});
                } else if (ev.kind == ArchivedEvent::ScriptFx) {
                    fxEvents_.push_back({ev.name, ev.a, ev.b, ev.owner, ev.viewName}); // bolted to the entity's tag as it was drawn
                } else if (ev.kind == ArchivedEvent::Fx) fxEvents_.push_back({ev.name, ev.a, ev.b, -1, {}, false, ev.marksOnly});
                else if (ev.kind == ArchivedEvent::BulletHit) continue; // for a network spectator (WorldGame)
                else if (ev.kind == ArchivedEvent::ScriptSound) startSound(audio::soundVariantName(ev.name, ev.surface), &ev.a, ev.owner);
                else if (ev.kind == ArchivedEvent::Tracer) tracerEvents_.push_back({ev.a, ev.b});
                else if (ev.shooter >= 0 && ev.shooter == follow) {
                    float sec = 0;
                    notedPlay(ev.playerName.empty() ? ev.name : ev.playerName, nullptr, &sec, ev.owner);
                } else {
                    float sec = 0;
                    notedPlay(ev.name, &ev.a, &sec, ev.owner);
                }
            }
        }
}

// The killcam ended: what its replay still sounds stops with it (docs/spec/mp-hud.md "Script sounds in the killcam"). The live world's
// sounds (muted while it ran or started after) are not in the list.
void World::killcamStopVoices() {
    for (const int h : killcamVoices_) stopSound(h);
    killcamVoices_.clear();
}

bool World::mpLocalInKillcam() const { return mpKillcamFrame() >= 0; }

// The fire loops of the turrets of the shown frame (their entity states' loop sound): started, changed and stopped as the
// frame says, apart from the live turrets' own loops, which are silent while the killcam runs (World::setTurretLoop).
// nullptr: no killcam, every replayed loop stops.
void World::mpKillcamTurretLoops(const ArchivedFrame* f) {
    for (auto it = killcamLoops_.begin(); it != killcamLoops_.end();) {
        const ArchivedEntity* ae = f ? f->find(it->first) : nullptr;
        if (ae && ae->turret && ae->turretLoop == it->second.first) {
            ++it;
            continue;
        }
        if (it->second.second > 0) stopSound(it->second.second);
        it = killcamLoops_.erase(it);
    }
    if (!f) return;
    for (const ArchivedEntity& ae : f->entities) {
        if (!ae.turret || ae.turretLoop.empty() || killcamLoops_.count(ae.number)) continue;
        const Vec3 at = ae.origin;
        killcamLoops_[ae.number] = {ae.turretLoop, startSound(ae.turretLoop, &at)};
    }
}

void World::mpArchiveEvent(ArchivedEvent ev) {
    if (mp_ && !mpRemote_ && mp_->archive.enabled) mp_->archive.pending.push_back(std::move(ev));
}

void World::mpLogExplosion(bool rocket, const std::string& weapon, const Vec3& at, const Vec3& dir, int surface) {
    if (!mp_ || mpRemote_ || killcamReplay_) return;
    mp_->explosionLog.push_back({rocket, weapon, at, dir, surface});
    ArchivedEvent ev;
    ev.kind = ArchivedEvent::Explosion;
    ev.name = weapon;
    ev.a = at;
    ev.b = dir;
    ev.rocket = rocket;
    ev.surface = surface;
    mpArchiveEvent(std::move(ev));
}

bool World::mpKillcamShellShock(ShellShockState& out) const {
    if (!mp_ || mp_->localClient < 0) return false;
    const int64_t n = mpKillcamFrame();
    const ArchivedFrame* f = n >= 0 ? mp_->archive.frame(n) : nullptr;
    if (!f) return false;
    const Value sc = mp_->clients[size_t(mp_->localClient)].ent->obj->get("spectatorclient");
    const int follow = mpClientOfNumber(sc.isNumber() ? sc.asInt() : -1);
    out = {};
    if (size_t(follow) < f->clients.size() && f->clients[size_t(follow)].shockIndex > 0) {
        const ArchivedClient& c = f->clients[size_t(follow)];
        // The start moves with the replay: the shown frame's time is now (the snapshot time stays live).
        out = {c.shockIndex, c.shockStartMs + (timeMs_ - f->timeMs), c.shockDurationMs};
    }
    return true;
}

// 0x8099dac: the archived player state origin of a client at `timeMs`. The newer frame is the one at or after the time
// (the last archived frame is the current server frame), the older one the frame before it; when a frame is missing the
// search goes on away from the time (older frames for the older one, newer ones for the newer one), at most 10 frames.
// Both found: (1 - f) * older + f * newer with f = (time mod frame) / (frame span between them); only one: that one.
bool World::mpArchivedClientOrigin(int client, int timeMs, Vec3& out, float* leanOut, int* stanceOut) const {
    if (!mp_ || client < 0) return false;
    const MpArchive& ar = mp_->archive;
    const int frameMs = 1000 / kServerFps;
    const int base = int(timeMs_ / frameMs) * frameMs;
    const int back = (base - timeMs) / frameMs;
    float leanOlder = 0, leanNewer = 0;
    int stanceOlder = 0, stanceNewer = 0;
    const auto at = [&](int ms, Vec3& o, float& lean, int& stance) { // the archive lookup `ms` back (0x809a0b6 -> 0x8099c04) and the client in it
        int t = ms;
        const int64_t n = archiveLookup(ar, t, kServerFps);
        if (n < 0) return false;
        const ArchivedFrame* f = ar.frame(n);
        if (size_t(client) >= f->clients.size() || !f->clients[size_t(client)].active) return false;
        o = f->clients[size_t(client)].origin;
        lean = f->clients[size_t(client)].view.lean;
        stance = f->clients[size_t(client)].view.viewHeightTarget <= 11 ? 2 : f->clients[size_t(client)].view.viewHeightTarget <= 40 ? 1 : 0;
        return true;
    };
    // 0x817db80 = 2, 0x817db84 = 1: for a time between two frames these are the frames before and after it; a time
    // exactly on a frame takes that frame as the newer one with weight 0 (the frame before is used).
    int t0 = (back + 2) * frameMs, t1 = (back + 1) * frameMs;
    Vec3 older{}, newer{};
    bool haveOlder = false, haveNewer = false;
    for (int i = 0; i < 10 && !(haveOlder = at(t0, older, leanOlder, stanceOlder)); ++i) t0 += frameMs;
    for (int i = 0; i < 10 && !(haveNewer = at(t1, newer, leanNewer, stanceNewer)); ++i) t1 -= frameMs;
    if (!haveOlder && !haveNewer) return false;
    if (!haveNewer) { out = older; if (leanOut) *leanOut = leanOlder; if (stanceOut) *stanceOut = stanceOlder; return true; }
    if (!haveOlder) { out = newer; if (leanOut) *leanOut = leanNewer; if (stanceOut) *stanceOut = stanceNewer; return true; }
    const float f = t0 != t1 ? float(timeMs % frameMs) / float(t0 - t1) : 0.0f;
    for (size_t k = 0; k < 3; ++k) out[k] = (1.0f - f) * older[k] + newer[k] * f;
    if (leanOut) *leanOut = (1.0f - f) * leanOlder + leanNewer * f;
    if (stanceOut) *stanceOut = f < 0.5f ? stanceOlder : stanceNewer;
    return true;
}

// 0x811fc76: with g_antilag on and the time more than one server frame back, every playing client (connected, session
// state playing) with an archived origin at the time is moved there (unlinked, origin set, linked again).
void World::mpAntilagRewind(int timeMs) {
    mpAntilagRestore();
    if (!mp_ || cvarFloat("g_antilag", 1.0f) == 0) return;
    // openiw2: a shooter who drew the snapshots sent between the frames is given the places of those snapshots, also
    // within the last frame (the newest snapshot's place is not the live one: docs/spec/net.md section 10 "Snapshot rate").
    const bool fine = fireAntilagFine && !mp_->sentPlaces.empty();
    if (!fine && int(timeMs_) - timeMs <= 1000 / kServerFps) return;
    for (size_t i = 0; i < mp_->clients.size(); ++i) {
        const MpClient& cl = mp_->clients[i];
        if (cl.state != MpClientState::Active || !cl.ent || cl.ent->obj->get("sessionstate").toString() != "playing") continue;
        Vec3 o{};
        float lean = cl.ent->leanf;
        int stance = cl.ent->leanStance;
        if (fine) {
            if (!mp_->sentPlaces.at(int(i), timeMs, o)) continue;
            if (PlaceHistory::Vec l{}; mp_->sentLeans.at(int(i), timeMs, l)) lean = l[0], stance = int(std::lround(l[1]));
        } else if (!mpArchivedClientOrigin(int(i), timeMs, o, &lean, &stance)) {
            continue;
        }
        antilagSaved_.push_back({cl.ent, cl.ent->obj->get("origin"), cl.ent->leanf, cl.ent->leanStance});
        cl.ent->obj->set("origin", Value(o));
        cl.ent->leanf = lean; // the body leans as it did at the shooter's time (World::leanedPose)
        cl.ent->leanStance = stance;
    }
    if (!antilagSaved_.empty()) antilagRelink();
}

// The unlink / link of 0x811fc76 and 0x811fdec: the clients' collision clips (their hit boxes) follow the origins.
void World::antilagRelink() {
    std::vector<EntityClip> clips = collision_->entityClips();
    for (const AntilagSaved& sv : antilagSaved_)
        for (EntityClip& c : clips)
            if (c.id == sv.e->number)
                if (const Value o = sv.e->obj->get("origin"); o.isVector()) c.origin = o.asVector();
    collision_->setEntityClips(std::move(clips));
}

// ClientThink links the client's entity right after its move (0x80f6546 in the 1.3 Linux dedicated server, after the
// box copy), so a client moved earlier in a server frame blocks the commands run after it. Origin and box change here:
// a clip that is not there yet (a client that just spawned) comes with the next frame's rebuild. The box top follows
// the stance of the move (the box copy before the link).
void World::mpLinkClient(int client) {
    Entity* e = mpClientEntity(client);
    if (!e) return;
    const Value o = e->obj->get("origin");
    if (!o.isVector()) return;
    std::vector<EntityClip> clips = collision_->entityClips();
    for (EntityClip& c : clips)
        if (c.id == e->number) {
            const float top = playerClipHeight(*e);
            if (c.origin == o.asVector() && c.maxs[2] == top) return;
            c.origin = o.asVector();
            c.maxs[2] = top;
            collision_->setEntityClips(std::move(clips));
            return;
        }
}

// 0x811fdec: the rewound clients get their live origins back.
void World::mpAntilagRestore() {
    if (antilagSaved_.empty()) return;
    for (auto it = antilagSaved_.rbegin(); it != antilagSaved_.rend(); ++it) {
        it->e->obj->set("origin", it->origin);
        it->e->leanf = it->lean;
        it->e->leanStance = it->stance;
    }
    antilagRelink();
    antilagSaved_.clear();
}

MpViewState lerpMpViewState(const MpViewState& prev, const MpViewState& cur, float frac, int intervalMs) {
    MpViewState v = cur;
    const float f = std::clamp(frac, 0.0f, 1.0f);
    if (f >= 1.0f) return v; // the shown record itself (no float round-off)
    auto lerp = [f](float a, float b) { return a + (b - a) * f; };
    int nb = cur.bobCycle & 0xff;
    const int pb = prev.bobCycle & 0xff;
    if (nb < pb) nb += 256; // the cycle wraps at 256 (0x4de82a)
    v.bobCycle = (pb + int(float(nb - pb) * f)) & 0xff; // truncated, as the float-to-int helper 0x57f114 does
    for (size_t k = 0; k < 3; ++k) v.velocity[k] = lerp(prev.velocity[k], cur.velocity[k]);
    v.viewHeight = lerp(prev.viewHeight, cur.viewHeight);
    v.lean = lerp(prev.lean, cur.lean);
    v.adsFrac = lerp(prev.adsFrac, cur.adsFrac);
    v.aimSpread = lerp(prev.aimSpread, cur.aimSpread); // ps+0x5d4 (0x4de852)
    const bool same = prev.animKey == cur.animKey && prev.viewWeapon == cur.viewWeapon && cur.animMs >= prev.animMs;
    if (same)
        v.animMs = int(std::lround(lerp(float(prev.animMs), float(cur.animMs))));
    else
        v.animMs = std::max(0, int(std::lround(float(cur.animMs) - (1.0f - f) * float(std::max(0, intervalMs)))));
    return v;
}

World::MpKillcamView World::mpKillcamView(float lerpFrac) const { return mp_ ? mpKillcamViewFor(mp_->localClient, lerpFrac) : MpKillcamView{}; }

World::MpKillcamView World::mpKillcamViewFor(int spectator, float lerpFrac) const {
    MpKillcamView v;
    if (!mp_ || spectator < 0 || size_t(spectator) >= mp_->clients.size()) return v;
    const MpClient& lc = mp_->clients[size_t(spectator)];
    if (!lc.ent || lc.ent->obj->get("sessionstate").toString() != "spectator") return v;
    const Value sc = lc.ent->obj->get("spectatorclient");
    const int follow = mpClientOfNumber(sc.isNumber() ? sc.asInt() : -1);
    int ms = archiveMsOf(lc.ent->obj->get("archivetime"));
    if (follow < 0 || ms <= 0) return v;
    const int64_t n = archiveLookup(mp_->archive, ms, kServerFps);
    const ArchivedFrame* cur = n >= 0 ? mp_->archive.frame(n) : nullptr;
    if (!cur || size_t(follow) >= cur->clients.size() || !cur->clients[size_t(follow)].active) return v;
    const ArchivedFrame* prev = mp_->archive.frame(n - 1);
    const ArchivedClient& c = cur->clients[size_t(follow)];
    const ArchivedClient* p = prev && size_t(follow) < prev->clients.size() && prev->clients[size_t(follow)].active
                                  ? &prev->clients[size_t(follow)] : nullptr;
    v.active = true;
    v.replay = true;
    v.killer = c.entity;
    v.weapon = c.weapon;
    v.hands = c.hands;
    v.frameTimeMs = cur->timeMs;
    v.frame = n;
    v.client = follow;
    v.spawnCount = c.spawnCount;
    v.team = c.team;
    v.clip = c.clip;
    v.stock = c.stock;
    v.health = c.health;
    v.maxHealth = c.maxHealth;
    v.fireCount = c.fireCount;
    v.lastShot = c.lastShot;
    v.view = c.view;
    v.ring = c.ring;
    v.psRing = c.psRing;
    v.turretBits = c.turretBits;
    v.viewLocked = c.viewLocked;
    v.turretEntity = c.turretEntity;
    v.ads = c.view.adsHeld;
    v.lerpFrac = lerpFrac;
    // The view runs between frame n - 1 (lerpFrac 0) and frame n (lerpFrac 1). The client sees a shot of frame n when it
    // receives snapshot n, i.e. from the start of that interval: the fire sound, impacts and tracers of frame n are
    // replayed when n becomes the shown frame (mpKillcamReplayEvents, lerpFrac 0), and the view weapon fires with them.
    v.fireAgeMs = killcamFireAge(mp_->archive, n, follow);
    if (v.fireAgeMs >= 0) v.fireAgeMs += int(lerpFrac * float(kServerFrameMs));
    v.eye = c.eye;
    v.angles = c.viewAngles;
    v.kickInView = c.kickInView;
    if (p) // the previous frame to this one, like the live client interpolation
        for (int k = 0; k < 3; ++k) {
            v.eye[size_t(k)] = p->eye[size_t(k)] + (c.eye[size_t(k)] - p->eye[size_t(k)]) * lerpFrac;
            v.angles[size_t(k)] = lerpAngle(p->viewAngles[size_t(k)], c.viewAngles[size_t(k)], lerpFrac);
        }
    if (p) v.view = lerpMpViewState(p->view, c.view, lerpFrac, int(cur->timeMs - prev->timeMs));
    return v;
}

Vec3 World::mpKillcamViewOrigin(const MpKillcamView& v) {
    if (const MpTurretView tv = mpKillcamTurretView(v); tv.valid) return tv.origin;
    return v.eye;
}

bool World::mpKillcamApply(float lerpFrac) {
    mpKillcamRestore();
    if (!mp_ || mp_->localClient < 0) return false;
    const MpKillcamView v = mpKillcamView(lerpFrac);
    if (!v.active) return false;
    int ms = archiveMsOf(mp_->clients[size_t(mp_->localClient)].ent->obj->get("archivetime"));
    const int64_t n = archiveLookup(mp_->archive, ms, kServerFps);
    const ArchivedFrame* cur = mp_->archive.frame(n);
    const ArchivedFrame* prev = mp_->archive.frame(n - 1);
    if (!cur) return false;
    killcamSwapped_ = true;
    for (const auto& up : entities_) {
        Entity& e = *up;
        if (e.isSpawner || e.number < 0) continue;
        const ArchivedEntity* ae = cur->find(e.number);
        // A freed entity (a grenade that exploded since) is drawn while the shown frame has it: its removed flag is
        // cleared for the drawing and restored (entities stay in the list when removed).
        if (e.obj->removed && (!ae || e.isPlayer)) continue;
        const bool hasModel = e.obj->get("model").isString() && !e.obj->get("model").asString().empty();
        if (!ae && !hasModel) continue;
        KillcamSaved s;
        s.e = &e;
        s.origin = e.obj->get("origin");
        s.angles = e.obj->get("angles");
        s.model = e.obj->get("model");
        s.hidden = e.obj->get("$hidden");
        s.sessionstate = e.obj->get("sessionstate");
        s.client = mpClientOf(e);
        s.leanf = e.leanf;
        s.leanStance = e.leanStance;
        s.removed = e.obj->removed;
        e.obj->removed = false;
        if (!ae || e.number == v.killer) { // not in the frame, or the client whose eyes the camera uses
            e.obj->set("$hidden", Value(int32_t(1)));
            killcamSaved_.push_back(std::move(s));
            continue;
        }
        Vec3 org = ae->origin, ang = ae->angles;
        if (const ArchivedEntity* pe = prev ? prev->find(e.number) : nullptr)
            for (int k = 0; k < 3; ++k) {
                org[size_t(k)] = pe->origin[size_t(k)] + (ae->origin[size_t(k)] - pe->origin[size_t(k)]) * lerpFrac;
                ang[size_t(k)] = lerpAngle(pe->angles[size_t(k)], ae->angles[size_t(k)], lerpFrac);
            }
        e.obj->set("origin", Value(org));
        e.obj->set("angles", Value(ang));
        if (ae->turret && e.turret) { // the barrel as it pointed in that frame
            s.turretSwapped = true;
            s.turretPitch = e.turret->pitch;
            s.turretYaw = e.turret->yaw;
            s.turretFiring = e.turret->firing;
            e.turret->pitch = ae->turretPitch;
            e.turret->yaw = ae->turretYaw;
            e.turret->firing = ae->turretFiring;
        }
        e.obj->set("model", Value(ae->model));
        e.obj->set("$hidden", ae->hidden ? Value(int32_t(1)) : Value());
        s.attachments = e.attachments;
        e.attachments.clear();
        for (const auto& [m, t] : ae->attachments) e.attachments.push_back({m, t});
        s.swappedAnim = true;
        s.anim = std::move(e.anim);
        if (ae->tree) {
            e.anim = std::make_unique<AnimState>(*ae->tree, animLib_);
            auto& ns = e.anim->nodeStates();
            for (const auto& [i, st] : ae->anim)
                if (size_t(i) < ns.size()) ns[size_t(i)] = st;
        }
        // The frame before: the front end advances it by lerpFrac of a server frame, as it draws the live entities
        // (clientAnimState), so the archived bodies do not step at the server rate.
        if (const ArchivedEntity* pe = prev ? prev->find(e.number) : nullptr; pe && pe->tree && pe->tree == ae->tree) {
            s.prevAnim = std::make_unique<AnimState>(*pe->tree, animLib_);
            auto& ns = s.prevAnim->nodeStates();
            for (const auto& [i, st] : pe->anim)
                if (size_t(i) < ns.size()) ns[size_t(i)] = st;
        }
        if (e.isPlayer) {
            e.obj->set("sessionstate", Value(ae->sessionstate));
            // The archived body leans as the client's recorded view state did (docs/spec/mp-players.md "Lean and torso controls").
            e.leanf = 0.0f;
            if (s.client >= 0 && size_t(s.client) < cur->clients.size() && cur->clients[size_t(s.client)].active) {
                const MpViewState& cv = cur->clients[size_t(s.client)].view;
                e.leanf = cv.lean;
                if (prev && size_t(s.client) < prev->clients.size() && prev->clients[size_t(s.client)].active)
                    e.leanf = prev->clients[size_t(s.client)].view.lean + (cv.lean - prev->clients[size_t(s.client)].view.lean) * lerpFrac;
                e.leanStance = cv.viewHeightTarget <= 11 ? 2 : cv.viewHeightTarget <= 40 ? 1 : 0;
            }
            if (s.client >= 0) {
                MpPlayerAnim& pa = mp_->clients[size_t(s.client)].anim;
                s.weaponModel = pa.weaponModel;
                pa.weaponModel = ae->weaponModel;
            }
        }
        killcamSaved_.push_back(std::move(s));
    }
    return true;
}

const AnimState* World::mpKillcamPrevAnim(int number) const {
    for (const KillcamSaved& s : killcamSaved_)
        if (s.e && s.e->number == number) return s.prevAnim.get();
    return nullptr;
}

void World::mpKillcamRestore() {
    for (auto it = killcamSaved_.rbegin(); it != killcamSaved_.rend(); ++it) {
        Entity& e = *it->e;
        e.obj->set("origin", it->origin);
        e.obj->set("angles", it->angles);
        e.obj->set("model", it->model);
        e.obj->set("$hidden", it->hidden);
        if (it->turretSwapped && e.turret) {
            e.turret->pitch = it->turretPitch;
            e.turret->yaw = it->turretYaw;
            e.turret->firing = it->turretFiring;
        }
        e.obj->removed = it->removed;
        e.leanf = it->leanf;
        e.leanStance = it->leanStance;
        if (e.isPlayer) e.obj->set("sessionstate", it->sessionstate);
        if (it->swappedAnim) {
            e.attachments = std::move(it->attachments);
            e.anim = std::move(it->anim);
            if (e.isPlayer && it->client >= 0) mp_->clients[size_t(it->client)].anim.weaponModel = it->weaponModel;
        }
    }
    killcamSaved_.clear();
    killcamSwapped_ = false;
}

void World::mpSetSentOrigin(int client, const Vec3& live, const Vec3& sent) {
    if (!mp_ || client < 0 || size_t(client) >= mp_->clients.size()) return;
    MpClient& cl = mp_->clients[size_t(client)];
    cl.sentValid = true;
    cl.sentLive = live;
    cl.sentOrigin = sent;
}

void World::mpRecordSentPlaces(int timeMs, std::vector<std::pair<int, Vec3>> places, std::vector<std::pair<int, Vec3>> leans) {
    if (!mp_) return;
    mp_->sentLeans.record(timeMs, std::move(leans));
    mp_->sentPlaces.record(timeMs, std::move(places));
}

void World::mpClearSentOrigin(int client) {
    if (!mp_ || client < 0 || size_t(client) >= mp_->clients.size()) return;
    mp_->clients[size_t(client)].sentValid = false;
}

Vec3 World::mpSnapshotOrigin(int client) const {
    if (!mp_ || client < 0 || size_t(client) >= mp_->clients.size()) return Vec3{0, 0, 0};
    const MpClient& cl = mp_->clients[size_t(client)];
    if (!cl.ent) return Vec3{0, 0, 0};
    const Value o = cl.ent->obj->get("origin");
    const Vec3 org = o.isVector() ? o.asVector() : Vec3{0, 0, 0};
    // Moved since the place was set (a script, a spawn, a turret, a later command): the entity's own origin.
    if (!cl.sentValid || std::fabs(org[0] - cl.sentLive[0]) + std::fabs(org[1] - cl.sentLive[1]) + std::fabs(org[2] - cl.sentLive[2]) > 0.01f)
        return org;
    return cl.sentOrigin;
}

} // namespace iw2::game
