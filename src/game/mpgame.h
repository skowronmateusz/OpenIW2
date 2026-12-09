// Multiplayer game layer of the World (offline listen server): client slots and the gametype code callbacks.
// Implemented from the spec in docs/spec/mp.md. No networking: clients are local, the slot table is the boundary a
// network layer (or bots) would feed through connect / begin / menu response / command / disconnect.
#pragma once

#include "game/mpvote.h"
#include "game/mpplacehistory.h"
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "game/mphud.h"
#include "game/mpkillcam.h"
#include "game/mpplayers.h"
#include "game/pmove.h"
#include "script/value.h"

namespace iw2::game {

struct Entity;

// Client connection states (docs/spec/mp.md, "Client lifecycle"): free, connected (between connect and begin),
// active (after begin).
enum class MpClientState { Free = 0, Connected = 1, Active = 2 };

struct MpClient {
    MpClientState state = MpClientState::Free;
    Entity* ent = nullptr;
    // A network client's place as the other clients' snapshots of this frame carry it (docs/spec/net.md section 10
    // "Player positions in a snapshot"), valid while the entity still stands at sentLive.
    bool sentValid = false;
    script::Vec3 sentLive{}, sentOrigin{};
    std::string name;
    std::map<std::string, std::string> cvars; // setClientCvar values sent to this client
    std::string openMenu;                     // the script menu the client has open ("" none)
    uint32_t buttons = 0;                     // this frame's usercmd buttons of a non-local client
    MpPlayerInput animInput;                  // movement for the third-person animation (docs/spec/mp-players.md)
    MpPlayerAnim anim;                        // the animation driver's state
    uint32_t buttonsSinceFrame = 0;           // every button any usercmd held since the last server frame (a press between two frames)
    int weaponState = 0;                      // PM_Weapon state of the last command (the use search stops in the binocular states)
    bool mantling = false;                    // the last command was a mantle (use search)
    uint32_t oldButtons = 0;                  // the previous frame's buttons (use is a press)
    bool weaponDisabled = false;              // disableWeapon / enableWeapon
    int fireCount = 0;                        // shots whose fire event was played (the network game sends them)
    bool lastShot = false;                    // the newest of them emptied the clip
    MpViewState view;                         // the recorded first-person view state (docs/spec/mp-hud.md "The recorded view state")
    MpEventRing events;                       // the client's entity event ring (fire, reload, melee, offhand)
    MpEventRing psEvents;                     // its player state's event ring: those and every movement event, with parameters
    // Spectating (docs/spec/mp-spectate.md): the allowSpectateTeam mask (bits none 1, axis 2, allies 4, freelook 0x10
    // set = not allowed), the followed client (-1 none), whether the view is the target's (pm_flags 0x400000) and the
    // buttons of the previous spectator think.
    int spectateMask = 0;
    int followClient = -1;
    bool following = false;
    uint32_t spectateOldButtons = 0;
    // The client's view at the end of the last two server frames (World::mpRecordClientViews): a follower draws it
    // interpolated between them on the render time (docs/spec/mp-spectate.md "Interpolation of the followed view").
    struct ViewSample {
        bool valid = false;
        script::Vec3 eye{}, angles{};
        int spawnCount = 0;
        int64_t timeMs = 0;
        ArchivedClient rec; // the client's record at the frame's end (its view state, player state ring, ...)
    };
    ViewSample viewPrev, viewCur;
    // The client's last weapon fire (the event that pings the compass): the bots hear it (docs/spec/mp-bots.md).
    int64_t lastShotMs = -100000;
    // pingPlayer (docs/spec/mp-chat.md "Compass ping"): the level time until which the entity flag 0x400000 stays set.
    int64_t pingEndMs = 0;
    std::array<float, 3> lastShotPos{};
    int64_t lastReloadMs = -100000; // the start of its last reload (heard close by)
    // Shell shock in the client's player state (ps+0x5d8 index, +0x5dc start, +0x5e0 duration ms; docs/spec/mp.md
    // "Per-client player state"): every client has its own, the local view shows only the local client's.
    int shockIndex = 0;
    int64_t shockStartMs = 0;
    int shockDurationMs = 0;
    // Client spawns so far: ClientSpawn clears the whole player state, so the movement of the client restarts.
    int spawnCount = 0;
    // Other toggles of the teleport bit of eFlags (mpTeleportBit): getting off a map turret puts the client back where it got
    // on and toggles the bit (the 1.3 Linux dedicated server 0x810a708, at 0x810a775; getting on does not, 0x810c3de), also
    // when the client spawn takes the client off the gun (0x80f9172).
    int teleports = 0;
    // SetClientViewAngle (0x80f85d8) requests of the spawn and setPlayerAngles for this client: the angles and a count
    // of requests, which the network game turns into the client's delta_angles.
    std::array<float, 3> setViewAngles{};
    int viewAngleSets = 0;
    std::vector<KnockbackHit> knockbacks; // finishPlayerDamage's pushes not yet applied to the client's movement
    // The damage timer of finishPlayerDamage (ps+0x90 / +0x94 / +0x98; the third-person stumbles read it).
    int damageTimerMs = 0, damageDurationMs = 0;
    float flinchYaw = 0;
    // The damage feedback of a non-local client (P_DamageFeedback 0x4e7040 at its frame end; the local player keeps
    // the world's own): the damage since the last frame with its direction, and the player state's fields damageEvent
    // (ps+0xf8, a count of damage frames), damageYaw / damagePitch (+0xfc / +0x100, 255 for damage from the world) and
    // damageCount (+0x104) that the client's hit direction icons, view kick and aim spread read.
    int damageBlood = 0;
    std::array<float, 3> damageFrom{0, 0, 0};
    bool damageFromWorld = false;
    int damageEvent = 0, damageYaw = 0, damagePitch = 0, damageCount = 0;
    int ping = 0; // the network client's round trip in ms, for the scores command (local clients and bots have none)
    bool controlsFrozen = false; // freezeControls of this client (client field, not the local front end's)
    // A non-local client's view (the newest usercmd angles and view height) and its turret use state: the per-client
    // copy of what the local player keeps in the world (ps eFlags 0x300, ps+0x564 view lock, ps+0x568 turret, entity
    // +0x112 use state, the view clamp; docs/spec/turrets.md "Multiplayer").
    std::array<float, 3> viewAngles{};
    float viewHeight = 60.0f;
    struct TurretUse {
        Entity* turret = nullptr;
        int useState = 0;
        uint32_t eFlags = 0;
        int viewLocked = 0;
        float clampBase[2] = {0, 0}, clampRange[2] = {0, 0};
    } turretUse;
    // The use search (mpClientUseSearch) also needs the ground and the grenade fuse (mpSetClientGround).
    bool onGround = true;
    int grenadeFuseMs = 0;
    // The use search of the client's frame end (docs/spec/mp.md "Use search of every client", 0x8121bc6): the entity a
    // press of use uses (-1 none, player state +0x5a0) and the cursor hint (+0x598 hint, weapon hints as the weapon's
    // name; +0x59c the hint string text, "" none).
    int useEntity = -1;
    int useHint = 0;
    std::string useHintWeapon;
    std::string useHintText;
};

// The teleport bit of eFlags: every client spawn toggles it (docs/spec/mp.md "Client spawn"), so a client can tell a respawn
// from a move.
constexpr int mpTeleportBit(int toggles) { return (toggles & 1) ? 2 : 0; }

struct MpState {
    std::string gametype;
    PlaceHistory sentLeans;          // the same times: per client {lean, stance, 0} (the antilag rewinds the lean with the place)
    PlaceHistory sentPlaces;         // the clients' places in the snapshots between the frames (mpplacehistory.h)
    std::vector<MpClient> clients;   // sv_maxclients slots
    std::vector<std::string> log;    // logPrint lines (games_mp.log)
    std::vector<std::string> prints; // iprintln / obituary lines, for tests and the console
    // Chat server commands ("h <text>" / "i <text>") sent to each client (docs/spec/mp-chat.md), for tests.
    std::vector<std::pair<int, std::string>> chat;
    // Other reliable server commands to one client, as sent (setClientCvar: v <name> "<value>", docs/spec/net.md
    // section 10).
    std::vector<std::pair<int, std::string>> clientCommands;
    // playLocalSound on a client that is not this process's own (client, alias), in call order: a network server sends it
    // to that client as the sound command s <sound index> (docs/spec/mp-hud.md "Sounds from the gametype scripts").
    std::vector<std::pair<int, std::string>> localSounds;
    // Cvars made server info by makeCvarServerInfo (docs/spec/net.md section 11), in call order.
    std::vector<std::string> serverInfoCvars;
    int bodyQueueNext = 0;  // cloneplayer's body queue counter (slot = counter % 8)
    bool exitRequested = false;      // exitLevel was called
    MpVote vote;                     // the vote state (docs/spec/mp-vote.md)
    std::vector<std::string> consoleCommands; // console text for the host: a passed vote's command (World::mpTakeConsoleCommands)
    MpAnimData animData;             // mp/playeranim.script (docs/spec/mp-players.md)
    int localClient = 0;             // the client this process shows (docs/spec/mp.md "Local client view")
    int teamScore[2] = {0, 0};       // setTeamScore: [0] allies, [1] axis (reset at game init)
    int restartState = 0;            // 1 map_restart called, 2 exitLevel called (one-shot per level)
    bool restartPersist = false;     // map_restart(persist): keep the game array and the clients' pers
    bool restartQueued = false;      // the console command fast_restart: restart at the end of this frame (World::mpQueueFastRestart)
    int restarts = 0;                // fast restarts done in this world
    std::vector<std::string> statusIcons; // precacheStatusIcon names; a client's icon index is its position + 1
    MpArchive archive;               // the frame archive of the killcam (src/game/mpkillcam.cpp)
    std::map<std::string, bool> headIconDepthTested; // head icon material -> its state tests the depth (World::mpHeadIcons)
    std::vector<MpObituary> obituaries; // obituary events not yet taken by the front end (docs/spec/mp-hud.md)
    std::vector<MpObituary> obituaryLog; // every obituary event of this world (the network server forwards them)
    // Every missile explosion of this world (the network server sends them as explosion events, docs/spec/net.md
    // section 13): grenade (rocket = false) or rocket explosion, the weapon, point, direction and surface type.
    struct Explosion {
        bool rocket = false;
        std::string weapon;
        std::array<float, 3> at{}, dir{};
        int surface = 0;
    };
    std::vector<Explosion> explosionLog;
    // The bullet impacts of the clients' shots (bots and network clients included) and of the map turrets since the network server last took them
    // (World::mpTakeBulletHits): the temporary events 0xb5..0xba of docs/spec/net.md section 13. `event` is the 1.3 event number;
    // `only` / `hidden` name the one client that gets / does not get it (-1: everybody).
    struct BulletHit {
        int event = 0;
        int shooter = -1;
        int turretMapIndex = 0; // a turret's bullet: the turret's map entity index (the event's source entity), shooter -1
        int only = -1, hidden = -1;
        std::array<float, 3> at{}, normal{}, reflect{};
        int surface = 0;
    };
    std::vector<BulletHit> bulletHits;
    // The script sounds of entities (`playSound` / `playSoundAsMaster` called on any entity, docs/spec/net.md section 13 "Script sound
    // events") since the network server last took them (World::mpTakeEntitySounds): the alias, the entity's origin and whether it was
    // the as-master method (event 0xb4 instead of 0xb3).
    struct EntitySound {
        std::string alias;
        std::array<float, 3> at{};
        bool master = false;
        int stamp = 0;         // openiw2: the world time it was raised (ms), the variant every play of it picks (audio::soundVariantName)
        bool optional = false; // not sent when its name would use up the last free sound configstrings (the bots' chatter, docs/spec/mp-bots.md)
        int speaker = -1;      // openiw2: the client whose entity the sound was started on (-1: not a client's), docs/spec/facial.md
    };
    std::vector<EntitySound> entitySounds;
    // The script effects (playfx, playfxontag, the rockets' trails) since the network server last took them (World::mpTakeScriptFx);
    // `entity` and `tag` name what a bolted one follows (entity -1: none).
    struct ScriptFx {
        std::string path;
        std::array<float, 3> at{}, forward{};
        int entity = -1;
        std::string tag;
    };
    std::vector<ScriptFx> scriptFx;
};

} // namespace iw2::game
