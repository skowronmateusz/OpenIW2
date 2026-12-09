// Network client view of a multiplayer map (docs/spec/net.md section 10): the server runs the game, this world only
// shows the map, the local player and the other players as puppets placed from snapshots.
#include "audio/sound.h"
#include "game/mpchat.h"
#include <limits>
#include "game/bytedirs.h"
#include "game/mpgame.h"
#include "game/mpplayers.h"
#include "game/playerevents.h"
#include "game/playerweapon.h"
#include "game/world.h"
#include "util/log.h"

#include <cmath>
#include <cstdlib>
#include <set>
#include <stdexcept>

namespace iw2::game {

using script::ObjectPtr;
using script::Value;

namespace {
// Client numbers are 6 bits on the wire (docs/spec/net.md section 7); one more slot for the local client's own body in
// a killcam replay (netgame::RemoteView::kOwnBodySlot).
constexpr size_t kNetClients = 64 + 1;
}

void World::mpStartRemote() {
    if (!mp_) throw std::runtime_error("mpStartRemote: not a multiplayer world");
    mpRemote_ = true;
    mp_->gametype.clear();
    mp_->clients.assign(kNetClients, MpClient{});
    mp_->localClient = 0;
    prepareStart();  // map entities and the player entity, no scripts
    if (player_) {
        // The local view: alive and playing as far as this process is concerned; the server decides the rest.
        player_->obj->set("health", Value(int32_t(100)));
        player_->obj->set("sessionstate", Value("playing"));
        player_->obj->set("classname", Value("player"));
    }
    levelInitializing_ = false;
}

void World::mpSetRemotePlayers(const std::vector<RemotePlayer>& players) {
    if (!mp_ || !mpRemote_) return;
    std::set<int> seen;
    for (const RemotePlayer& p : players) {
        if (p.client < 1 || size_t(p.client) >= mp_->clients.size()) continue;  // slot 0 is the local view
        seen.insert(p.client);
        MpClient& cl = mp_->clients[size_t(p.client)];
        if (cl.state == MpClientState::Free || !cl.ent) {
            if (static const bool at = std::getenv("IW2_ANIM_TRACE") != nullptr; at) // debug: a puppet appears (docs/debug-flags.md)
                log::tracef("remote", "animtrace t=%lld client=%d puppet created\n", (long long)timeMs(), p.client);
            cl = MpClient{};
            Entity& e = spawnEntity("player");
            e.isPlayer = true;
            cl.ent = &e;
            cl.state = MpClientState::Active;
            e.obj->set("classname", Value("player"));
            e.obj->set("sessionstate", Value("playing"));
            e.obj->set("health", Value(int32_t(100)));
            e.obj->set("$client", Value(int32_t(p.client)));
        }
        cl.name = p.name;
        // The body and attached models of the client state (docs/spec/net.md section 11): without them a puppet has
        // nothing to draw.
        if (!p.model.empty() && cl.ent->obj->get("model").toString() != p.model) cl.ent->obj->set("model", Value(p.model));
        if (!p.model.empty()) {
            bool same = cl.ent->attachments.size() == p.attachments.size();
            for (size_t a = 0; same && a < p.attachments.size(); ++a) same = cl.ent->attachments[a].model == p.attachments[a];
            if (!same) {
                cl.ent->attachments.clear();
                for (const auto& a : p.attachments) cl.ent->attachments.push_back({a, ""});
            }
        }
        cl.ent->obj->set("name", Value(p.name));
        cl.ent->obj->set("origin", Value(Vec3{p.origin[0], p.origin[1], p.origin[2]}));
        cl.ent->obj->set("angles", Value(Vec3{0.0f, p.yaw, 0.0f}));
        cl.ent->velocity = p.velocity;
        cl.ent->leanf = p.lean; // the entity state's leanf and the stance of its view height: the body's lean (World::leanedPose)
        cl.ent->leanStance = p.viewHeight <= 11 ? 2 : p.viewHeight <= 40 ? 1 : 0;
        if (!p.team.empty()) cl.ent->obj->set("sessionteam", Value(p.team));
        cl.ent->obj->set("sessionstate", Value(p.hidden ? "spectator" : p.dead ? "dead" : "playing"));
        cl.ent->obj->set("health", Value(int32_t(p.dead ? 0 : 100)));
        cl.ent->obj->set("$clipheight", Value(p.boxHeight));
        // The snapshot's entity flag 0x400000 stands for the server's ping time: set while it is on (mpPingFlag in compassFriendlies).
        cl.pingEndMs = p.pinged ? std::numeric_limits<int64_t>::max() : 0;
        // The animation input as the server's (stance and moves; src/game/mpplayers.cpp derives the rest).
        if (MpPlayerInput* pi = mpPlayerInput(p.client)) {
            pi->valid = true;
            pi->move.viewHeightTarget = p.viewHeight;
            pi->move.xySpeed = std::sqrt(p.velocity[0] * p.velocity[0] + p.velocity[1] * p.velocity[1]);
            // The entity state carries no command: the moves' signs from the velocity against the body's yaw
            // (docs/spec/mp-players.md "Movement direction of bots and puppets").
            const auto keys = paMoveSignsFromVelocity(p.velocity[0], p.velocity[1], p.yaw);
            pi->move.forwardMove = keys[0];
            pi->move.rightMove = keys[1];
            pi->serverLegsNode = p.legsAnim; // a climb, a mantle, a jump (docs/spec/mp-players.md "Ladder and mantle move types")
            pi->remoteTurretMapIndex = p.turretMapIndex;
            pi->remoteFiring = p.firing;
            pi->ads = p.aiming;
            pi->move.slow = mpRemoteSlow(p.aiming, p.viewHeight, p.lean);
        }
    }
    for (size_t i = 1; i < mp_->clients.size(); ++i) {
        MpClient& cl = mp_->clients[i];
        if (cl.state == MpClientState::Free || seen.count(int(i))) continue;
        if (static const bool at = std::getenv("IW2_ANIM_TRACE") != nullptr; at) // debug: a puppet goes (docs/debug-flags.md)
            log::tracef("remote", "animtrace t=%lld client=%zu puppet removed\n", (long long)timeMs(), i);
        if (cl.ent) cl.ent->obj->removed = true;
        cl = MpClient{};
    }
    // The prediction clips against the other players where they are drawn, with their sent box (docs/spec/mp-pmove.md
    // "Players against each other"): the clips follow every placement, not only the next world frame.
    syncEntityClips();
}

void World::mpSetRemotePlayerWeapon(int client, const std::string& weapon) {
    if (!mp_ || !mpRemote_ || client < 1 || size_t(client) >= mp_->clients.size()) return;
    Entity* e = mp_->clients[size_t(client)].ent;
    if (!e) return;
    if (!weapon.empty() && e->obj->get("$weapon").toString() != weapon) e->obj->set("$weapon", Value(weapon));
}

// Event numbers: the event-name table of the 1.3 Linux dedicated server (0x8183da0), docs/spec/net.md section 13.
void World::mpRemotePlayerEvent(int client, int event, const std::string& weapon, float /*pitch*/) {
    if (!mp_ || !mpRemote_ || client < 1 || size_t(client) >= mp_->clients.size()) return;
    const KillcamVoiceScope voices(*this);
    Entity* e = mp_->clients[size_t(client)].ent;
    if (!e || !e->obj->get("origin").isVector()) return;
    const std::string wn = weapon.empty() ? e->obj->get("$weapon").toString() : weapon;
    if (!wn.empty()) e->obj->set("$weapon", Value(wn));
    MpPlayerInput* pi = mpPlayerInput(client);
    const Vec3 o = e->obj->get("origin").asVector();
    if (static const bool rt = std::getenv("IW2_REMOTE_TRACE") != nullptr; rt) // debug: other players' events (docs/debug-flags.md)
        log::tracef("remote", "remotetrace t=%lld client=%d event=0x%x weapon=%s at %.0f,%.0f,%.0f\n", (long long)timeMs(), client, unsigned(event), wn.c_str(),
                    double(o[0]), double(o[1]), double(o[2]));
    auto play = [&](std::initializer_list<const char*> keys) {
        for (const char* k : keys) {
            const std::string alias = weaponField(wn, k);
            if (!alias.empty()) {
                startSound(alias, &o);
                return;
            }
        }
    };
    auto segmentedReload = [&](const std::string& n) { return std::atoi(weaponField(n, "segmentedReload").c_str()) != 0; };
    switch (event) {
    case 0x9e:    // EV_FIRE_WEAPON
    case 0xa0: {  // EV_FIRE_WEAPON_LASTSHOT
        const float vh = pi && pi->valid ? float(pi->move.viewHeightTarget) : 60.0f;
        // The fire event plays the weapon's fire sound, pings the compass and starts the flash and the third-person fire animation
        // (MP 0x4d70b0); it traces nothing: the bullets' impacts, the tracer and the whiz-by come with the server's own hit events
        // 0xb5..0xba (mpRemoteBulletHit), which carry the shooter's spread.
        if (const auto* def = this->weapon(wn)) playWeaponFireSound(*e, *def, {o[0], o[1], o[2] + vh}, event == 0xa0, wn);
        if (pi) pi->fired = true;
        break;
    }
    // The third-person reload animation starts once per reload: at the reload start of a segmented weapon (every shipped
    // one has a reloadStartTime, so 0x98 begins it), at the reload event of the others (not at every round's 0x96).
    case 0x96: play({"reloadSound", "reloadEmptySound"}); if (pi && !segmentedReload(wn)) pi->reloaded = true; break; // EV_RELOAD
    case 0x97: play({"reloadEmptySound", "reloadSound"}); if (pi && !segmentedReload(wn)) pi->reloaded = true; break; // EV_RELOAD_FROM_EMPTY
    case 0x98: play({"reloadStartSound"}); if (pi) pi->reloaded = true; break;                 // reload start (segmented)
    case 0x99: play({"reloadEndSound"}); break;                                                 // reload end
    case 0xa1: play({"rechamberSound"}); break;                                                 // EV_RECHAMBER_WEAPON (the bolt)
    case 0x9a: startSound(weaponRaiseSound(weaponField(wn, "raiseSound")), &o); break;          // EV_RAISE_WEAPON (MP 0x4e11e3)
    case 0x9b: startSound(weaponPutawaySound(weaponField(wn, "putawaySound")), &o); break;      // EV_PUTAWAY_WEAPON (MP 0x4e11fa)
    case 0x9c: play({"altSwitchSound"}); break;                                                 // the switch to the altWeapon
    case 0xa3: play({"meleeSwipeSound"}); break;                                                // EV_MELEE_SWIPE
    case 0xa5: if (pi) mpNoteOffhandEvent(*pi, event, wn); break;                                  // EV_PREP_OFFHAND (third-person hold)
    case 0xa6: play({"fireSound"}); if (pi) mpNoteOffhandEvent(*pi, event, wn); break;          // EV_USE_OFFHAND (the throw)
    default:  // footsteps, jumps, landings (1..0x8b): another player's movement sounds
        otherPlayerMoveEventSound(*e, event);
        break;
    }
}

// The bullet impact events 0xb5..0xba (docs/spec/net.md section 13; MP client 0x4e14c2 -> 0x4d7ae0 and 0x4e1506 -> 0x4d7be0): the
// impact sound and effects at the point, then the shooter's tracer and the whiz-by (0x4d7a50). 0xb6 is the small bullet, 0xb7 the rifle
// bullet and 0xb5 the pellet of a spread weapon (tables small, large and shotgun, sounds bullet_small / bullet_large / bulletspray_small); 0xb9 and
// 0xba, sent to the hit client only, play the sound alone (0xb9 the small table, 0xba the spray one, as 0x4d7be0 picks it).
void World::mpRemoteBulletHit(int event, const Vec3& at, const Vec3& normal, const Vec3& reflect, int surface, int shooter, const Entity* turret,
                              int ageMs) {
    if (!mp_ || !mpRemote_) return;
    const KillcamVoiceScope voices(*this);
    const bool killcam = mpLocalInKillcam();
    if (ageMs > 0) { // the marks of a shot the killcam hid
        marksOnlyImpact_ = true;
        marksAgeMs_ = ageMs;
        switch (event) {
        case 0xb6: playBulletImpact(0, surface, "bullet_small_", at, normal, reflect, killcam); break;
        case 0xb7: playBulletImpact(2, surface, "bullet_large_", at, normal, reflect, killcam); break;
        case 0xb5: playBulletImpact(4, surface, "bulletspray_small_", at, normal, reflect, killcam); break;
        default: break;
        }
        marksOnlyImpact_ = false;
        return;
    }
    switch (event) {
    case 0xb6: playBulletImpact(0, surface, "bullet_small_", at, normal, reflect, killcam); break;
    case 0xb7: playBulletImpact(2, surface, "bullet_large_", at, normal, reflect, killcam); break;
    case 0xb5: playBulletImpact(4, surface, "bulletspray_small_", at, normal, reflect, killcam); break;
    case 0xb9: playBulletImpact(-1, surface, "bullet_small_", at, normal, reflect, killcam); break;
    case 0xba: playBulletImpact(-1, surface, "bulletspray_small_", at, normal, reflect, killcam); break;
    default: return;
    }
    ++stats.remoteBulletHits;
    // A turret's bullet names the turret as its source (the 1.3 Linux dedicated server 0x810a9f4 passes the turret to
    // 0x8120484, which stores its number at 0x8120148), so the tracer starts at the gun's tag_flash (0x4d7930).
    if (turret) bulletTracer(*turret, at, killcam);
    else if (shooter >= 1 && size_t(shooter) < mp_->clients.size())
        if (const Entity* e = mp_->clients[size_t(shooter)].ent) bulletTracer(*e, at, killcam);
}

void World::mpRemoteFollowEvent(int event, const std::string& weapon) {
    if (!mp_ || !mpRemote_) return;
    const KillcamVoiceScope voices(*this);
    mpFollowEventSound(event, weapon);
}

void World::mpFollowEventSound(int event, const std::string& weapon) {
    if (!mp_) return;
    if (event >= 1 && event <= 0x8b) {  // the followed player's steps: its view is the camera, so the own "_plr" sounds
        const auto it = cvars.find("cg_footsteps");
        const bool footsteps = it == cvars.end() || it->second.empty() || std::atoi(it->second.c_str()) != 0;
        for (const std::string& alias : playerEventSounds(event, footsteps, true)) startSound(alias, nullptr);
        return;
    }
    if (weapon.empty() || !this->weapon(weapon)) return;
    auto play = [&](std::initializer_list<const char*> keys) {
        for (const char* k : keys) {
            const std::string a = weaponField(weapon, k);
            if (!a.empty()) {
                float sec = 0;
                notedPlay(a, nullptr, &sec, player_ ? player_->number : -1);
                return;
            }
        }
    };
    // The followed client is the player state's clientNum, so the cgame's own-view test (MP 0x4e09c9..0x4e09e7: snapshot
    // flags 0xc00000 and the event's entity = ps clientNum) holds and the reload, reload start / end and rechamber cases
    // take the player variant first (0x4e0f82, 0x4e0ffc, 0x4e106f, 0x4e10bc, 0x4e1338), as the own view does.
    switch (event) {
    case mpev::kReload: play({"reloadSoundPlayer", "reloadEmptySoundPlayer", "reloadSound", "reloadEmptySound"}); break;
    case mpev::kReloadFromEmpty: play({"reloadEmptySoundPlayer", "reloadSoundPlayer", "reloadEmptySound", "reloadSound"}); break;
    case mpev::kReloadStart: play({"reloadStartSoundPlayer", "reloadStartSound"}); break;
    case mpev::kReloadEnd: play({"reloadEndSoundPlayer", "reloadEndSound"}); break;
    case mpev::kRechamber: play({"rechamberSoundPlayer", "rechamberSound"}); break;
    case mpev::kRaiseWeapon: notedPlay(weaponRaiseSound(weaponField(weapon, "raiseSound")), nullptr, nullptr, player_ ? player_->number : -1); break;
    case mpev::kPutawayWeapon: notedPlay(weaponPutawaySound(weaponField(weapon, "putawaySound")), nullptr, nullptr, player_ ? player_->number : -1); break;
    case mpev::kAltSwitch: play({"altSwitchSound"}); break;
    case mpev::kMeleeSwipe: play({"meleeSwipeSound"}); break;
    case mpev::kPrepOffhand: play({"pullbackSound"}); break;
    case mpev::kUseOffhand: play({"fireSound"}); break;
    default: break;
    }
}

void World::mpRemoteFollowShot(const std::string& weapon, const Vec3& eye, const Vec3& forward, bool lastShot) {
    if (!mp_ || !mpRemote_ || !player_ || weapon.empty() || !this->weapon(weapon)) return;
    const KillcamVoiceScope voices(*this);
    fireWeaponShot(*player_, weapon, eye, forward, lastShot, 0.0f);
}

void World::mpSetRemoteHud(std::vector<ObjectPtr> elems) {
    if (!mp_ || !mpRemote_) return;
    hudElems_ = std::move(elems);
}

void World::mpSetRemoteObjectives(const std::array<Objective, 16>& objectives) {
    if (!mp_ || !mpRemote_) return;
    objectives_ = objectives;
}

void World::mpPushRemoteObituary(const MpObituary& ob) {
    if (!mp_ || !mpRemote_) return;
    mp_->obituaries.push_back(ob);
    mp_->obituaryLog.push_back(ob);
    // OpenIW2 choice: the victim's shout ends (docs/spec/sound.md "A death cuts the speaker's voice"); the obituary names a client.
    if (const Entity* v = mpClientEntity(ob.victim)) stopSpeakerVoices(v->number);
}

// A script sound event of the server (docs/spec/net.md section 13): the alias at the event's origin. The slot owner is none: the
// event entity's number is not an entity of this world.
void World::mpRemoteEntitySound(const std::string& alias, const Vec3& at, int stamp, int speaker) {
    if (!mp_ || !mpRemote_ || alias.empty()) return;
    const KillcamVoiceScope voices(*this); // a replayed line: it stops when the killcam ends
    float seconds = 0;
    // the variant of the event's stamp (0 from a 1.3 server: random); played without a slot owner
    const std::string variant = audio::soundVariantName(alias, stamp);
    if (const int h = startSound(variant, &at, -1, &seconds)) {
        mpTalkSound(alias, &at, speaker, seconds);
        if (speaker >= 0 && !killcamNoting()) noteSpeakerVoice(speaker, alias, h, seconds); // the dying speaker's line stops
    }
}

void World::mpRemoteFxReset(bool entering, int delayMs) {
    fxReset_ = true;
    fxEvents_.clear();
    if (!entering) killcamStopVoices();
    fxRemoteExiting_ = !entering;
    fxRemoteDelayMs_ = entering ? delayMs : -1;
    for (auto& [wire, l] : remoteLoopFx_) l.nextMs = 0; // the map's looped effects start again
    if (entering) fxEntryLiveMs_ = timeMs_;
}

int World::mpRemoteEntityOfWire(int wire) const {
    const auto it = remoteModels_.find(wire);
    return it == remoteModels_.end() || !it->second || it->second->obj->removed ? -1 : it->second->number;
}

void World::mpRemoteScriptFx(const std::string& path, const Vec3& at, const Vec3& forward, int ageMs, int entity, const std::string& tag) {
    if (!mp_ || !mpRemote_ || path.empty()) return;
    fxEvents_.push_back({path, at, forward, entity, tag});
    fxEvents_.back().ageMs = std::max(0, ageMs);
    fxEvents_.back().noMarks = ageMs > 0 && !(fxRemoteExiting_ && timeMs_ - ageMs >= fxEntryLiveMs_);
}

// A looped effect entity (playLoopedFx, eType 8): the effect again every repeat delay, as the server's world plays them.
void World::mpRemoteLoopFx(int wire, const std::string& path, const Vec3& at, int delayMs) {
    if (!mp_ || !mpRemote_ || path.empty()) return;
    RemoteLoop& l = remoteLoopFx_[wire];
    l.path = path, l.at = at, l.delayMs = std::max(50, delayMs), l.seen = true;
    if (timeMs_ >= l.nextMs) {
        fxEvents_.push_back({path, at, Vec3{0, 0, 1}});
        fxEvents_.back().looped = true;
        l.nextMs = timeMs_ + l.delayMs;
    }
}

void World::mpRemoteLoopFxEnd() {
    for (auto it = remoteLoopFx_.begin(); it != remoteLoopFx_.end();) {
        if (!it->second.seen) it = remoteLoopFx_.erase(it);
        else it->second.seen = false, ++it;
    }
}

void World::mpRemoteExplosion(bool rocket, const std::string& weapon, const Vec3& at, const Vec3& dir, int surface, int ageMs) {
    if (!mp_ || !mpRemote_ || !this->weapon(weapon)) return;
    const KillcamVoiceScope voices(*this);
    if (ageMs > 0) return mpPastExplosion(rocket, weapon, at, dir, surface, ageMs, fxRemoteExiting_ && timeMs_ - ageMs >= fxEntryLiveMs_);
    if (rocket) missileExplosionEvent(weapon, at, dir, surface);
    else grenadeExplosionEffects(weapon, at, dir, surface);
}

void World::mpRemoteGrenadeBounce(int wire, int surface) {
    if (!mp_ || !mpRemote_ || surface < 0 || surface >= 23) return;
    const KillcamVoiceScope voices(*this);
    const auto it = remoteModels_.find(wire);
    if (it == remoteModels_.end() || !it->second || it->second->obj->removed) return;
    const Vec3 at = it->second->obj->get("origin").asVector();
    static const char* const kSurf[] = {"default", "bark", "brick", "carpet", "cloth", "concrete", "dirt", "flesh",
                                        "foliage", "glass", "grass", "gravel", "ice", "metal", "mud", "paper",
                                        "plaster", "rock", "sand", "snow", "water", "wood", "asphalt"};
    startSound(std::string("grenade_bounce_") + kSurf[surface], &at, kWorldSoundOwner);
    // The effect's direction is the event parameter, the surface type, put through the direction-byte table (MP 0x4268c0).
    if (const std::string& fx = impactEffect(8, surface); !fx.empty()) fxEvents_.push_back({fx, at, mpBounceDirection(surface)});
}

Vec3 World::mpBounceDirection(int parameter) {
    // The surface type of the event parameter put through the direction-byte table (MP 0x4268c0); only 0..22 occur.
    return parameter < 0 || parameter >= 23 ? Vec3{0, 0, 0} : byteToDir(parameter);
}

void World::mpPlaceRemoteModel(int wire, const Vec3& origin, const Vec3* angles) {
    const auto it = remoteModels_.find(wire);
    if (it == remoteModels_.end() || !it->second || it->second->obj->removed) return;
    it->second->obj->set("origin", Value(origin));
    if (angles) it->second->obj->set("angles", Value(*angles));
}

void World::mpSetRemoteModels(const std::vector<RemoteModel>& models) {
    if (!mp_ || !mpRemote_) return;
    std::set<int> seen, seenMap;
    for (const RemoteModel& m : models) {
        Entity* e = nullptr;
        if (m.mapNumber >= 0) {
            for (const auto& p : entities_)
                if (p->number == m.mapNumber && !p->obj->removed) e = p.get();
            if (!e) continue;
            seenMap.insert(e->number);
            if (e->obj->get("$netabsent").truthy()) {
                e->obj->set("$netabsent", Value());
                e->obj->set("$notsolid", Value());
            }
            // A map turret is drawn from the map: only shown or hidden here, also when it returns after being absent
            // (docs/spec/net.md section 11).
            if (m.presentOnly) {
                e->obj->set("$hidden", m.hidden ? Value(true) : Value());
                continue;
            }
        } else {
            seen.insert(m.wire);
            auto it = remoteModels_.find(m.wire);
            if (it != remoteModels_.end()) e = it->second;
            if (!e) {
                e = &spawnEntity("script_model");
                remoteModels_[m.wire] = e;
            }
        }
        if (!m.model.empty() && e->obj->get("model").toString() != m.model) e->obj->set("model", Value(m.model));
        e->obj->set("origin", Value(m.origin));
        e->obj->set("angles", Value(m.angles));
        e->obj->set("$hidden", m.hidden ? Value(true) : Value());
        e->obj->set("$nettraj", m.trajectory ? Value(true) : Value());
        bool sameAttachments = e->attachments.size() == m.attachments.size();
        for (size_t a = 0; sameAttachments && a < m.attachments.size(); ++a) sameAttachments = e->attachments[a].model == m.attachments[a];
        if (!m.attachments.empty() && !sameAttachments) {
            e->attachments.clear();
            for (const auto& a : m.attachments) e->attachments.push_back({a, ""});
        }
        // A body plays its death animation once from its first snapshot and keeps the last frame (as cloneplayer); a
        // body first seen after its death (a killcam starting later, a client joining) is at the last frame already.
        const std::string bodyKey = std::to_string(m.animNode) + "/" + std::to_string(m.animFlip);
        // A new body in the slot (another animation, or the slot's teleport bit toggled): reset as the cgame resets an entity
        // (MP 0x4df100: the drawn place and angles come from the new state alone), so it is not drawn between the old body
        // and the new one for the rest of the server frame (docs/spec/net.md section 11, "Entities", bodies).
        if (m.animNode >= 0 && e->obj->get("$deathanim").isDefined() && e->obj->get("$deathanim").toString() != bodyKey)
            remoteResets_.push_back(e->number);
        if (m.animNode >= 0 && e->obj->get("$deathanim").toString() != bodyKey)
            if (const AnimTree* tree = animLib_.tree("multiplayer"); tree && size_t(m.animNode) < tree->nodes().size()) {
                e->anim = std::make_unique<AnimState>(*tree, animLib_);
                AnimState::SetArgs a;
                a.blendTime = 0;
                a.knob = true;
                e->anim->set(m.animNode, a);
                if (m.animDone) e->anim->update(30.0f, {}, false);
                e->obj->set("$deathanim", Value(bodyKey));
            }
    }
    // A map entity the server does not send (deleted by the gametype script, e.g. the objects of other gametypes) is
    // neither drawn nor solid here: the client shows only the entities of the snapshots (docs/spec/net.md section 11).
    for (const auto& p : entities_) {
        Entity& e = *p;
        if (e.mapIndex <= 0 || e.isPlayer || e.obj->removed || seenMap.count(e.number)) continue;
        const Value md = e.obj->get("model");
        if (!md.isString() || md.asString().empty()) continue;
        e.obj->set("$netabsent", Value(true));
        e.obj->set("$hidden", Value(true));
        e.obj->set("$notsolid", Value(true));
    }
    for (auto it = remoteModels_.begin(); it != remoteModels_.end();) {
        if (seen.count(it->first)) {
            ++it;
            continue;
        }
        it->second->obj->removed = true;
        it = remoteModels_.erase(it);
    }
}

} // namespace iw2::game
