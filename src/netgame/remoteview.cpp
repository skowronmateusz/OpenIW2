// Client side of the network game; implemented from the spec (docs/spec/net.md section 11, docs/spec/mp-hud.md).
#include "game/mpchat.h"
#include "netgame/remoteview.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "game/bytedirs.h"
#include "game/mphud.h"
#include "net/netfields.h"
#include "net/playerstate.h"
#include "netgame/netcombat.h"
#include "netgame/netmove.h"
#include "netgame/netshot.h"
#include "game/clienttime.h"
#include "netgame/worldgame.h"
#include "util/log.h"

namespace iw2::netgame {

using script::Value;

namespace {
int32_t getI(const std::vector<uint8_t>& v, int off) {
    int32_t i = 0;
    if (off + 4 <= int(v.size())) std::memcpy(&i, v.data() + off, 4);
    return i;
}
float getF(const std::vector<uint8_t>& v, int off) {
    float f = 0;
    if (off + 4 <= int(v.size())) std::memcpy(&f, v.data() + off, 4);
    return f;
}
const std::string* cfg(const std::map<int, std::string>& cs, int index) {
    auto it = cs.find(index);
    return it == cs.end() ? nullptr : &it->second;
}
// The map entity an entity number stands for. The server numbers a map entity 71 + its place in the map's entity list while that
// stays in the map range; one placed late in a long list (mp_brecourt, mp_burgundy, mp_farmhouse, mp_rhine, mp_trainstation) takes
// a free number instead and says its place in the constantLight of its entity state, which map entities do not otherwise use
// (docs/spec/net.md section 11, "Map entities late in the map list"). The place of the map entity a wire number stands for, 0 when
// it is none.
int mapPlaceOfWire(const std::map<int, std::vector<uint8_t>>& entities, int wire) {
    if (wire < kFirstMapEntity || wire >= 1022) return 0;
    if (const auto st = entities.find(wire); st != entities.end())
        if (const int place = getI(st->second, 128); place > 0) return place;
    return wire - kFirstMapEntity + 1;
}
template <class W> auto* turretByWire(W& w, const std::map<int, std::vector<uint8_t>>& entities, int wire) {
    using E = std::conditional_t<std::is_const_v<W>, const game::Entity, game::Entity>;
    const int place = mapPlaceOfWire(entities, wire);
    for (const auto& e : w.entities())
        if (place > 0 && e->mapIndex == place && e->turret) return static_cast<E*>(e.get());
    return static_cast<E*>(nullptr);
}
// The body model (+8) and attached models (+12..+32) of a client state as model names (docs/spec/net.md section 11).
void clientModels(const std::vector<uint8_t>& st, const std::map<int, std::string>& cs, std::string& model,
                  std::vector<std::string>& attachments) {
    if (const int mi = getI(st, 8) & 0xff; mi > 0)
        if (const std::string* n = cfg(cs, kModelConfigstrings + mi - 1)) model = *n;
    for (int a = 0; a < 6; ++a)
        if (const int ai = getI(st, 12 + 4 * a); ai > 0)
            if (const std::string* n = cfg(cs, kModelConfigstrings + ai - 1)) attachments.push_back(*n);
}
// A model with a moving trajectory: its pose at time t (the snapshot's origin is the trajectory base).
void trajectoryPose(const std::vector<uint8_t>& es, int t, game::World::RemoteModel& m) {
    const Trajectory pos = readTrajectory(es, kPosTrajectory);
    if (!trajectoryMoves(pos)) return;
    m.trajectory = true;
    float o[3];
    evaluateTrajectory(pos, t, o);
    m.origin = {o[0], o[1], o[2]};
    if (const Trajectory apos = readTrajectory(es, kAposTrajectory); trajectoryMoves(apos)) {
        float a[3];
        evaluateTrajectory(apos, t, a);
        m.angles = {a[0], a[1], a[2]};
    }
}
const char* teamName(int t) { return t == 1 ? "axis" : t == 2 ? "allies" : t == 3 ? "spectator" : "none"; }
}  // namespace

bool RemoteView::clientInfo(const net::ClientSnapshot& snap, int client, std::string& name, int& team) {
    const auto cs = snap.clients.find(client);
    if (cs == snap.clients.end()) return false;
    name = clientStateName(cs->second);
    team = getI(cs->second, 4) & 3;
    return true;
}

std::string RemoteView::statusIconMaterial(const std::map<int, std::string>& configstrings, int index) {
    if (index < 1 || index > 8) return {};
    const auto it = configstrings.find(kStatusIconConfigstrings + index - 1);
    return it == configstrings.end() ? std::string() : it->second;
}

std::vector<game::World::RemotePlayer> RemoteView::players(const net::ClientSnapshot& a, const net::ClientSnapshot& b,
                                                           float frac, int self, const std::map<int, std::string>& cfgs) {
    // The last frames of a killcam: the newer snapshot is live already, the drawn time is still in the replay.
    if (following(a) && !following(b)) return players(a, a, frac, self, cfgs);
    std::vector<game::World::RemotePlayer> out;
    const auto now = interpolateEntities(a, b, frac);
    // In the killcam (the follow bit) the server sends the local client's own entity at its archived place: it is drawn
    // as a puppet in a slot of its own.
    const bool replay = following(b);
    // Following another client (a spectator's follow view or the killcam) the player state is the followed client's: its view
    // is the camera, so its own body is not drawn, as the local player's is not (the killcam's entity list lacks it already).
    const int followed = replay && b.ps.size() >= 252 ? getI(b.ps, 204) : -1;
    for (const RemoteEntity& e : now) {
        if (e.eType != kEtPlayer || (e.clientNum == self && !replay)) continue;
        if (e.clientNum == followed && e.clientNum != self) continue;
        const auto& es = b.entities.at(e.number);
        game::World::RemotePlayer rp;
        rp.client = e.clientNum == self ? kOwnBodySlot : worldSlot(e.clientNum, self);
        rp.origin = {e.origin[0], e.origin[1], e.origin[2]};
        rp.yaw = e.angles[1];
        rp.velocity = {getF(es, 36), getF(es, 40), getF(es, 44)};  // pos.trDelta
        const int flags = getI(es, 8);
        rp.dead = (flags & kEfDead) != 0;
        rp.hidden = (flags & kEfHidden) != 0;
        rp.viewHeight = (flags & kEfProne) ? 11 : (flags & kEfCrouch) ? 40 : 60;
        rp.legsAnim = getI(es, 204) & 1023; // the server's climb / mantle / jump animation (docs/spec/mp-players.md)
        // On a map turret: eFlags 0x300 and the turret's number in otherEntityNum (lnxded 0x80dfe76..0x80dfe91).
        if (const int other = getI(es, 116) & 1023; (flags & 0x300) && other >= kFirstMapEntity && other < 1022)
            rp.turretMapIndex = mapPlaceOfWire(b.entities, other);
        rp.firing = (flags & kEfFiring) != 0;
        rp.aiming = (flags & kEfAiming) != 0;
        rp.pinged = (flags & int(game::kMpEfPinged)) != 0;
        rp.lean = getF(es, 212);  // leanf (the player state's leanf, copied at 0x80dfeff)
        // solid (+156): x/y half size, down, up + 32 in three bytes (docs/spec/net.md section 11)
        if (const int solid = getI(es, 156); solid && solid != 0xffffff) rp.boxHeight = float(((solid >> 16) & 0xff) - 32);
        if (const auto cs = b.clients.find(e.clientNum); cs != b.clients.end()) {
            rp.name = clientStateName(cs->second);
            rp.team = teamName(getI(cs->second, 4) & 3);
            clientModels(cs->second, cfgs, rp.model, rp.attachments);
        }
        out.push_back(rp);
    }
    return out;
}

void RemoteView::playerEvents(game::World& w, const net::ClientSnapshot& snap, const std::map<int, std::string>& cs, int self) {
    // Only a snapshot newer than the last one checked (as turretEvents): the caller hands the drawn pair's newer
    // snapshot, and an older ring would play its last events again.
    if (!snap.valid || !newerSnapshot(snap.messageNum, lastEventSnapshot_, eventSeq_)) return;
    // A killcam starting or ending swaps the puppets' rings between the live and the archived ones (docs/spec/mp-hud.md
    // "The recorded view state"): the first rings of the other side are a new start, not missed events.
    // A live follow keeps the live rings, so it starts and ends without that.
    const bool follow = following(snap), replay = killcam(snap);
    if (replay != lastEventsReplay_) eventSeq_.clear();
    lastEventsReplay_ = replay;
    for (const auto& [number, es] : snap.entities) {
        if ((getI(es, 4) & 0xff) != kEtPlayer) continue;
        const int client = getI(es, 144) & 0xff;
        const std::string weapon = weaponNameFromList(cs, getI(es, 200));
        // The own body of a killcam replay (docs/spec/mp-hud.md "Network clients"): to the 1.3 client it is a player entity like the
        // others (the snapshot's player state is the followed client's), so its archived weapon and events play: its shots, its
        // reloads, its steps and its grenade throw as the killer saw them. Out of a killcam the server sends no own entity.
        if (client == self && !follow) continue;
        const int slot = client == self ? kOwnBodySlot : worldSlot(client, self);
        w.mpSetRemotePlayerWeapon(slot, weapon);
        if (static const bool rt = std::getenv("IW2_REMOTE_TRACE") != nullptr; rt) { // debug: the drawn weapon (docs/debug-flags.md)
            static std::map<int, std::string> lastWeapon;
            if (lastWeapon[client] != weapon)
                log::tracef("remote", "remotetrace snap=%d client=%d weapon=%s\n", snap.serverTime, client, weapon.c_str());
            lastWeapon[client] = weapon;
        }
        const int seq = getI(es, 164) & 0xff;
        auto it = eventSeq_.find(client);
        if (it == eventSeq_.end()) {  // first sight: the events already in the ring are old
            eventSeq_[client] = seq;
            continue;
        }
        int from = it->second;
        if (((seq - from) & 0xff) > 4) from = (seq - 4) & 0xff;  // more than the ring holds were missed
        for (int s = from; s != seq; s = (s + 1) & 0xff) {
            const int ev = getI(es, 168 + 4 * (s & 3));
            const int parm = getI(es, 184 + 4 * (s & 3));
            const std::string pn = weaponNameFromList(cs, parm);
            w.mpRemotePlayerEvent(slot, ev, pn.empty() ? weapon : pn, getF(es, 60));
        }
        it->second = seq;
    }
}

std::map<std::string, std::string> RemoteView::syncedDvars(const std::map<int, std::string>& cs) {
    std::map<std::string, std::string> out;
    for (int i = 0; i < kDvarConfigstringCount; ++i) {
        const auto n = cs.find(kDvarNameConfigstrings + i);
        if (n == cs.end() || n->second.empty()) continue;
        const auto v = cs.find(kDvarValueConfigstrings + i);
        out[n->second] = v == cs.end() ? std::string() : v->second;
    }
    return out;
}

bool RemoteView::following(const net::ClientSnapshot& snap) {
    return snap.ps.size() >= 252 && (getI(snap.ps, 12) & kPmfFollow) != 0;
}

bool RemoteView::killcam(const net::ClientSnapshot& snap) {
    return snap.ps.size() >= size_t(kPsFrameDeltaTime) + 4 && getI(snap.ps, kPsFrameDeltaTime) != 0;
}

bool RemoteView::followView(const net::ClientSnapshot& a, const net::ClientSnapshot& b, float frac, float eye[3],
                            float angles[3]) {
    if (!following(a) && !following(b)) return false;
    // The newer snapshot no longer follows: the drawn time is still in the replay, the view stays on the last followed state.
    const net::ClientSnapshot& to = following(b) ? b : a;
    const net::ClientSnapshot& from = following(a) ? a : b;
    float f = std::clamp(frac, 0.0f, 1.0f);
    // openiw2: another followed client (ps clientNum, +204) or a respawn (the teleport bit 2 of eFlags, +160, toggled by
    // every spawn) is not interpolated across: the newer state alone (docs/spec/mp-spectate.md).
    if (getI(from.ps, 204) != getI(to.ps, 204) || ((getI(from.ps, 160) ^ getI(to.ps, 160)) & 2)) f = 1.0f;
    for (int i = 0; i < 3; ++i) {
        const float o0 = getF(from.ps, 20 + 4 * i), o1 = getF(to.ps, 20 + 4 * i);
        const float a0 = getF(from.ps, 232 + 4 * i), a1 = getF(to.ps, 232 + 4 * i);
        eye[i] = o0 + (o1 - o0) * f;
        angles[i] = a0 + std::remainder(a1 - a0, 360.0f) * f;
    }
    const float h0 = getF(from.ps, 248), h1 = getF(to.ps, 248);
    eye[2] += h0 + (h1 - h0) * f;
    return true;
}

void RemoteView::followEvents(game::World& w, const net::ClientSnapshot& snap, const std::map<int, std::string>& cs,
                              int64_t nowMs) {
    if (!snap.valid || snap.messageNum == lastFollowSnapshot_) return;
    lastFollowSnapshot_ = snap.messageNum;
    if (!following(snap)) { // the counts stay for the last drawn frames of the replay, a new killcam clears them
        followSeq_ = -1;
        return;
    }
    const int seq = getI(snap.ps, 164) & 0xff;
    // Another followed client (clientNum +204) or another life of it (spawn count stats[5], +320) is a change of identity
    // (docs/spec/mp-hud.md "Change of identity"): the old player state is overwritten with the new one before the event
    // comparison, so the events already in the new state's ring are not played (no shot, impact or sound of a switch).
    const int client = getI(snap.ps, 204), spawn = getI(snap.ps, 320) & 0xff;
    const bool identity = followSeq_ >= 0 && (client != followClient_ || spawn != followSpawn_);
    followClient_ = client;
    followSpawn_ = spawn;
    if (identity) {
        followSeq_ = seq;
        return;
    }
    if (followSeq_ < 0) {  // the first followed snapshot: the events already in the ring are older than the replay
        followSeq_ = seq;
        followFires_ = 0;
        followFireMs_ = -1;
        return;
    }
    int from = followSeq_;
    if (((seq - from) & 0xff) > 4) from = (seq - 4) & 0xff;
    float eye[3], ang[3];
    followView(snap, snap, 1.0f, eye, ang);
    const float pr = ang[0] * float(M_PI) / 180.0f, yr = ang[1] * float(M_PI) / 180.0f;
    const game::Vec3 fwd{std::cos(pr) * std::cos(yr), std::cos(pr) * std::sin(yr), -std::sin(pr)};
    for (int s = from; s != seq; s = (s + 1) & 0xff) {
        const int ev = getI(snap.ps, 168 + 4 * (s & 3));
        std::string weapon = weaponNameFromList(cs, getI(snap.ps, 184 + 4 * (s & 3)));
        if (weapon.empty()) weapon = weaponNameFromList(cs, getI(snap.ps, 212));
        if (ev != kEvFireWeapon && ev != kEvFireWeaponLastShot) {
            w.mpRemoteFollowEvent(ev, weapon); // reload, melee, throw: the sound the own view would play
            continue;
        }
        w.mpRemoteFollowShot(weapon, {eye[0], eye[1], eye[2]}, fwd, ev == kEvFireWeaponLastShot);
        ++followFires_;
        followLastShot_ = ev == kEvFireWeaponLastShot;
        followFireMs_ = nowMs;
    }
    followSeq_ = seq;
}

game::World::MpKillcamView RemoteView::killcamView(const net::ClientSnapshot& a, const net::ClientSnapshot& newer, float frac,
                                                   const std::map<int, std::string>& cs, int64_t nowMs,
                                                   const game::World* world) const {
    game::World::MpKillcamView v;
    float eye[3], ang[3];
    if (!followView(a, newer, frac, eye, ang)) return v;
    const net::ClientSnapshot& b = following(newer) ? newer : a;
    v.active = true;
    v.replay = killcam(b);
    v.eye = {eye[0], eye[1], eye[2]};
    v.angles = {ang[0], ang[1], ang[2]};
    const int wn = getI(b.ps, 212);
    v.weapon = weaponNameFromList(cs, wn);
    if (const int hi = getI(b.ps, 228); hi > 0)
        if (const std::string* n = cfg(cs, kModelConfigstrings + hi - 1)) v.hands = *n;
    v.health = getI(b.ps, 300);
    v.maxHealth = getI(b.ps, 308);
    // The clip and stock the server put in the followed weapon's ammo slots (the only ones it fills in the killcam).
    for (int i = 0; i < 64; ++i) {
        v.stock = std::max(v.stock, getI(b.ps, 324 + 4 * i));
        v.clip = std::max(v.clip, getI(b.ps, 836 + 4 * i));
    }
    v.fireCount = followFires_;
    v.lastShot = followLastShot_;
    if (followFireMs_ >= 0 && nowMs - followFireMs_ < 2000) v.fireAgeMs = game::elapsedMs(nowMs, followFireMs_);
    v.lerpFrac = std::clamp(frac, 0.0f, 1.0f);
    v.frameTimeMs = b.serverTime;
    // The followed client (the copied player state's clientNum) in world slots, and the recorded view state the server
    // wrote into the followed player state (docs/spec/mp-hud.md "The recorded view state").
    v.client = getI(b.ps, 204);
    v.spawnCount = getI(b.ps, 320) & 0xff;
    v.kickInView = getI(b.ps, kPsFollowKick) == kFollowKickInView;
    // The recorded view state the server wrote into a followed player state.
    auto viewState = [&](const net::ClientSnapshot& snap) {
        game::MpViewState vs;
        const int pmf = getI(snap.ps, 12);
        vs.weapon = weaponNameFromList(cs, getI(snap.ps, 212));
        vs.weaponState = getI(snap.ps, 216) & 31;
        const int off = getI(snap.ps, 208);
        vs.viewWeapon = vs.weaponState >= 12 && vs.weaponState <= 16 && off > 0 ? weaponNameFromList(cs, off) : vs.weapon;
        vs.animKey = game::viewAnimKeyName(getI(snap.ps, 1488));
        vs.animMs = getI(snap.ps, 224);
        vs.adsFrac = getF(snap.ps, 220);
        vs.adsHeld = (pmf & kPmfAds) != 0;
        vs.bobCycle = getI(snap.ps, 8) & 0xff;
        vs.velocity = {getF(snap.ps, 32), getF(snap.ps, 36), getF(snap.ps, 40)};
        vs.viewHeightTarget = getI(snap.ps, 244);
        vs.viewHeight = getF(snap.ps, 248);
        vs.lean = getF(snap.ps, 76);
        vs.aimSpread = getF(snap.ps, 1492);
        return vs;
    };
    // Between the drawn snapshots as CG_InterpolatePlayerState (0x4de7c0) interpolates the followed player state, so
    // the view weapon's animation, aim and bob advance with every rendered frame (docs/spec/mp-hud.md).
    // The followed player state's event ring with the parameters (steps, landings for the view offsets).
    v.psRing.sequence = getI(b.ps, 164) & 0xff;
    for (size_t i = 0; i < 4; ++i) {
        v.psRing.events[i] = getI(b.ps, 168 + 4 * int(i));
        const int parm = getI(b.ps, 184 + 4 * int(i));
        // A weapon event's parameter is the weapon's index, the others' a number (game::mpev::carriesWeapon).
        if (game::mpev::carriesWeapon(v.psRing.events[i])) v.psRing.weapons[i] = weaponNameFromList(cs, parm);
        else v.psRing.parms[i] = parm;
    }
    v.view = viewState(b);
    if (&b == &newer && following(a) && a.serverTime < b.serverTime)
        v.view = game::lerpMpViewState(viewState(a), v.view, v.lerpFrac, int(b.serverTime - a.serverTime));
    v.ads = v.view.adsHeld;
    // The followed client on a map turret (docs/spec/mp-hud.md "A turret user in the killcam"): the copied eFlags carry
    // its turret bits, viewLockMode and viewLockEntity the turret.
    if (const int ef = getI(b.ps, 160); ef & 0x300) {
        v.turretBits = uint32_t(ef) & 0x300u;
        v.viewLocked = getI(b.ps, 1424);
        const int lockEnt = getI(b.ps, 1428);
        if (world)
            if (const game::Entity* t = turretByWire(*world, b.entities, lockEnt)) v.turretEntity = t->number;
    }
    v.ring.sequence = getI(b.ps, 164) & 0xff;
    for (int i = 0; i < 4; ++i) {
        v.ring.events[size_t(i)] = getI(b.ps, 168 + 4 * i);
        v.ring.weapons[size_t(i)] = weaponNameFromList(cs, getI(b.ps, 184 + 4 * i));
    }
    return v;
}

int RemoteView::stance(const net::ClientSnapshot& snap) {
    const int f = getI(snap.ps, 12);
    return (f & kPmfProne) ? 2 : (f & kPmfCrouch) ? 1 : 0;
}

void RemoteView::damageFeedback(game::World& w, const std::vector<const net::ClientSnapshot*>& snaps) {
    for (const net::ClientSnapshot* s : snaps) {
        if (!s || !s->valid || s->ps.size() < 324) continue;
        // Not newer than the last one seen: skipped; a much older number is a new connection (as for the event rings),
        // whose first player state counts as another identity.
        if (feedbackSnapshot_ >= 0 && s->messageNum <= feedbackSnapshot_) {
            if (feedbackSnapshot_ - s->messageNum < 1000) continue;
            psIdentity_ = -1;
        }
        feedbackSnapshot_ = s->messageNum;
        const std::vector<uint8_t>& ps = s->ps;
        const int identity = (getI(ps, 204) & 0xff) | ((getI(ps, 320) & 0xff) << 8);
        if (identity != psIdentity_) w.mpRemoteIdentityChanged(getI(ps, 284) & 0xff);
        else w.mpSetRemoteDamageFeedback(getI(ps, 284) & 0xff, getI(ps, 288) & 0xff, getI(ps, 292) & 0xff, getI(ps, 296) & 0x7f);
        psIdentity_ = identity;
    }
}

void RemoteView::apply(game::World& w, const net::ClientSnapshot& snap, const std::map<int, std::string>& cs, int self,
                       int64_t worldTimeMs, PredictedAmmo* predicted) {
    if (!snap.valid || snap.messageNum == lastSnapshot_) return;
    lastSnapshot_ = snap.messageNum;
    const std::vector<uint8_t>& ps = snap.ps;
    auto weaponName = [&](int i) -> std::string {
        return weaponNameFromList(cs, i);
    };

    // The cursor hint (ps hintType +0x598, hintStringIndex +0x59c): a network client shows the server's hint, not one
    // found in its own copy of the map, whose entities the server's scripts may have removed (docs/spec/net.md section 11).
    {
        const int idx = getI(ps, 1436);
        const std::string* text = idx >= 0 && idx < kHintConfigstringCount ? cfg(cs, kHintConfigstrings + idx) : nullptr;
        const int hint = getI(ps, 1432) & 0xff;
        w.mpSetRemoteWeapon(weaponName(getI(ps, 212))); // the weapon the pickup prompt compares with (the player state's, not the view model's)
        w.mpSetRemoteUseHint(hint, text ? *text : std::string(), hint > 4 ? weaponName(hint - 4) : std::string());
    }

    // A map turret the server put this client on (docs/spec/turrets.md "Multiplayer"): eFlags 0x300 bits, viewLockMode
    // (+1424) and the turret's entity number in viewLockEntity (+1428). Not while following another client.
    {
        const int ef = getI(ps, 160), lockEnt = getI(ps, 1428);
        game::Entity* turret = nullptr;
        if ((ef & 0x300) && !following(snap)) turret = turretByWire(w, snap.entities, lockEnt);
        w.mpSetRemoteTurret(turret, turret ? uint32_t(ef) : 0u, getI(ps, 1424));
        // The followed client's turret (a follow view or a killcam: the player state is his): its shots flash as the own.
        game::Entity* shown = nullptr;
        if ((ef & 0x300) && following(snap)) shown = turretByWire(w, snap.entities, lockEnt);
        w.mpSetRemoteFollowTurret(shown);
    }

    // The local player's shell shock (ps+0x5d8 index, +0x5dc start in server time, +0x5e0 duration): the name is the
    // configstring of the index; the start moves to the world's clock like the HUD times.
    {
        // The start moves onto the client clock once per shock (a new index, start or duration) and then stays: a start
        // converted again with every snapshot would move with the measured clock offset and replay the shock's end sound
        // (docs/spec/mp.md "Per-client player state").
        const int index = getI(ps, 1496) & 15;
        const std::string* name = index ? cfg(cs, kShockConfigstrings + index) : nullptr;
        const std::array<int, 3> shock{index, getI(ps, 1500), getI(ps, 1504) & 0xffff};
        if (shock != shock_) {
            shock_ = shock;
            shockStartMs_ = int64_t(shock[1]) + (worldTimeMs - snap.serverTime);
        }
        w.mpSetRemoteShellShock(name ? *name : std::string(), shockStartMs_, shock[2]);
    }

    // The local player: health, team, name, inventory.
    if (game::Entity* p = w.player()) {
        p->obj->set("health", Value(getI(ps, 300)));
        // The hands model: viewModel (ps+0xe4) is a model index (docs/spec/net.md section 11); the front end draws
        // the hands the player's $viewmodel names, as for setviewmodel in a local game.
        if (const int vm = getI(ps, 228) & 0xff; vm > 0)
            if (const std::string* n = cfg(cs, kModelConfigstrings + vm - 1)) p->obj->set("$viewmodel", Value(*n));
        p->obj->set("maxhealth", Value(getI(ps, 308)));
        // The damage feedback of the snapshot's player state (red flash, view kick, hit direction icons), the followed
        // client's while following. A player state of another client or another life (clientNum, or the spawn count in
        // stats[5]) is no new damage: the cgame overwrites the old state with it and runs its respawn reset (docs/spec/mp-hud.md
        // "Hit direction and damage feedback").
        damageFeedback(w, {&snap});
        if (const auto c = snap.clients.find(self); c != snap.clients.end()) {
            p->obj->set("name", Value(clientStateName(c->second)));
            p->obj->set("sessionteam", Value(std::string(teamName(getI(c->second, 4) & 3))));
        }
        game::Inventory& inv = w.inventory(*p);
        inv.owned.clear();
        inv.ammo.clear();
        inv.clip.clear();
        const std::vector<std::string> list = weaponList(cs);
        // The server's counters, with the shots and reloads of the commands it has not run yet on top (docs/spec/net.md
        // section 10): those are what the HUD draws.
        PredictedAmmo::Counters counters;
        for (int i = 0; i < 64; ++i) {
            if (!((uint32_t(getI(ps, 1348 + 4 * (i / 32))) >> (i % 32)) & 1u)) continue;
            const std::string wn = weaponName(i);
            if (wn.empty()) continue;
            inv.owned.insert(wn);
            const int as = weaponAmmoSlot(w, list, wn, false), cs2 = weaponAmmoSlot(w, list, wn, true);
            if (as >= 0 && as < 64) counters.stock[weaponAmmoName(w, wn, false)] = getI(ps, 324 + 4 * as);
            if (cs2 >= 0 && cs2 < 64) counters.clip[weaponAmmoName(w, wn, true)] = getI(ps, 836 + 4 * cs2);
        }
        if (predicted) predicted->adjust(readPs(ps).commandTime, counters);
        inv.ammo = std::move(counters.stock);
        inv.clip = std::move(counters.clip);
        const int slots = getI(ps, 1364);
        inv.slot[1] = weaponName((slots >> 8) & 0xff);
        inv.slot[2] = weaponName((slots >> 16) & 0xff);
        const std::string cur = weaponName(getI(ps, 212));
        if (!cur.empty() && inv.owned.count(cur)) p->obj->set("$weapon", Value(cur));
        else if (inv.owned.empty()) p->obj->set("$weapon", Value());
        inv.offhand = inv.owned.count(weaponName(getI(ps, 208))) ? weaponName(getI(ps, 208)) : std::string();
    }

    // HUD elements: the archived part (+5928) first, then the other (+1960), as the original's client lists them
    // (docs/spec/ui.md "Order of the elements").
    std::vector<script::ObjectPtr> hud;
    const int64_t offset = worldTimeMs - snap.serverTime;
    for (int base : {net::kPsArchivalHudElemsOffset, net::kPsHudElemsOffset})
        for (int i = 0; i < net::kPsHudElemCount; ++i) {
            if (base + (i + 1) * net::kHudElemSize > int(ps.size())) break;
            auto h = decodeHudElem(ps.data() + base + i * net::kHudElemSize, [&] { return w.vm().newObject("hudelem"); }, cs, offset);
            if (!h) break;
            hud.push_back(std::move(h));
        }
    w.mpSetRemoteHud(std::move(hud));

    // Objectives.
    std::array<game::Objective, 16> objs{};
    for (int i = 0; i < 16; ++i) {
        const int o = net::kPsObjectivesOffset + i * net::kObjectiveSize;
        game::Objective& ob = objs[size_t(i)];
        ob.state = getI(ps, o);
        if (ob.state == 0) continue;
        ob.positions[0] = {getF(ps, o + 4), getF(ps, o + 8), getF(ps, o + 12)};
        const int t = getI(ps, o + 20);
        ob.team = t == 1 ? "axis" : t == 2 ? "allies" : std::string();
        if (const std::string* m = getI(ps, o + 24) > 0 ? cfg(cs, kMaterialConfigstrings + getI(ps, o + 24) - 1) : nullptr) ob.icon = *m;
    }
    w.mpSetRemoteObjectives(objs);

    // The bodies' own copies of their clients' info (docs/spec/net.md section 11 "Entities").
    bodies_.update(snap, cs);
    // The killcam starts or ends: the server sends an explosion event with a negative age (time2) first. The effects running are
    // dropped, then the explosions of the seed in this snapshot begin again at their age.
    for (const auto& [number, es] : snap.entities)
        if ((getI(es, 4) & 0xff) == kEtEvents + kEventGrenadeExplode && getI(es, 88) < 0 && seenEvents_.insert({number, getI(es, 84)}).second)
            w.mpRemoteFxReset(getI(es, 88) == -1, int(getF(es, 24))); // -1 starts the killcam (origin x: its delay), -2 ends it
    // Entities: obituary events (once each) and script models.
    std::vector<game::World::RemoteModel> models;
    std::set<std::pair<int, int>> live;
    struct BoltedFx {
        std::pair<int, int> key;
        std::string path, tag;
        int wire;
        game::Vec3 at, forward;
        int ageMs;
    };
    std::vector<BoltedFx> bolted; // the script effects bolted to an entity: played when the entity is known
    for (const auto& [number, es] : snap.entities) {
        const int type = getI(es, 4) & 0xff;
        if (type == kEtEvents + kEventObituary) {
            const std::pair<int, int> key{number, getI(es, 84)};
            live.insert(key);
            if (seenEvents_.count(key)) continue;
            game::MpObituary ob;
            const int vic = getI(es, 116) & 1023;
            ob.victim = worldSlot(vic, self);
            const int att = getI(es, 120) & 1023;
            ob.attacker = att >= 1022 ? -1 : worldSlot(att, self);
            // The names and teams from the client states (the client info the obituary reads, docs/spec/mp-hud.md),
            // not from the puppets: a dead victim's player entity may already be out of the snapshot.
            ob.hasClientInfo = true;
            clientInfo(snap, vic, ob.victimName, ob.victimTeam);
            if (att < 1022) clientInfo(snap, att, ob.attackerName, ob.attackerTeam);
            const int b = getI(es, 160) & 0xff;
            ob.modByte = (b & 0x80) != 0;
            if (ob.modByte) ob.mod = b & 0x7f;
            else ob.weapon = weaponName(b);
            w.mpPushRemoteObituary(ob);
        } else if (type == kEtEvents + kEventGrenadeExplode || type == kEtEvents + kEventRocketExplode) {
            // A missile explosion (docs/spec/net.md section 13): its sounds and effects once, without damage.
            const std::pair<int, int> key{number, getI(es, 84)};
            live.insert(key);
            if (seenEvents_.count(key)) continue;
            w.mpRemoteExplosion(type == kEtEvents + kEventRocketExplode, weaponNameFromList(cs, getI(es, 200)),
                                {getF(es, 24), getF(es, 28), getF(es, 32)}, {getF(es, 92), getF(es, 96), getF(es, 100)},
                                getI(es, 136) & 0xff, getI(es, 88)); // time2: the age of a killcam seed's explosion
        } else if (type == kEtEvents + kEventScriptFx) {
            // A script effect (playfx): at the event's point along its direction; time2 is the age of a killcam's seed.
            const std::pair<int, int> key{number, getI(es, 84)};
            live.insert(key);
            if (seenEvents_.count(key)) continue;
            const std::string* fx = cfg(cs, kEffectConfigstrings + (getI(es, 160) & 0xff) - 1);
            if (!fx) {
                live.erase(key); // its configstring may still be on its way
                continue;
            }
            if (const int owner = getI(es, 116); owner > 0) {
                // Bolted to an entity's tag (playfxontag, a rocket's trail): the entity is resolved once the snapshot's models are in.
                const std::string* tag = cfg(cs, kStringConfigstrings + getI(es, 216) - 1);
                if (!tag) {
                    live.erase(key);
                    continue;
                }
                live.erase(key);
                bolted.push_back({key, *fx, *tag, owner - 1, {getF(es, 24), getF(es, 28), getF(es, 32)}, {getF(es, 92), getF(es, 96), getF(es, 100)}, getI(es, 88)});
                continue;
            }
            w.mpRemoteScriptFx(*fx, {getF(es, 24), getF(es, 28), getF(es, 32)}, {getF(es, 92), getF(es, 96), getF(es, 100)}, getI(es, 88));
        } else if (type == kEtLoopFx) { // a looped effect: again every repeat delay (angles2[1], ms)
            if (const std::string* fx = cfg(cs, kEffectConfigstrings + getI(es, 216) - 1))
                w.mpRemoteLoopFx(number, *fx, {getF(es, 24), getF(es, 28), getF(es, 32)}, int(getF(es, 108)));
        } else if (type == kEtEvents + kEventScriptSound || type == kEtEvents + kEventScriptSoundMaster) {
            // A script sound (playSound / playSoundAsMaster of an entity, docs/spec/net.md section 13 "Script sound events"): played once
            // at the event's origin, by every client including the speaker's. Its sound's configstring may still be on its way: not
            // marked as seen then, so a later snapshot of the event's life plays it.
            const std::pair<int, int> key{number, getI(es, 84)};
            if (seenEvents_.count(key)) {
                live.insert(key);
                continue;
            }
            const int si = getI(es, 160) & 0xff;
            const std::string* name = si > 0 ? cfg(cs, kSoundConfigstrings + si - 1) : nullptr;
            if (!name || name->empty()) continue;
            live.insert(key);
            // openiw2: otherEntityNum names the speaking client + 1 (its puppet's mouth moves, the local player's own line moves
            // none) or says that the sound is not a client's; 0 from a 1.3 server says nothing (docs/spec/facial.md "OpenIW2
            // extra: MP talking faces").
            const int named = getI(es, 116);
            int speaker = named == 0 ? game::World::kSpeakerUnknown : game::World::kSpeakerAbsent;
            if (const int sc = named - 1; sc >= 0 && sc < 64) {
                // In a killcam the local client's own body is a puppet in a slot of its own; there it is drawn and talks.
                const int slot = sc == self && following(snap) ? kOwnBodySlot : worldSlot(sc, self);
                const game::Entity* se = slot == 0 ? w.player() : w.mpClientEntity(slot);
                speaker = se ? se->number : game::World::kSpeakerAbsent;
            }
            w.mpRemoteEntitySound(*name, {getF(es, 24), getF(es, 28), getF(es, 32)}, getI(es, 88), speaker);
        } else if (const int ev = type - kEtEvents; ev >= kEventBulletHitSpread && ev <= kEventBulletHitClientLarge && ev != 0xb8) {
            // A bullet impact (docs/spec/net.md section 13): its sound, effects, the shooter's tracer once, without damage. The client's
            // own shots are not played from here: its prediction already made them (a 1.3 client has no such prediction and plays them).
            // The exception is a hit on a player: the prediction draws none, the server's event is the flesh impact, so it comes in
            // the snapshot that brings the hit marker ("Bullet hit events").
            const std::pair<int, int> key{number, getI(es, 84)};
            live.insert(key);
            if (seenEvents_.count(key)) continue;
            const int shooter = getI(es, 116) & 1023;
            const int surface = getI(es, 136) & 0xff, normalByte = getI(es, 160) & 0xff, reflectByte = getI(es, 216) & 0xff;
            const bool clientHit = ownClientHit(ev, surface, normalByte, reflectByte);
            // In a killcam nothing is predicted: the own body's archived shots are played like the others'.
            const bool replay = following(snap);
            if (shooter == self && !clientHit && !replay) continue;
            // A turret's bullet (its source entity is the turret). The shown turret's shots are traced here (the own gun's
            // predicted shots, and every gun's while following: turretEvents), so their events are not played again; the own
            // gun's hit on a player is the same exception, without a second tracer.
            const game::Entity* gun = turretByWire(w, snap.entities, shooter);
            const bool ownGun = gun && !following(snap) && w.playerTurretEntity() == gun;
            if (gun && (following(snap) || (ownGun && !clientHit))) continue;
            w.mpRemoteBulletHit(ev, {getF(es, 24), getF(es, 28), getF(es, 32)}, game::byteToDir(normalByte), game::byteToDir(reflectByte),
                                surface, shooter >= 64 ? -1 : shooter == self && replay ? kOwnBodySlot : worldSlot(shooter, self), ownGun ? nullptr : gun,
                                getI(es, 88)); // time2: a killcam seed's age
        } else if (type == kEtCorpse || type == kEtItem) {
            // A body (the body model of its client's client state) or a dropped weapon (its world model).
            game::World::RemoteModel m;
            m.wire = number;
            if (type == kEtCorpse) {
                // The body model and the attached models (head, helmet) of the client's client state, and the death
                // animation in legsAnim (docs/spec/net.md section 11).
                // The model and attachments come from the client's own copy of its client's info, taken when the body
                // appeared (BodyInfos), not from the live client state: they stay after the client leaves.
                if (const BodyInfos::Info* bi = bodies_.find(number); bi && bi->valid) {
                    m.model = bi->model;
                    m.attachments = bi->attachments;
                }
                if (const int la = getI(es, 204) & 0x1ff; la > 0) m.animNode = la; // without the toggle bit 0x200
                m.animFlip = getI(es, 8) & 2;
                m.animDone = (getI(es, 8) & kEfBodyNew) == 0;
            } else if (const std::string wn = weaponNameFromList(cs, getI(es, 140)); !wn.empty()) {
                if (const auto* def = w.weapon(wn))
                    if (const auto it = def->find("worldmodel"); it != def->end()) m.model = it->second;
            }
            m.origin = {getF(es, 24), getF(es, 28), getF(es, 32)};
            m.angles = {getF(es, 60), getF(es, 64), getF(es, 68)};
            trajectoryPose(es, snap.serverTime, m);
            if (!m.model.empty()) models.push_back(m);
        } else if (type == kEtTurret && number >= kFirstMapEntity) {
            // A map turret: drawn from the map, aimed as the snapshot says.
            game::World::RemoteModel m;
            m.wire = number;
            m.presentOnly = true;
            m.hidden = (getI(es, 8) & kEfHidden) != 0;
            const int place = mapPlaceOfWire(snap.entities, number);
            for (const auto& e : w.entities())
                if (e->mapIndex > 0 && e->mapIndex == place) {
                    m.mapNumber = e->number;
                    // Its aim relative to its angles: angles2 pitch and yaw (the server's turret think). The own gun
                    // keeps the aim of the client's view (World::mpAimRemoteTurret; MP 0x4cc40f..0x4cc443).
                    if (e->turret) {
                        if (!w.mpRemoteTurretAimed(*e)) {
                            e->turret->pitch = getF(es, 104);
                            e->turret->yaw = getF(es, 108);
                        }
                        e->turret->firing = (getI(es, 8) & kEfTurretFiring) != 0; // its fire animation (World::turretDrawPose)
                    }
                }
            if (m.mapNumber >= 0) models.push_back(m);
        } else if (type == kEtGeneral) {
            game::World::RemoteModel m;
            m.wire = number;
            // A map entity is known by its number (kFirstMapEntity + position in the map's entity list - 1), or by the place its
            // state names when it is late in the list.
            m.mapNumber = -1;
            if (const int place = mapPlaceOfWire(snap.entities, number); place > 0)
                for (const auto& e : w.entities())
                    if (e->mapIndex == place) {
                        m.mapNumber = e->number;
                        break;
                    }
            if (getI(es, 156) == 0xffffff) m.model = "*" + std::to_string(getI(es, 140));  // a brush model
            else if (const int mi = getI(es, 140); mi > 0)
                if (const std::string* n = cfg(cs, kModelConfigstrings + mi - 1)) m.model = *n;
            m.origin = {getF(es, 24), getF(es, 28), getF(es, 32)};
            m.angles = {getF(es, 60), getF(es, 64), getF(es, 68)};
            m.hidden = (getI(es, 8) & kEfHidden) != 0;
            trajectoryPose(es, snap.serverTime, m);
            models.push_back(m);
        }
    }
    w.mpSetRemoteModels(models);
    // The bolted effects: the entity a wire number names (a client's puppet, a script model of the snapshot, a map entity). One whose
    // entity is not known yet (it comes with a later snapshot) is tried again with the next, while its event lasts.
    for (const BoltedFx& b : bolted) {
        int entity = -1;
        if (b.wire < 64) {
            const int slot = worldSlot(b.wire, self);
            if (const game::Entity* e = slot == 0 ? w.player() : w.mpClientEntity(slot)) entity = e->number;
        } else if (b.wire >= kFirstMapEntity) {
            const int place = mapPlaceOfWire(snap.entities, b.wire);
            for (const auto& e : w.entities())
                if (place > 0 && e->mapIndex == place && !e->obj->removed) entity = e->number;
        }
        if (entity < 0) entity = w.mpRemoteEntityOfWire(b.wire);
        if (entity < 0 || seenEvents_.count(b.key)) {
            if (seenEvents_.count(b.key)) live.insert(b.key);
            continue;
        }
        live.insert(b.key);
        w.mpRemoteScriptFx(b.path, b.at, b.forward, b.ageMs, entity, b.tag);
    }
    seenEvents_.insert(live.begin(), live.end());
    // Forget events no longer in the snapshots (their slot may carry a new one with another time).
    std::erase_if(seenEvents_, [&](const auto& k) { return !live.count(k); });
    w.mpRemoteLoopFxEnd();
}

void RemoteView::trajectoryAt(const std::vector<uint8_t>& ea, const std::vector<uint8_t>* eb, int t, float out[3], int spanMs) {
    const Trajectory pa = readTrajectory(ea, kPosTrajectory);
    if (!eb) {
        evaluateTrajectory(pa, t, out);
        return;
    }
    const Trajectory pb = readTrajectory(*eb, kPosTrajectory);
    const bool rebased = pb.type != pa.type || pb.time != pa.time || std::memcmp(pb.base, pa.base, sizeof pb.base) != 0;
    if (!rebased) {
        evaluateTrajectory(pa, t, out);
        return;
    }
    if (t >= pb.time || !trajectoryMoves(pa)) {
        // The new path, never before its start (a grenade that left the hand waits at the throw point until then).
        evaluateTrajectory(pb, std::max(t, pb.time), out);
        return;
    }
    // The server re-based the trajectory between the two snapshots, in the frame that ends at pb.time: on the old path, the base of the new one
    // is where the hit was (the move ends there for the rest of that frame). Find the time the old path passes closest to
    // it in that span before pb.time and hold the model at the base from then on.
    int hitMs = pb.time;
    float best = -1;
    for (int ms = pb.time - spanMs; ms <= pb.time; ms += 5) {
        float p[3];
        evaluateTrajectory(pa, ms, p);
        const float d = (p[0] - pb.base[0]) * (p[0] - pb.base[0]) + (p[1] - pb.base[1]) * (p[1] - pb.base[1]) + (p[2] - pb.base[2]) * (p[2] - pb.base[2]);
        if (best < 0 || d < best) {
            best = d;
            hitMs = ms;
        }
    }
    if (t < hitMs) evaluateTrajectory(pa, t, out);
    else std::memcpy(out, pb.base, sizeof pb.base);
}

int RemoteView::trajectoryDelayMs(int snapshotIntervalMs) {
    return snapshotIntervalMs > 0 && snapshotIntervalMs < game::kServerFrameMs ? game::kServerFrameMs - snapshotIntervalMs : 0;
}

void RemoteView::placeTrajectories(game::World& w, const std::vector<const net::ClientSnapshot*>& snaps, int t) {
    if (snaps.empty() || !snaps.front()->valid) return;
    // A re-basing happened in the game frame that ends at the new path's start time: the hit is searched over one
    // frame before it, or over the span of the two snapshots when that is longer (a lost snapshot).
    const auto sameType = [](const std::vector<uint8_t>& es, int type) { return (getI(es, 4) & 0xff) == type; };
    const auto samePath = [](const Trajectory& x, const Trajectory& y) {
        return x.type == y.type && x.time == y.time && std::memcmp(x.base, y.base, sizeof x.base) == 0;
    };
    std::set<int> placed;
    for (size_t first = 0; first < snaps.size(); ++first) {
        // first == 0: the models of the drawn snapshot; later ones: models thrown since, at their path's start.
        for (const auto& [number, es] : snaps[first]->entities) {
            const int type = getI(es, 4) & 0xff;
            if ((type != kEtGeneral && type != kEtItem) || !placed.insert(number).second) continue;
            const Trajectory pa = readTrajectory(es, kPosTrajectory);
            // The next snapshot that carries another path for it.
            const std::vector<uint8_t>* next = nullptr;
            int span = game::kServerFrameMs;
            for (size_t k = first + 1; k < snaps.size() && !next; ++k) {
                const auto it = snaps[k]->entities.find(number);
                if (it == snaps[k]->entities.end() || !sameType(it->second, type)) break; // gone: nothing follows
                if (!samePath(readTrajectory(it->second, kPosTrajectory), pa)) {
                    next = &it->second;
                    span = std::max(span, snaps[k]->serverTime - snaps[k - 1]->serverTime);
                }
            }
            if (!trajectoryMoves(pa) && !(next && trajectoryMoves(readTrajectory(*next, kPosTrajectory)))) continue;
            float o[3];
            // A model thrown since the drawn snapshot waits at its path's start until the drawn time reaches it.
            const int at = first == 0 ? t : std::max(t, pa.time);
            trajectoryAt(es, next, at, o, span);
            game::Vec3 angles{};
            // The angles turn along the current path (TODO(spec): a bounce's new spin before its snapshot time).
            const Trajectory pb = next ? readTrajectory(*next, kPosTrajectory) : pa;
            const Trajectory apos = readTrajectory(next && t >= pb.time ? *next : es, kAposTrajectory);
            const bool turns = trajectoryMoves(apos);
            if (turns) {
                float an[3];
                evaluateTrajectory(apos, std::max(t, apos.time), an);
                angles = {an[0], an[1], an[2]};
            }
            w.mpPlaceRemoteModel(number, {o[0], o[1], o[2]}, turns ? &angles : nullptr);
        }
    }
}

bool RemoteView::newerSnapshot(int messageNum, int& last, std::map<int, int>& seqs) {
    if (last >= 0 && messageNum <= last && last - messageNum < 1000) return false;
    if (last >= 0 && messageNum < last) seqs.clear();
    last = messageNum;
    return true;
}

void RemoteView::predictTurret(game::World& w, PredictedTurret& pt, int commandTime, bool attack, const net::ClientSnapshot* latest,
                               const float* aim) {
    game::Entity* t = w.playerTurretEntity();
    if (!t) {
        pt.clear();
        return;
    }
    if (aim) w.mpAimRemoteTurret(aim[0], aim[1]);
    const auto* def = w.weapon(t->turret->weapon);
    const auto key = [&](const char* k) -> std::string {
        if (!def) return {};
        const auto it = def->find(k);
        return it == def->end() ? std::string() : it->second;
    };
    // pm_type 4 and up (spectator, intermission, dead): the weapon step does nothing (PM_Weapon's early-out), so no
    // predicted shot; following another client nothing is predicted at all. A predicted fire loop ends with its stop
    // sound (docs/spec/turrets.md "Multiplayer").
    if (!latest || readPs(latest->ps).pmType >= 4 || following(*latest)) {
        if (pt.turret() == t->number && pt.looping()) w.mpSetRemoteTurretSound(*t, std::string(), key("stopfiresound"));
        pt.clear();
        return;
    }
    const int fireTimeMs = int(std::atof(key("firetime").c_str()) * 1000.0f);
    const bool wasLooping = pt.turret() == t->number && pt.looping();
    const int shots = pt.command(t->number, commandTime, attack, fireTimeMs);
    w.firePredicted = true; // the own gun's hit on a player is drawn from the server's event (apply)
    for (int i = 0; i < shots; ++i) w.mpRemoteTurretFire(*t);
    w.firePredicted = false;
    const bool looping = pt.looping();
    w.mpSetRemoteTurretSound(*t, looping ? key("loopfiresound") : std::string(), wasLooping && !looping ? key("stopfiresound") : std::string());
}

void RemoteView::turretEvents(game::World& w, const net::ClientSnapshot& s, const std::map<int, std::string>& cs,
                              PredictedTurret* own) {
    // Only a snapshot newer than the last one checked: the drawn pair steps back when the clock does, and an older
    // ring would play its last events again. A much older number is a new connection: its rings start afresh.
    if (!s.valid || !newerSnapshot(s.messageNum, turretEventsSnapshot_, turretSeq_)) return;
    // A killcam starting or ending swaps the turrets' rings between the live and the archived ones (the server sends the turrets as the
    // shown frame had them): the other side's sequences are a new start, and the rings of a replay start empty, so its first sight
    // plays what they hold. A live follow keeps the live rings.
    const bool follow = following(s), replay = killcam(s);
    if (replay != turretReplay_) turretSeq_.clear();
    turretReplay_ = replay;
    const auto sound = [&](int index) {
        const std::string* n = index > 0 ? cfg(cs, kSoundConfigstrings + index - 1) : nullptr;
        return n ? *n : std::string();
    };
    std::set<int> present;
    for (const auto& [number, es] : s.entities) {
        if ((getI(es, 4) & 0xff) != kEtTurret || number < kFirstMapEntity) continue;
        game::Entity* e = turretByWire(w, s.entities, number);
        if (!e) continue;
        present.insert(number);
        const bool predicted = own && own->turret() == e->number && w.playerTurretEntity() == e;
        // Its shots and stop sounds: each new event of the ring (first sight: none replayed).
        std::string stop;
        const int seq = getI(es, 164) & 0xff;
        const auto ts = turretSeq_.find(number);
        if (ts == turretSeq_.end() && !replay) {
            turretSeq_[number] = seq;
        } else {
            int from = ts == turretSeq_.end() ? 0 : ts->second;
            if (((seq - from) & 0xff) > 4) from = (seq - 4) & 0xff;
            for (int q = from; q != seq; q = (q + 1) & 0xff) {
                const int ev = getI(es, 168 + 4 * (q & 3)) & 0xff;
                // The own gun's shot and, while following (a killcam's replay or a spectator's view), every gun's is traced
                // here; the bullets of another client's gun in a live view come as the server's hit events (apply).
                if (ev == kEvFireWeaponMg42 && !(predicted && own->serverShot(e->number))) {
                    w.firePredicted = !follow && w.playerTurretEntity() == e; // the own gun's shot the prediction did not make
                    w.mpRemoteTurretFire(*e, follow || w.playerTurretEntity() == e);
                    w.firePredicted = false;
                }
                else if (ev == kEvSoundAlias) stop = sound(getI(es, 184 + 4 * (q & 3)) & 0xff);
            }
            turretSeq_[number] = seq;
        }
        // The fire loop of its entity state (the own turret's: the prediction's).
        if (!predicted) w.mpSetRemoteTurretSound(*e, sound(getI(es, 132) & 0xff), stop);
    }
    std::erase_if(turretSeq_, [&](const auto& t) { return !present.count(t.first); });
}

void RemoteView::missileEvents(game::World& w, const std::vector<const net::ClientSnapshot*>& snaps) {
    if (snaps.empty() || !snaps.front()->valid) return;
    const net::ClientSnapshot& s = *snaps[snaps.size() > 1 ? 1 : 0];
    if (!newerSnapshot(s.messageNum, missileEventsSnapshot_, missileSeq_)) return; // as for the turrets
    std::set<int> present;
    for (const auto& [number, es] : s.entities) {
        if ((getI(es, 4) & 0xff) != kEtGeneral) continue;
        present.insert(number);
        const int seq = getI(es, 164) & 0xff;
        // First sight: a missile's last played sequence starts at 0 (the cgame's reset of a new entity, by type, MP
        // 0x4df100), so the bounces it brings along play, the last four at most; a ring sequence of 0 plays nothing.
        auto it = missileSeq_.find(number);
        if (it == missileSeq_.end()) it = missileSeq_.emplace(number, 0).first;
        int from = it->second;
        if (((seq - from) & 0xff) > 4) from = (seq - 4) & 0xff; // more than the ring holds: the last four
        for (int q = from; q != seq; q = (q + 1) & 0xff)
            if ((getI(es, 168 + 4 * (q & 3)) & 0xff) == kEvGrenadeBounce) w.mpRemoteGrenadeBounce(number, getI(es, 136) & 0x1f);
        it->second = seq;
    }
    std::erase_if(missileSeq_, [&](const auto& m) { return !present.count(m.first); });
}

void BodyInfos::update(const net::ClientSnapshot& snap, const std::map<int, std::string>& configstrings) {
    std::map<int, int> drawn;
    for (const auto& [number, es] : snap.entities) {
        if ((getI(es, 4) & 0xff) != kEtCorpse) continue;
        const int flags = getI(es, 8), client = getI(es, 144) & 63;
        drawn[number] = flags & 2;
        // A reset: new in the snapshot, or its eFlags bit 2 differs from the drawn state's (MP 0x4dfb40, 0x4df100).
        const auto prev = drawn_.find(number);
        if (prev != drawn_.end() && prev->second == (flags & 2)) continue;
        Info& info = infos_[number];
        // Copied always while the body is new (eFlags 0x80000); otherwise only into a record without a body model or of
        // another client (MP 0x4df227..0x4df27d).
        if ((flags & kEfBodyNew) == 0 && info.valid && !info.model.empty() && info.client == client) continue;
        info = Info{};
        info.client = client;
        if (const auto c = snap.clients.find(client); c != snap.clients.end()) {
            info.valid = true;
            clientModels(c->second, configstrings, info.model, info.attachments);
        }
    }
    drawn_ = std::move(drawn);
}

const BodyInfos::Info* BodyInfos::find(int wire) const {
    const auto it = infos_.find(wire);
    return it == infos_.end() ? nullptr : &it->second;
}

std::string sayCommand(bool team, const std::string& text) {
    return std::string(team ? "say_team" : "say") + " \x15" + text;
}

} // namespace iw2::netgame
