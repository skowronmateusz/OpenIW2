// Game world: map entities, path nodes, the player, and the script VM that drives them.
#pragma once

#include "game/corpses.h"
#include "game/bulletdamage.h"
#include "assets/d3dbsp.h"
#include "fs/vfs.h"
#include "game/hintstring.h"
#include "game/actorslide.h"
#include "game/actortrail.h"
#include "game/animtree.h"
#include "game/axis.h"
#include "game/inventory.h"
#include "game/movers.h"
#include "game/mpgame.h"
#include "game/campaign.h"
#include "game/fx.h"
#include "game/fog.h"
#include "game/firemonitor.h"
#include "game/collision.h"
#include "game/compassping.h"
#include "game/friendlychain.h"
#include "game/hitmarker.h"
#include "game/grenadehint.h"
#include "game/hitboxes.h"
#include "game/navgen.h"
#include "game/pathnodes.h"
#include "game/perception.h"
#include "game/pmove.h"
#include "game/turrets.h"
#include "game/vehicles.h"
#include "script/vm.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace iw2::game {

struct BotSystem; // src/game/mpbots.h
struct MpBot;
enum class BotCue : int;
enum class BotLine : int;
struct BotChatterState;
struct MpBotStats;
struct BotStall;
struct BotObjective;
struct BotItemWant;
struct BotTurret;
struct BotView;
struct BotAimNoiseIn;
struct BotWeaponInfo;

class ClientInput;

struct ShockRecord;

using script::ObjectPtr;
using script::Value;
using script::Vec3;

// A path point (0x1c bytes): its position, the unit 2D direction from the next point (the one nearer the actor) to
// this one and the 2D length of that segment (both 0 for the last point), and its path node (−1 for none).
struct PathPoint {
    Vec3 pos{};
    std::array<float, 2> dir{};
    float len = 0;
    int node = -1;
};

// An actor's path (actor +0x330 … +0x707; cleared by 0x5436a0: budget 32768, avoided sentient none). Points are kept
// goal first: point 0 is the goal, point count − 1 the end the actor started from. `start` is the actor's place on
// the first segment (count − 1 → count − 2), `startLen` what is left of it. The lookahead point is `lookDist` along
// `lookDir` from the actor (its segment `lookIndex`, `lookSegLen` back from that point); `budget` limits how much
// area between the actor and the path the lookahead may cut (0x5447d0).
struct ActorPath {
    std::array<PathPoint, 32> pts{}; // +0x0
    int count = 0;                   // +0x380 (actor +0x6b0)
    int planned = 0;                 // +0x382: points when planned (or re-extended)
    int detour = 0;                  // +0x384: points added by the last detour (−1: blocked at the path end)
    int traversal = 0;               // +0x386: lowest point the follower may use (negotiation pairs)
    int lookIndex = 0;               // +0x388
    int avoidEnt = 0x7ff;            // +0x38a: entity number of the sentient being avoided, 0x7ff none
    Vec3 goal{};                     // +0x38c
    Vec3 lookDir{};                  // +0x398: unit 2D direction, z = height change per unit
    std::array<float, 2> farDir{};   // +0x3a4: direction to the point `budget` further along (0x544a10)
    float lookDist = 0;              // +0x3ac
    float budget = 32768.0f;         // +0x3b0
    float lookSegLen = 0;            // +0x3b4
    uint32_t flags = 0;              // +0x3b8: 1|0x40 lookahead at the end, 2 / 0x100 the lookahead was clear (the
                                     // budget grows), 4 truncated, 0x10 traversals allowed, 0x20 far off the path
    int64_t planMs = 0;              // +0x3bc
    float planArg = 0;               // +0x3c0
    float startLen = 0;              // +0x3c4
    Vec3 start{};                    // +0x3c8
};

// Script-visible entity. Native state lives in the object's fields so scripts and engine share one view.
struct Attachment {
    std::string model;
    std::string tag;
};

// AI states (state table 0x56f720; docs/spec/ai.md "AI states").
enum AiState { AiNone, AiExposed, AiTurret, AiGrenade, AiBadplace, AiDeath, AiPain, AiScripted, AiCustom, AiNegotiation };

// Prone state of an actor (actor +0x140 .. +0x16c, +0x288; docs/spec/ai.md "Prone"). The 24 bytes +0x158 .. +0x16f
// travel to the client, which pitches tag_origin by them (0x4c1cc0 / 0x4c1b90).
struct ActorProne {
    int nodeDown = 0, nodeStraight = 0, nodeUp = 0; // +0x140 / +0x142 / +0x144 leg blend nodes (0 = not set)
    float invDown = 0, invUp = 0;                   // +0x148 / +0x14c: 1 / down angle, 1 / up angle
    float lastBend = 0;                             // +0x150 bend the leg weights were last set for (360 forces a refresh)
    int fits = 0;                                   // +0x154 last fit result (script field proneok)
    bool corpseBlend = false;                       // +0x158 (set only on corpses, 0x4fdd75)
    bool prone = false;                             // +0x159
    int64_t startMs = 0;                            // +0x15c transition start
    int durMs = 0;                                  // +0x160 transition length; negative while leaving, 0 when settled
    float lift = 0;                                 // +0x164: corpse ground lift (0x4fd890); the prone fit writes int 0 here
    float pitchBody = 0, pitchLegs = 0;             // +0x168 / +0x16c fit pitches
    bool tilt = false;                              // +0x288 set by enterprone, cleared by the think when not prone
    // The think compares the entity's origin and angles with the values of its previous think (0x4ff0b5..0x4ff16e).
    bool haveLast = false;
    Vec3 lastOrigin{}, lastAngles{};
};

// The actor's state machine (actor +0x8 … +0xa4, +0x104, +0x204 … +0x220, +0x25c, +0x704).
struct ActorAi {
    std::array<int, 5> stack{AiExposed};      // +0x8, depth +0x1c
    int depth = 0;
    bool deathPending = false;                // +0xb4: a lethal hit was held back by 0x4ff360; the think kills once the state is gone (0x4ff215)
    bool deathPendingMarker = false;          // openiw2 kill marker: that held-back hit was the player's (not saved: cosmetic)
    int bumpedEnt = 0x7ff;                    // +0x318 the entity the last actor slide move hit (0x7ff none, 0x7fe world); slide move only (default on)
    float hitNormal[2] = {0, 0};              // +0x324 / +0x328 (block +0x100 / +0x104): wall normal x / y recorded by the slide move; persists between moves (only +0x318 / +0x32d are reset per move)
    bool deflected = false;                   // +0x32d (block byte +0x109): the last slide move was stopped short by a trace (gethityaw / isdeflected)
    int groundEnt = 0x7fe;                    // block +0x18 (ground entity of the actor slide move; 0x7fe at init, 0x500d27)
    int64_t baseStateMs = 0;                  // +0x20 time the bottom state was last set
    struct Request { int type, state; };      // 1 replace, 2 push, 3 pop
    std::vector<Request> requests;            // +0x30, count +0x88
    std::array<int, 5> predicted{AiExposed};  // +0x8c: the stack once the requests are applied, depth +0xa0
    int predictedDepth = 0;
    int substate = 0;                         // +0x28
    int64_t perceptionFrameMs = -1;           // +0x24
    int64_t painStartMs = 0;                  // +0xa4
    int facing = 0;                           // +0x104 facing mode of the base block (actorfacing.cpp)
    int orient = 0;                           // +0x114 orientmode override (0 = none, else a facing mode 1..6)
    float lookAngles[2] = {0, 0};             // +0xd8 / +0xdc look pitch / yaw (lookforward +0xe0 from them, 0x5049a0)
    int64_t threatCheckMs = 0;                // +0x204c next nearest-threat facing check (0x505790)
    Vec3 blockVel{};                          // +0x230 block velocity of the previous physics step (read by 0x505b80 / 0x505cb0)
    // The slide block's own velocity (block +0xc = actor +0x230; the block lives in the actor at +0x224, 0x501f38 passes
    // actor + 0x224 to 0x5487c0, which updates it in place): it carries over to the next physics step as the move block's
    // velocity (the airborne branch moves on it with gravity). TODO(spec): [stays: not read] blockVel above is the frame displacement, which
    // the readers 0x505b80 / 0x505cb0 still take; the exe has only this one field.
    float slideVel[3] = {0, 0, 0};
    bool slideContact = false;       // block +0x20 (actor +0x244): ground contact with normal z >= 0.3
    float slideContactNz = 1.0f;     // block +0x24 (actor +0x248): its normal z
    int64_t walkedMs = -1;                    // level time of the last mode-1 path walk (moveActor)
    bool facingInit = false;
    int floatFrames = 0;                      // IW2_FLOAT_LOG: frames in a row without ground within 16 units
    int64_t meleeFrameMs = -1;                // +0xcc: level time of the last melee blow (one per frame, 0x550c7a)
    float orientTarget = 0;                   // +0x120 override turn target (degrees, 16-bit quantised)
    // Facing look blocks (0x504950 / 0x5055d0): base +0x108 pitch / +0x10c yaw / +0x110 turn target, override +0x118 / +0x11c
    // (its target is orientTarget). All 16-bit quantised degrees. The base target starts at the spawn yaw (0x4fc7dd).
    float basePitch = 0, baseYaw = 0, baseTarget = 0;
    float overridePitch = 0, overrideYaw = 0;
    int64_t faceEnemyUntilMs = 0;             // +0x130: now + 500 when mode 4 sees its enemy while moving (0x505bee); no reader in the code (0x505bee is the only reference)
    int animMode = 0, animModeOverride = 0;   // +0x218 / +0x21c
    int movemode = 0;                         // +0x214: 0 stop, 1 stop_soon, 2 walk, 3 run
    bool animDeltaGoalWeights = false;        // +0x220 anim deltas weigh by goal weights (writers: docs/spec/ai.md)
    script::Value customScript;               // +0x208 animcustom function
    std::string negotiationScript;            // +0x208 for state 9: the begin node's animscript key (animscripts/traverse/<key>, 0x543760)
    bool alive = true;                        // +0x25c
    int64_t stopSoonMs = 0;                   // +0x704
    int64_t mayMoveMs = -1000;                // +0x744 last maymovetopoint that passed and ends inside the goal
    int64_t planTimeMs = 0;                   // +0x720 earliest time of the next path plan without a path
    int64_t nodeBlockMs = 0;
    int trimCount = 0;     // +0x70c: set to path count + 1 by findreacquire*path (0x5492f9); consumed by trimpathtoattack
    int trimState = 0;     // +0x710: set to -2 by findreacquire*path (0x5492e7)                  // sentient +0x40: next node-facing check (0x515390), every 4950 ms
    int moveNoiseMs = 0;                      // actor +0x23c.. (0x224 struct +0x1c): the movement noise accumulator 0x5485a0
    int64_t lastFoliageMs = 0;                // actor +0x290 (0x224 struct +0x6c): time of the last foliage sound event (0x548650)
    int64_t detourMs = 0;                     // +0x724 earliest time of the next detour / blocked wait
    struct Entity* blocker = nullptr;         // +0x728 actor whose blocking this one waits out (itself: blocked)
    struct Entity* blockerEnt = nullptr;      // +0x72c the sentient blocking the way
    struct Entity* followed = nullptr;        // +0x2148 the entity this actor yields to (0x501620 steps it aside)
    int sideBits = 0;                         // gentity FLAGS bits 8 / 0x10 (+0x128, not contents +0xc0): the side the last yield step slid to (read back by the yield step of other actors only)
    ActorTrail trail;                         // +0x214c / +0x2150: the follower trail ring (read by the facing blend 0x505630)
    int64_t yieldMs = -1;                     // level time of the last yield step (one physics step per think)
    int64_t thoughtMs = -1;                   // last think (its next think, gentity +0x138, is 50 ms later)
    float goalSide = 0;                       // +0x73c sideways goal offset (0x502960); only ever 0 in the exe (4fc7ab)
    int resumedFrom = 0;                      // the state left while a resume runs (AiNone otherwise)
    bool pathToEnemy = false;                 // +0x788 pathing towards the enemy (set by 0x503200, World::stopForEnemy)
    std::vector<int> coverNodes;              // +0x798 findcovernode result, count +0x1738 (best last)
    std::vector<int> reacquireNodes;          // +0x173c findreacquirenode result, count +0x1764 (best last)
    bool corpse = false;                      // turned into a corpse (0x4fdba0)
    uint32_t dyingContents = 0;               // gentity +0xc0 written by the death think 500 ms into the state (0x548bc0: 0x4002000); 0 = unchanged
    bool badPlace = false;                    // +0x2128: noticed a bad place (→ badplace state)
    struct Entity* grenade = nullptr;         // +0x20c4: grenade it reacts to (script field "grenade")
    bool throwPending = false;                // +0x20d0: a solved throw waits for throwGrenade
    bool throwFromTag = false;                // +0x20d4: re-solve the throw from tag_weapon_right when thrown
    std::string throwMethod;                  // +0x20cc
    Vec3 throwStart{}, throwTarget{}, throwVel{}; // +0x20dc / +0x20e8 / +0x20f4
    bool noPush = true;                       // +0x28c bit 0x2000000: pushplayer(0) sets it; the actor's clip mask holds player contents
    bool potentialThreat = false;             // +0x20b4: setpotentialthreat; +0x20b8 cos, +0x20bc sin of the angle (read by 0x54bdd9; TODO(spec): [stays: 0x54e4ee not read] the second reader 0x54e4ee in the enemy choice)
    float potentialThreatDir[2] = {0, 0};
    int traverseMode = 0;                     // +0x210: traversemode gravity 1, nogravity 2, noclip 3 (read by the negotiation state)
    bool noPhysicsFlag = false;               // gentity flag 0x1000 (+0x128): animmode("nophysics") sets it, every other mode clears it
    ActorProne prone;                         // +0x140 .. +0x16c, +0x288 (src/game/proneworld.cpp)
};

// A grenade missile entity (0x5275f0; s.pos trajectory at +0x14, fuse +0x138, AI fields +0x150 … +0x164).
struct GrenadeState {
    std::string weapon;
    struct Entity* parent = nullptr;  // +0x134 thrower
    int64_t explodeMs = 0;            // +0x138 fuse
    int trType = 5;                   // 0 stationary, 5 gravity
    int64_t trTime = 0;
    Vec3 trBase{}, trDelta{};
    bool bounce = true;               // +0x10 & 0x1000000
    bool onGround = false;            // ground entity +0xc
    struct Entity* holder = nullptr;  // +0x150 actor going for it / holding it
    bool inHand = false;              // +0xa2 & 1
    Vec3 landing{};                   // +0x154 predicted rest point, zero = none
    int64_t landingMs = 0;            // +0x160
    int64_t pingMs = -1000;           // +0x164 last grenade_ping
    // Angular trajectory (type 2, linear: base + delta·t; set at 0x5275f0, re-based on a bounce 0x525cb0).
    Vec3 aBase{}, aDelta{};
    int64_t aTime = 0;
    // Multiplayer (VAs in the 1.3 Linux dedicated server): the surface type of the last impact (entity state
    // surfaceType, 0x810d54f) and the bounce events in order, one surface type each (EV_GRENADE_BOUNCE 0xbb, 0x810d5ba);
    // the network server sends them in the grenade's event ring (docs/spec/net.md section 11).
    int impactSurface = 0;
    std::vector<int> bounceEvents;
};

// A rocket missile entity (G_FireRocket 0x527810; src/game/rockets.cpp).
struct RocketState {
    std::string weapon;
    struct Entity* parent = nullptr; // +0x134
    int64_t explodeMs = 0;           // +0x138 think
    int64_t trTime = 0;              // s.pos: linear (2)
    Vec3 trBase{}, trDelta{};
    float destabMs = 0;              // +0x168: ms after trTime until the next destabilization (0x526960)
    bool destabilized = false;
    bool stable = false;             // +0x128 & 0x20000 (setstablemissile on the shooter): never destabilizes       // +0x128 & 0x10000: destabilized at least once
    // The missile AI fields the grenade ping 0x5200e0 and the actor grenade state read on any missile (+0x134 parent, +0x138 think,
    // s.pos trajectory, +0x150 holder, +0x154 landing, +0x160 landing time): kept in grenade form so the same code serves both.
    // weapon / parent / explodeMs / trajectory mirror the fields above (rocketAiSync).
    GrenadeState ai;
};


// The scripted animation block of an entity (+0x1d0, 0x60 bytes from the pool 0x82e980; src/game/animscripted.cpp).
struct ScriptedAnim {
    Axis axis{};              // +0x0: frame of the scripted angles
    Vec3 origin{};            // +0x24: scripted origin
    Vec3 originOffset{};      // +0x30: where the entity was, relative to the start pose; slides to 0
    Vec3 anglesOffset{};      // +0x3c
    int anim = 0;             // +0x48: tree node, 0 when finished
    int root = 0;             // +0x4a
    bool started = false;     // +0x4c: set after the first update
    bool deathplant = false;  // +0x4d
    float plantLift = 0;      // +0x50: height the plant added to the animated position
};

// One danger plane slot (actor +0x2050, 4 × 0x18 bytes): fire of an enemy near the actor marks the half plane beyond
// the firing line; the planners (0x5428a0 / 0x545ca0 / 0x517f90) stay on the actor's side of it. Added by 0x54b3b0
// (slot choice 0x54b370), expired by 0x54b4d0, dropped when the source is released (0x54b5a0), collected by 0x54b670.
struct DangerPlane {
    int64_t timeMs = 0;    // +0x0: when it was added (0: the slot is free)
    int sourceEnt = -1;    // +0x4: entity number of the sentient whose fire added it
    float normal[2] = {0, 0}; // +0x8
    float dist = 0;        // +0x10
    bool shortLived = false; // +0x14: set for a same-team source (expires after 300 ms, and 0x54b610 keeps such slots)
};

struct Entity {
    ObjectPtr obj;
    int number = 0;
    int mapIndex = -1;                // position in the map's entity list (worldspawn 0); -1 when spawned later
    uint32_t shadowHint = 0;          // entity state +0x10 bits 0x2000..0xe000 (setshadowhint 0x4ef700; render only)
    std::string classname;
    bool isPlayer = false;
    // A multiplayer client's lean fraction (the entity state's leanf) and stance (0 stand, 1 crouch, 2 prone) as its body is posed
    // now: the live movement's, or the antilag's / the killcam's at their time (docs/spec/mp-players.md "Lean and torso controls").
    float leanf = 0.0f;
    int leanStance = 0;
    int64_t leanShiftMs = -1;                // the level time of the cached shifts below (World::leanShifts)
    Vec3 leanHeadShift{}, leanChestShift{};  // how far the lean moved the head and the chest bone (world axes)
    bool isSpawner = false;
    bool isActor = false;
    bool pathsConnected = false;      // gentity flags +0x128 bit 0x400: set by connectpaths (0x5197ae), cleared by disconnectpaths (0x519870)
    int64_t disconnectMs = 0;         // gentity +0x1ec: level time of the last disconnectpaths (0x519883); read by 0x500d80
    std::vector<Attachment> attachments;
    std::string animTree; // set by useanimtree
    std::unique_ptr<AnimState> anim;
    std::unique_ptr<ScriptedAnim> scripted; // animscripted / startscriptedanim (+0x1d0)
    uint64_t animScriptThread = 0;   // thread of the running engine animscript (init, stop, …)
    std::string animScript;
    int64_t animScriptStartMs = 0;
    // Movement towards the script goal (actor +0x330, src/game/actorpath.cpp).
    ActorPath path;
    Vec3 velocity{};                 // actor +0x230 / the player's ps velocity (from the last frame's movement)
    // Sentient node cache (0x515040: +0x38 node, +0x3c cached, +0x3d unreachable).
    int cachedNode = -1;
    bool nodeCached = false, nodeUnreachable = false;
    int64_t nodeCacheMs = -1;
    std::unique_ptr<VehicleState> vehicle; // script_vehicle path state (src/game/vehicles.cpp)
    int usingVehicle = -1;                 // player: the vehicle it rides (entity +0xf4 / client +0x568)
    std::unique_ptr<TurretState> turret;   // misc_turret / misc_mg42 / spawnturret (src/game/turrets.cpp)
    ObjectPtr usingTurret;                 // actor: turret it uses (actor +0x2114)
    int turretAnim = 0;                    // actor +0x2118: setturretanim's node in the actor's tree
    bool turretAnimSet = false;            // actor +0x211a: setturretanim was called
    ActorAi ai;                            // actor state machine (src/game/actorstate.cpp)
    std::array<DangerPlane, 4> dangerPlanes; // actor +0x2050 (src/game/actorpath.cpp)
    // trackscriptstate (0x540280): actor +0x2140 scriptstate, +0x2142 lastscriptstate, +0x2144 statechangereason. In the exe only a
    // debug print reads them; here the fire monitor does. Not saved (empty after a load until the next call).
    std::string scriptState, lastScriptState, stateChangeReason;
    int lastSuppressedAnswer = -1; // debug only (fire monitor), not saved: the last issuppressed answer (1 yes, 0 no, -1 none yet)
    struct Entity* lastAttacker = nullptr; // sentient +0x28 (G_Damage 0x5284dd; AI events 5/6 reveal it, pain clears it)
    std::unique_ptr<GrenadeState> grenade; // grenade missile (src/game/grenades.cpp)
    std::unique_ptr<RocketState> rocket;   // rocket missile (src/game/rockets.cpp)
    int claimedNode = -1;                  // sentient +0x2c: claimed path node (script field "node")
    // Friendly chain (src/game/friendlychain.cpp): the sentient's chain node (+0x30, set by setfriendlychain / a chain
    // trigger, advanced to the nearest chain node once a frame while followed), the time of that advance (+0x34), and
    // the actor's own chain node (actor +0x78c, script field "chainnode").
    int friendlyChain = -1;
    int64_t friendlyChainMs = -1;
    int chainNode = -1;
    // The working goal (actor +0x748 pos, +0x754 radius, +0x758 height, +0x760 mode), computed by 0x505f70 each path update
    // (src/game/friendlychainworld.cpp). Until then (and for goals the script set without a path update) the script
    // fields $goalpos / goalradius / goalheight stand in. Modes: 0 fixed, 1 entity, 2 friendly leader, 3 enemy.
    struct WorkGoal {
        bool set = false;
        Vec3 pos{};
        float radius = 0, height = 0;
        int mode = 0;
        bool scriptVolume = true; // +0x75c: the script goal volume (+0x778) in mode 0, none otherwise
    } workGoal;
    // Perception (src/game/perception.cpp): what this actor knows about each sentient, and how many actors have
    // this sentient as their enemy (sentient +0x24).
    std::unordered_map<const script::Object*, SentientInfo> sentientInfo;
    int attackers = 0;
    int64_t enemyEventMs = 0;                 // sentient +0x20: when the team is told about the enemy (event 4), 0 none
    int64_t eyeFrameMs = -1;               // per-frame cache of the eye (0x500910 caches by frame time)
    int64_t muzzleFrameMs = -1;            // actor +0x18c: level time of the cached muzzle (0x500b40); not saved
    Vec3 muzzlePos{0, 0, 0};               // actor +0x190
    Vec3 eyePos{}, eyeForward{};
};

// A half plane the planners stay inside (normal · p ≤ dist), from the actor's danger planes (+0x2050).
struct PathPlane {
    std::array<float, 2> normal{};
    float dist = 0;
};

// A bad place slot (0x1c90e00, 32 × 0x28 bytes).
struct BadPlace {
    int64_t expireMs = 0;   // +0
    int64_t eventMs = 0;    // +4: creation, then the last awareness event
    std::string name;       // +8
    int type = 0;           // +0xa: 0 free, 1 cylinder / arc
    uint32_t teamMask = 0;  // +0xb: bit 1 axis, 2 allies, 3 neutral
    Vec3 origin{};          // +0xc
    float radius = 0, halfHeight = 0, left = 0, right = 360; // +0x18 … +0x24
};

struct PathNode {
    ObjectPtr obj;
    std::string type;               // classname, e.g. node_pathnode
    int typeNum = 0;                // +0x0: 1…18 (spawn table 0x56fea8), 0 unknown
    int spawnflags = 0;             // +0x4: 0x40 priority (setnodepriority), 0x8000 node has an angle (set by the key parse 0x52d2cd), 1 not a cover candidate
    Entity* owner = nullptr;        // +0x40: sentient that claimed it (or just left it)
    int64_t ownerUntilMs = 0;       // +0x44: kNodeClaimed while claimed, else the owner keeps it until then
    std::array<int64_t, 4> teamBlockedMs{}; // +0x44 + 4·team: unusable for that team until then (1 axis, 2 allies)
    std::array<int, 2> link{-1, -1};        // +0x30 / +0x32: the overlapping nodes (0x52d990), -1 = none
    int linkClaims = 0;                     // +0x56: the claims by the nodes linked to this one
    int turretEntity = -1;                  // +0x58 (node_turret only; -1 at spawn 0x516137): setturretnode's entity number
};

class World {
public:
    // multiplayer: the map is maps/mp/<mapName>.d3dbsp and the game runs the MP layer (src/game/mpgame.cpp, docs/spec/mp.md);
    // mapName is then the bare name (mp_toujane).
    // The function names of all scripts (registerMissingStubs): they depend on the file system only, so a fast restart
    // hands them on instead of parsing every script again.
    struct ScriptNames {
        std::set<std::string> defined, called;
    };
    World(const fs::Vfs& vfs, std::string mapName, bool multiplayer = false, std::shared_ptr<const ScriptNames> scriptNames = nullptr);

    // Multiplayer (docs/spec/mp.md). mpStart replaces start(): map entities, then the gametype main, the level script main
    // (optional) and CodeCallback_StartGameType, then the first frame. Clients: mpConnect returns the client number
    // (client 0 is the local player entity, others get a new player entity) or -1 when the slots are full.
    bool multiplayer() const { return mp_ != nullptr; }
    void mpStart(const std::string& gametype);
    int mpConnect(const std::string& name);
    void mpBegin(int client);
    void mpMenuResponse(int client, const std::string& menu, const std::string& response);
    // Say (docs/spec/mp-chat.md): the say / say_team client commands (mode 0 / 1) with their joined arguments; a typed
    // line arrives as "\x15<text>" (the client's say format).
    void mpSay(int client, int mode, const std::string& text);
    // Voting (docs/spec/mp-vote.md, src/game/mpvoteworld.cpp). mpClientCommand takes a client's command line: `callvote` and
    // `vote` are handled (true), any other command is not (false). The command of a passed vote and the commands the
    // scripts queue for the server console wait in mpTakeConsoleCommands for the host (dedicated loop, iw2view), which
    // runs them outside the world's frame. mpVoteConfig(i) is configstring 15 + i; mpVoted is the player-state bit 0x100000.
    bool mpClientCommand(int client, const std::string& text);
    std::vector<std::string> mpTakeConsoleCommands();
    std::string mpVoteConfig(int i) const;
    bool mpVoted(int client) const;
    // A reliable print to a client (-1: everybody): the server command `e "<text>"`, a localization key with parameters
    // behind 0x15 or literal text behind a leading 0x15.
    void mpServerPrint(int client, const std::string& text);
    // openiw2 vote commands (docs/spec/mp-vote.md "More vote types"). mpStepBotCount adds or removes one bot towards
    // `target` (true while it changed something); mpApplyBotSkill sets the preset of every bot and of later ones;
    // mpApplyWeaponList sets the weapon dvars from a list such as "rifle,smg,grenades" (the error text, empty when done);
    // mpWeaponClassesNow lists the allowed classes ("grenades" among them); mpBotSkillNow is the preset of new bots.
    bool mpStepBotCount(int target);
    void mpApplyBotSkill(int skill);
    std::string mpApplyWeaponList(const std::string& list);
    std::vector<std::string> mpWeaponClassesNow();
    int mpBotSkillNow() const;
    void mpDisconnect(int client);
    void mpFreeClientHud(int client); // frees the HUD elements owned by the client (newClientHudElem)
    void mpSetButtons(int client, uint32_t buttons);
    // A non-local client's view angles and view height from its newest usercmd (the turret use and aim read them).
    void mpSetView(int client, const Vec3& angles, float viewHeight);
    // A non-local client on a map turret (src/game/mpturret.cpp): the server holds its origin and fires the turret.
    bool mpClientOnTurret(int client) const;
    // The map turret a client is on (nullptr: none), with the turret bits of its eFlags and its viewLockMode; the World's
    // own player state for the client whose entity is the World's player, else the client's own (mpturret.cpp).
    const Entity* mpClientTurretUse(int client, uint32_t& turretBits, int& viewLocked) const;
    // A network client's ground and grenade fuse for its use search.
    void mpSetClientGround(int client, bool onGround, int grenadeFuseMs, int weaponState = 0, bool mantling = false);
    // Dropped weapons (src/game/mpdrop.cpp, docs/spec/mp.md "Dropped weapons"): dropItem's weapon drop from a client; the
    // launched weapon_<name> item, or nullptr when nothing was dropped.
    Entity* mpDropWeapon(Entity& client, const std::string& weapon, const std::string& tag = "tag_weapon_right");
    // OpenIW2 extension (option iw2_dropAllGrenades, default 1): on death the offhand grenades other than the current offhand are dropped too.
    void mpDropOtherGrenades(Entity& client);
    static constexpr int kMpMaxDroppedWeaponsDefault = 16; // g_maxDroppedWeapons (1..32)
    // openiw2 helper for headless runs and tests (the window uses the script menus): the menu responses a player would
    // send to join, "autoassign" on the team menu and then a default weapon of the weapon menu the gametype opened
    // (thompson_mp, mp40_mp for weapon_german, ppsh_mp for weapon_russian). Runs a frame after each response.
    void mpAutoJoin(int client, const std::string& weapon = {}, const std::string& team = {}); // weapon / team: menu responses instead of the default and autoassign
    // usercmd buttons of a non-local client (the listen server's own player uses setPlayerCommand)
    // A dedicated server (before mpStart): no client is this process's local player, client 0 included.
    void mpSetDedicated() { mpDedicated_ = true; }
    // freezecontrols of a client (what the script call stores, client field +0x27b4); a network client's move then runs frozen (WorldGame::clientThink).
    void mpSetControlsFrozen(int client, bool on) {
        if (mp_ && client >= 0 && size_t(client) < mp_->clients.size()) mp_->clients[size_t(client)].controlsFrozen = on;
    }
    // After a client's server move: its entity clip takes the new origin at once, so the next client's command of the
    // same frame traces against it (docs/spec/mp-pmove.md "Players against each other").
    void mpLinkClient(int client);
    float playerClipHeight(const Entity& e) const; // top of a player's box (src/game/entityclips.cpp)
    // The local client (docs/spec/mp.md "Local client view"): the client whose screen this process shows. Its script
    // menus, iprintln lines and client cvars reach the front end; other clients' do not.
    int mpLocalClient() const { return mp_ ? mp_->localClient : -1; }
    // A client cvar set by setClientCvar for the local client (nullptr when the script never set it).
    const std::string* mpLocalCvar(const std::string& name) const;
    // Client command `openscriptmenu <menu> <response>` of the local client (docs/spec/mp.md): the menu is looked up
    // case-insensitively among the precached menus and the pair goes to the script as a menu response.
    void mpOpenScriptMenu(const std::string& menu, const std::string& response);
    // Whether a live script HUD element belongs to client slot `client` (newclienthudelem / newteamhudelem owners).
    bool mpHudElemVisibleTo(const script::ObjectPtr& elem, int client) const;
    // The HUD elements in client `self`'s player state (docs/spec/mp-hud.md "What a follower sees of the HUD elements"): the
    // archived ones of `followed` (itself when it follows nobody), the others of `self`. `replay`: the killcam's archived
    // frame, whose records replace the live archived elements, their times moved to `liveMs`.
    struct ShownHudElem {
        script::ObjectPtr elem;
        bool archived = true;
    };
    std::vector<ShownHudElem> mpHudElemsShown(int self, int followed, const ArchivedFrame* replay, int64_t liveMs) const;
    // The elements the local client has, in player state order (every element in a single-player game).
    std::vector<script::ObjectPtr> mpHudElemsLocal() const;
    // The same list in the order it is drawn (docs/spec/ui.md "Order of the elements"); the front end draws from this.
    std::vector<script::ObjectPtr> hudElemsDrawOrder() const;
    Entity* mpClientEntity(int client);
    const MpState& mpState() const { return *mp_; }
    int mpTeamScore(const std::string& team) const; // getTeamScore ("allies" / "axis")
    // map_restart (fast restart, docs/spec/mp.md): runs at the end of the frame in which a script called it. The World is
    // rebuilt in place (same object), so every Entity* taken before is invalid afterwards; mpRestarts() counts them.
    // MP built-ins the MP layer registered more than once (each should have one implementation); empty when sound.
    const std::vector<std::string>& mpDuplicateBuiltins() const { return mpDuplicateBuiltins_; }
    int mpRestarts() const { return mp_ ? mp_->restarts : 0; }
    // The number of this level instance: every construction takes the next one from a process-wide counter, so the World that a
    // fast restart builds in the same object (same address) has another number than the one before it. Whatever a client keeps
    // that points into the level (the animation library, trees, entities) is keyed by this number, never by the address.
    uint64_t instanceId() const { return instanceId_; }
    // The console command fast_restart (docs/spec/mp.md "Fast restart"): queues the in-place restart for the end of the
    // frame that runs next, as the script's map_restart does; a second request before it runs changes nothing. False when
    // this is not a running MP level. The caller decides whether the original would restart in place at all (the same
    // g_gametype, no modified sv_maxclients) or load the map again.
    bool mpQueueFastRestart();
    bool mpFastRestartQueued() const { return mp_ && (mp_->restartQueued || mp_->restartState == 1); }
    // Debug / test: sets a turret entity up again with another turret weapon (the stock maps place only the standing
    // variants; the duck and prone weapon files exist without a gun that uses them).
    void debugSetTurretWeapon(Entity& turret, const std::string& weaponInfo) { initTurret(turret, weaponInfo); }
    // Debug / test: damage to a client's entity from another client (-1 = the world), through the MP damage path.
    void mpDebugDamage(int victim, int attacker, int amount, const std::string& mod, const std::string& location = "torso_upper");
    // MP HUD feedback (src/game/mphud.cpp, docs/spec/mp-hud.md). Obituary events for the local front end and their lines,
    // the script head icons of the local view, the client under the crosshair, the team filter of objectives.
    std::vector<MpObituary> takeMpObituaries();
    ObituaryLine mpObituaryLine(const MpObituary& ev);
    // A world sprite above a player's head (docs/spec/mp-hud.md "Head icons"): `depthTested` is the material's depth test (state word
    // 1), `constantSize` the cg_constantSizeHeadIcons form (the sprite then stands on its point, not centred on it).
    struct MpHeadIcon { Vec3 pos{}; std::string material; float size = 10; bool depthTested = false; };
    std::vector<MpHeadIcon> mpHeadIcons();
    // Whether the sprite of an icon is seen from `eye`: an icon whose material tests the depth is hidden by the map between
    // the eye and its point (the renderer's depth test, decided on the point), the others are always seen.
    bool mpHeadIconSeen(const Vec3& eye, const MpHeadIcon& icon) const;
    bool mpHeadIconDepthTested(const std::string& material);
    // Killcam (src/game/mpkillcam.cpp, docs/spec/mp-hud.md "Killcam"). The local client's killcam view: active while it is a
    // spectator of a client with a positive archivetime; the followed client's archived eye, view angles and weapon at
    // now - archivetime, interpolated by lerpFrac between the two archived frames around it.
    struct MpKillcamView {
        bool active = false;       // the view is another client's: a killcam's, or a network spectator's live follow
        bool replay = false;       // a killcam (docs/spec/mp-hud.md "How the client knows it is in a killcam")
        Vec3 eye{}, angles{};
        bool kickInView = false;   // the angles hold the followed client's view kick (ArchivedClient::kickInView)
        std::string weapon, hands; // weapon name; hands model ("" = the weapon's handModel)
        int killer = -1;           // the followed client's entity number
        int64_t frameTimeMs = 0;   // the archived frame's server time
        int64_t frame = -1;        // the archived frame number
        int client = -1;           // the followed client slot
        int spawnCount = 0;        // the followed client's spawn count (stats[5], ps+320): a new life is a change of identity
        int team = 0;              // its team number (mpTeamOf)
        int clip = 0, stock = 0;   // its weapon's rounds (the HUD's ammo counter)
        int health = 0, maxHealth = 0;
        int fireCount = 0;
        bool lastShot = false;
        int fireAgeMs = -1;        // ms since its newest shot at the shown time (-1: none in the last 2 s)
        bool ads = false;          // the archived aim flag (view.adsHeld)
        float lerpFrac = 1.0f;     // the fraction between the frame before and this one the view is drawn at
        MpViewState view;          // the recorded view state of the followed client (docs/spec/mp-hud.md "The recorded view state")
        MpEventRing ring;          // its event ring at the shown frame
        MpEventRing psRing;        // its player state's event ring at the shown frame (steps and landings for the view)
        // The followed client's turret use (eFlags 0x300 bits, viewLockMode, viewLockEntity as an entity number, -1 none):
        // with any bit set the view is the turret's (no view weapon, the turret fov and reticle, no scope overlay).
        uint32_t turretBits = 0;
        int viewLocked = 0;
        int turretEntity = -1;
        bool onTurret() const { return (turretBits & 0x300u) != 0; }
    };
    MpKillcamView mpKillcamView(float lerpFrac) const; // the local client's
    // The view of a client on a map turret as a rendered frame shows it (docs/spec/mp-spectate.md "The view of a turret
    // user"; the own view, a followed client's and a killcam's alike). The turret the player state is locked to is aimed
    // by that frame's view angles, relative to the turret's own angles, and the view origin is its tag_player at that
    // aim, so gun and camera turn as one, whatever the turret's entity state says between two server frames. While the
    // player state's viewLockMode is 2 (the turret fired in its last think) every rendered frame adds a random pitch
    // and yaw of up to the turret weapon's vertViewJitter / horizViewJitter to the view angles after the gun is aimed.
    struct MpTurretView {
        bool valid = false;
        int turretEntity = -1;
        float aim[2] = {0, 0}; // pitch, yaw relative to the turret's angles
        Vec3 origin{};         // tag_player with the gun at that aim
        bool firing = false;   // viewLockMode 2: the view jitters
        float vertJitter = 0, horizJitter = 0; // degrees
    };
    MpTurretView mpTurretViewAt(int turretEntity, const Vec3& viewAngles, int viewLocked);
    MpTurretView mpKillcamTurretView(const MpKillcamView& v) { return v.onTurret() ? mpTurretViewAt(v.turretEntity, v.angles, v.viewLocked) : MpTurretView{}; }
    // A client's (mpClientTurretUse) at the given view angles; not valid off a turret.
    MpTurretView mpClientTurretView(int client, const Vec3& viewAngles);
    // The view origin of a killcam / follow view: the followed client's eye, or for a turret user the turret's tag_player
    // with the gun aimed by the view (mpKillcamTurretView).
    Vec3 mpKillcamViewOrigin(const MpKillcamView& v);
    // The killcam view of any spectating client (the network server builds that client's snapshot from it): inactive
    // when the client is not a spectator following a client with a positive archivetime.
    MpKillcamView mpKillcamViewFor(int spectator, float lerpFrac) const;
    // The recorded view state of a client for this frame (whoever moves the client fills it: the bot controller, the
    // network server; the host's front end through mpSetLocalViewState), and its entity events (fire events are added
    // by the shared fire path itself).
    void mpSetViewState(int client, const MpViewState& v);
    void mpSetLocalViewState(const MpViewState& v);
    void mpPushClientEvent(int client, int event, const std::string& weapon);
    void mpPushLocalClientEvent(int event, const std::string& weapon);
    const MpEventRing* mpClientEvents(int client) const;
    void mpPushClientMoveEvent(int client, int event, int parm); // a movement event of the client's player state
    // Puts the archived frame of the killcam view into the entities for drawing (origin, angles, model, attachments,
    // animation, hidden; entities missing from the frame and the followed client are hidden; the local client's own
    // body is drawn); mpKillcamRestore puts the live state back. No frame may run in between.
    bool mpKillcamApply(float lerpFrac);
    void mpKillcamRestore();
    const AnimState* mpKillcamPrevAnim(int number) const; // between apply and restore: the entity's animation one frame earlier
    // Antilag (docs/spec/mp-hud.md "Antilag"): moves the playing clients to their archived origins at `timeMs` (the
    // shooter's last command time) for a bullet shot; mpAntilagRestore puts them back. Does nothing with g_antilag 0,
    // the archive off or a time not more than one server frame back.
    void mpAntilagRewind(int timeMs);
    void mpAntilagRestore();
    // The antilag time of the next clientFire calls (-1: none): a network client's last command time (0x80f546e passes
    // it to the fire with g_antilag on); only bullets are rewound (0x8120484).
    int fireAntilagTime = -1;
    // The shooter drew the snapshots sent between the frames: the rewind takes the places of mpRecordSentPlaces
    // (docs/spec/net.md section 10 "Snapshot rate") instead of the frame archive.
    bool fireAntilagFine = false;
    // The spread point of the next clientFire call (docs/spec/net.md section 13 "Shot direction and spread"): -1 draws it
    // from the world's random sequence; another value starts the shot's own sequence, so a network client's shot on the
    // server and that client's prediction of it take the same point of the spread disc (netgame::fireShot). The shot
    // takes it: the call after it draws from the world's sequence again.
    int64_t fireSpreadSeed = -1;
    // The next shots are a network client's prediction of its own fire (the client's weapon or its mounted gun): a hit on
    // another player draws no flesh impact and plays no sound here; the server's hit event does, in the snapshot that
    // brings the hit marker (docs/spec/net.md section 13 "Bullet hit events").
    bool firePredicted = false;
    // Every bullet fireWeaponShot starts (a pellet each), for tests: start, end and the spread seed (-1 without one).
    struct FiredBullet {
        int shooter = -1;
        Vec3 start{}, end{};
        int64_t seed = -1;
    };
    std::vector<FiredBullet>* firedBulletLog = nullptr;
    void mpRecordSentPlaces(int timeMs, std::vector<std::pair<int, Vec3>> places, std::vector<std::pair<int, Vec3>> leans = {}); // leans: {lean, stance, 0} per client
    // The archived origin of an MP client at `timeMs`, interpolated between the two server frames around it (0x8099dac).
    // `lean` (when given) takes the client's lean fraction and stance (0 stand, 1 crouch, 2 prone) the same way: interpolated / that of the nearer frame.
    bool mpArchivedClientOrigin(int client, int timeMs, Vec3& out, float* lean = nullptr, int* stance = nullptr) const;
    const MpArchive* mpArchive() const { return mp_ ? &mp_->archive : nullptr; }
    int mpClientOfNumber(int entityNumber) const;       // spectator follow, archivetime trimming, the frame archive (end of the server frame)
    int mpCrosshairClient(const Vec3& eye, const Vec3& forward);
    bool mpObjectiveVisible(const Objective& o) const;
    int mpTeamOf(const Entity* e) const; // client team number of an entity's sessionteam (0 none, 1 axis, 2 allies, 3 spectator)
    int mpLocalTeam() const;
    // Spectating (src/game/mpspectate.cpp, docs/spec/mp-spectate.md). Session state number (0 playing, 1 dead,
    // 2 spectator, 3 intermission), the client a spectator follows (-1 none), the follow cycle (attack / 0x1000 press),
    // stop following, whether the allowSpectateTeam bit (team number 0..2, 4 free look) allows, and a client's eye and
    // view angles.
    int mpSessionState(int client) const;
    int mpFollowing(int client) const;
    // The live record of client `client` (its player state as a follower gets it, 0x80f6916); false when it is not an active client.
    bool mpFollowRecord(int client, ArchivedClient& out);
    bool mpFollowCycle(int client, int dir);
    void mpStopFollow(int client);
    bool mpSpectateAllowed(int client, int bit) const;
    bool mpClientView(int client, Vec3& eye, Vec3& angles);
    // The view of `client` for a rendered frame `lerpFrac` (0..1) of the way from the previous server frame to the last
    // one: origin lerped, angles by the shorter way; the last frame's view alone across a respawn or a gap in the
    // record (docs/spec/mp-spectate.md "Interpolation of the followed view"). Feed it to mpClientTurretView for a gunner.
    bool mpClientViewLerp(int client, float lerpFrac, Vec3& eye, Vec3& angles);
    bool mpClientViewStateLerp(int client, float lerpFrac, MpViewState& view, MpEventRing& psRing, int* spawnCount = nullptr) const;
    bool mpFollowRecordAt(int client, float f, ArchivedClient& out) const; // between the last two frames' records
    void mpRecordClientViews(); // end of a server frame: every client's view for mpClientViewLerp
    // The view origin of a client on a map turret (docs/spec/mp-spectate.md "The view of a turret user"): tag_player of
    // the turret entity `turretEntity` with the gun at `aim` (pitch, yaw relative to the turret's angles; null: as the
    // turret is aimed now). False without that turret or the tag.
    bool mpTurretEye(int turretEntity, const float* aim, Vec3& eye);
    // Scoreboard (docs/spec/mp-scoreboard.md): the server command "b ..." for the current clients.
    std::string mpScoresCommand();
    // The place of a network client in the snapshots of the coming frame (docs/spec/net.md section 10 "Player positions
    // in a snapshot"): `sent` stands for the entity's origin `live` in the snapshots and in the antilag / killcam
    // archive as long as the entity is still at `live`. mpClearSentOrigin: the snapshots carry the entity's origin.
    void mpSetSentOrigin(int client, const Vec3& live, const Vec3& sent);
    void mpClearSentOrigin(int client);
    // The origin the snapshots carry for the client's entity: the sent place, or the entity's origin.
    Vec3 mpSnapshotOrigin(int client) const;
    void mpSetClientPing(int client, int ms) {
        if (mp_ && client >= 0 && size_t(client) < mp_->clients.size()) mp_->clients[size_t(client)].ping = ms;
    }

    // Multiplayer bots (docs/spec/mp-bots.md, src/game/mpbots.cpp; an OpenIW2 extension). mpAddBot connects a test client
    // (addtestclient) driven by the bot controller; it begins, joins and plays through the gametype callbacks by itself.
    // mpNav is the map's generated navigation graph (loaded from the cache or generated on first use).
    int mpAddBot(const std::string& name = std::string());
    int mpBotCount() const; // bots on the server now (at most kMaxBots, src/game/mpbots.h)
    bool mpIsBot(int client) const;
    void mpKickBot(int client);                          // disconnects a bot and removes it from the controller
    // Blocks until the graph exists. mpNavReady is the non-blocking form: true when the graph exists, else starts the
    // generation on a worker thread (a cache hit is immediate) and is polled again later. mpSetPendingBots(n): n bots join,
    // one per frame, once the graph is ready (replaces the earlier number; 0 cancels). Bots that are already there stand by.
    const NavGraph& mpNav();
    bool mpNavReady();
    void mpSetPendingBots(int n);
    int mpPendingBots() const;
    // The player_mantle_* animations (loaded once from the VFS), nullptr when the files are missing: the MP player move uses them.
    const MantleAnims* mpMantleAnims();
    // The same, sharing the ownership (another thread may use them while this world is replaced).
    std::shared_ptr<const MantleAnims> mpMantleAnimsShared();
    void mpSetBotSkill(int skill);                       // 0 easy .. 3 veteran, for bots added afterwards
    // Bot goals (docs/spec/mp-bots.md, "Objectives"): a point or an entity to reach within radius (holding use there when
    // `use`), replacing the gametype objective until cleared; the role picks the objective (auto, attack, defend, hunt).
    void mpBotSetGoal(int client, const Vec3& pos, float radius = 64.0f, bool use = false);
    void mpBotSetGoalEntity(int client, int entity, float radius = 64.0f, bool use = false);
    void mpBotClearGoal(int client);
    void mpBotSetRole(int client, const std::string& role);
    void mpBotSetWeaponClass(int client, const std::string& cls); // "" = the bot_weaponclass cvar
    std::string mpBotObjectiveName(int client);
    // Weapon classes (docs/spec/mp-bots.md, "Weapon classes"): rifle, smg, mg, sniper, shotgun from the weapon files;
    // mpSetAllowedWeaponClasses sets the scr_allow_* cvar of every menu weapon (1 when its class is listed, else 0).
    std::string mpWeaponClass(const std::string& weapon);
    void mpSetAllowedWeaponClasses(const std::vector<std::string>& classes);
    std::vector<std::string> mpAllowedWeapons(const std::string& menu); // the menu's weapons whose cvar is not 0
    void mpBotSetCombat(int client, bool enabled);       // test / debug: false = never shoots
    // Test / debug: sends the first bot to the map's turret `turret` (an index into mpBotTurrets) in stance 0 stand, 1 crouch,
    // 2 prone; it walks on from the place to use it from and gets on. Returns the bot's client, -1 when none.
    int mpDebugBotMount(int turret, int stance, bool combat = false);
    void mpBotSetHeldEscape(bool enabled);               // test / debug: false = a held step is not made along another way (the lift remains)
    std::string mpBotDescribe(int client) const;
    // Bot counters (shots, hits, grenades, ... docs/spec/mp-bots.md "Combat behaviour"); nullptr for a non-bot.
    const MpBotStats* mpBotStats(int client) const;
    const std::vector<BotStall>& mpBotStalls() const; // finished "wants to walk, stays on the spot" spells
    int64_t mpBotWalkMs() const;                      // time all bots together wanted to walk
    MpBot* mpBot(int client); // test / debug: the bot controller of a client, nullptr for a non-bot
    const std::vector<BotTurret>& mpBotTurrets(); // the map's turrets as the bots know them (built on the first call)
    void mpBotSmoke(const Vec3& at); // a smoke grenade went off there: its cloud hides what is behind it from the bots
    bool mpBotSmokeBlocks(const Vec3& a, const Vec3& b) const; // smoke hides b from a (world clock; no effect system needed)
    // Sounds the bots hear (docs/spec/mp-bots.md "Hearing", src/game/mpbotsense.cpp): a grenade that lands (bounces) or
    // goes off at `at`; an enemy's bullet from `start` to `end` that passes close by a bot (a near miss; `hit` the
    // entity it hit); a client's reload begins.
    void mpBotGrenadeNoise(Entity& grenade, const Vec3& at, bool exploded);
    void mpBotBulletPassed(Entity& shooter, const Vec3& start, const Vec3& end, const Entity* hit);
    void mpNoteReload(int client);
    Vec3 mpBotAimPoint(MpBot& b, Entity& enemy); // the point of the seen enemy's body the bot aims at (src/game/mpbotaim.cpp)
    int mpBotFindCover(const Vec3& from, const Vec3& threatEye, int selfEntity); // a graph node near `from` the threat does not see (-1 none)
    void mpBotSetSkill(int client, int skill);
    // Battle chatter (docs/spec/mp-bots.md "Battle chatter"): the cvar bot_chatter (0..2), what was said (nullptr without
    // bots), and for tests a line asked for at once as an event of the game would.
    int mpBotChatterMode() const;
    const BotChatterState* mpBotChatter() const;
    void mpBotSay(int client, BotLine line, int sector = -1);
    void mpBotChatterSetAuto(bool enabled); // test: false = the game's events ask for no lines (mpBotSay still does)
    // The bot controller's cost of the last frame and the most A* plans run in one frame (docs/spec/mp-bots.md "Cost limits").
    struct MpBotCost { double lastUs = 0, maxUs = 0, meanUs = 0; int maxPlans = 0; int64_t frames = 0; };
    MpBotCost mpBotCost() const;

    // Network client view (docs/spec/net.md section 10, src/game/mpremote.cpp): the map without the gametype; the server
    // runs the game. mpStartRemote spawns the map entities and keeps the player entity as the local view. The other
    // players are puppets placed from snapshots: mpSetRemotePlayers adds, moves and removes them (slot = the server's
    // client number). mpSetMenuNames sets the precached menus from the configstrings (popupopen indexes them).
    struct RemotePlayer {
        int client = 0;
        std::string name;
        Vec3 origin{};
        Vec3 velocity{};
        float yaw = 0;
        std::string team;      // sessionteam ("" keeps the current one)
        int viewHeight = 60;   // stance for the animation: 60 stand, 40 crouch, 11 prone
        float boxHeight = 70;  // top of the box from the packed solid (the prediction clips against it)
        bool dead = false;
        bool hidden = false;   // not playing (spectator): not drawn
        std::string model;                     // body model of the client state ("" keeps the current one)
        std::vector<std::string> attachments;  // attached models of the client state (head, helmet), tag ""
        int legsAnim = 0;      // the entity state's legsAnim: the server's climb / mantle / jump animation (node | toggle bit 0x200)
        // On a map turret (eFlags 0x300; docs/spec/mp-players.md "On a turret"): the turret's position in the map's entity
        // list (from otherEntityNum, 0 none), and the attack held (eFlags 0x40).
        int turretMapIndex = 0;
        bool firing = false;
        // The aim flag of the entity state (eFlags 0x40000, the player state's pm_flags 0x40) and the lean fraction: the
        // animation's weapon position and its walk (docs/spec/mp-players.md "Aiming and the walk of a puppet").
        bool aiming = false;
        float lean = 0;
        bool pinged = false;   // entity flag 0x400000 (pingPlayer; docs/spec/mp-chat.md "Compass ping")
    };
    void mpStartRemote();
    void mpSetRemotePlayers(const std::vector<RemotePlayer>& players);
    // An entity event of another player from the snapshots (docs/spec/net.md section 13): the weapon it holds, and for
    // the fire events the shot's sound and compass ping (the impacts come with mpRemoteBulletHit), reload and melee sounds, the
    // third-person fire / reload animations. pitch: the player's view pitch (unused now that the fire event traces nothing).
    void mpRemotePlayerEvent(int client, int event, const std::string& weapon, float pitch);
    // Another event of the followed client in a network killcam (reload, melee swipe, throw): its sound as the own view's.
    void mpRemoteFollowEvent(int event, const std::string& weapon);
    // A network client's sound command s (playLocalSound on the server): the alias without a position.
    void mpRemoteLocalSound(const std::string& alias) {
        if (mp_ && mpRemote_ && !alias.empty()) startSound(alias, nullptr);
    }
    // The sound of a followed client's event in a killcam (local or network): the weapon file's reload, melee swipe,
    // pull-back or throw sound, played as the own view's (no position).
    void mpFollowEventSound(int event, const std::string& weapon);
    // A shot of the followed client in a network killcam: from its sent eye along its view, as the local view's shot
    // (fire sound without a position, impact, tracer; no damage in the client's world).
    void mpRemoteFollowShot(const std::string& weapon, const Vec3& eye, const Vec3& forward, bool lastShot);
    void mpSetRemotePlayerWeapon(int client, const std::string& weapon);
    // From the snapshots as well (src/netgame/remoteview.cpp): the HUD elements the server shows this client, the
    // objectives, obituary events (taken by the front end as in a local game) and script entities with models
    // (wire number -> puppet; mapNumber >= 0 moves the map entity of that number instead).
    struct RemoteModel {
        int wire = 0;
        int mapNumber = -1;
        std::string model;
        Vec3 origin{}, angles{};
        bool hidden = false;
        int animNode = -1;                     // a body: its death animation (node of the multiplayer tree)
        int animFlip = 0;                      // a body: eFlags bit 2; a new value is a new body in the slot
        bool animDone = false;                 // a body seen after its death: the last frame, not the animation
        std::vector<std::string> attachments;  // a body: the attached models of its client (tag "")
        bool presentOnly = false;              // a map entity drawn from the map (a turret): marks it as sent, shown or `hidden`
        bool trajectory = false;               // placed per rendered frame from its trajectory (mpPlaceRemoteModel)
    };
    // A network client on a map turret (src/game/mpturret.cpp): the turret entity of this World the server put the
    // player on (nullptr: none), the turret bits of the player state's eFlags and its viewLockMode. The local turret
    // view, HUD and view clamp follow it; the server aims and fires the turret.
    void mpSetRemoteTurret(Entity* turret, uint32_t turretBits, int viewLocked);
    // The turret the shown player state is locked to while this client follows another (a spectator's follow view or a
    // killcam; nullptr none): its shots flash as the own turret's (viewFlashEffect).
    void mpSetRemoteFollowTurret(Entity* turret) { remoteFollowTurret_ = turret; }
    // A turret shot from the snapshots (EV_FIRE_WEAPON_MG42 on the turret entity): the flash at tag_flash, the shot's
    // sound, view shake and impact as in the turret fire (traced here, no damage) and the fire loop sound.
    // `trace` false: the flash, sound and shake alone; the impacts come as the server's bullet hit events (another
    // client's gun in a live view).
    void mpRemoteTurretFire(Entity& turret, bool trace = true);
    // A network client's own turret is aimed by the frame's view, not by its entity state (the patch 1.3 MP executable
    // 0x4cc40f..0x4cc443: the turret the player state is locked to takes the view angles minus its own angles; every
    // other turret its entity state's angles2): pitch and yaw relative to the turret's angles, as playerTurretAnglesFor
    // gives them. Its tags (the flash, the tracers' start) and the predicted shots follow the view at once; the entity
    // state's aim is a round trip and a server frame old, more with a command hold, a wide angle in a fast turn.
    // The aim stays until the next call or until the client is off that gun: the snapshots' aim of the own gun is not
    // taken meanwhile (mpRemoteTurretAimed).
    void mpAimRemoteTurret(float pitch, float yaw);
    bool mpRemoteTurretAimed(const Entity& turret) const { return remoteTurretAimed_ && playerOnTurret() && playerTurret_ == &turret; }
    bool remoteTurretAimed_ = false;
    // A network client's turret sounds (docs/spec/turrets.md "Multiplayer"): the loop of the turret's entity state
    // (loopSound, "" for none) and a stop sound event (0xb3) of its ring, played as named for the own turret too.
    void mpSetRemoteTurretSound(Entity& turret, const std::string& loop, const std::string& stop);
    // A network client places a model with a trajectory (a grenade, a rocket, a falling weapon) at the time it draws
    // (docs/spec/net.md section 11 "Trajectories"); such an entity carries $nettraj and is not lerped by the world tick.
    void mpPlaceRemoteModel(int wire, const Vec3& origin, const Vec3* angles);
    void mpSetRemoteHud(std::vector<ObjectPtr> elems);
    void mpSetRemoteObjectives(const std::array<Objective, 16>& objectives);
    void mpPushRemoteObituary(const MpObituary& ob);
    // A network client plays an explosion event of the server (docs/spec/net.md section 13): the sounds and effects of
    // the grenade or rocket explosion at the point, without damage.
    // The bullet impact events of the 1.3 protocol (docs/spec/net.md section 13) the server world records and the network server sends
    // (events 0xb5, 0xb6, 0xb7 and, to the victim, 0xb9, 0xba).
    std::vector<MpState::BulletHit> mpTakeBulletHits();
    // The script sounds `playSound` / `playSoundAsMaster` made on entities since the last call (docs/spec/net.md section 13).
    std::vector<MpState::EntitySound> mpTakeEntitySounds();
    // The script effects (playfx) since the last call, for the network server's script effect events.
    std::vector<MpState::ScriptFx> mpTakeScriptFx();
    // A network client's play of a script effect event / a looped effect entity (docs/spec/net.md section 13); ageMs > 0: a killcam seed.
    // `entity` / `tag`: bolted to that entity's tag (entity -1: not).
    void mpRemoteScriptFx(const std::string& path, const Vec3& at, const Vec3& forward, int ageMs, int entity = -1, const std::string& tag = {});
    // The number of the entity of this world that a wire number of the snapshot is (a script entity the snapshot sends), -1 none.
    int mpRemoteEntityOfWire(int wire) const;
    void mpRemoteLoopFx(int wire, const std::string& path, const Vec3& at, int delayMs); // call each snapshot
    void mpRemoteLoopFxEnd(); // after the entities of a snapshot: the loops not mentioned are gone
    // A network client's play of a script sound event of the server: positional, without a slot owner.
    // `speaker`: the entity of the client the server names as the speaker, kSpeakerAbsent when that client has no entity in this
    // view, kSpeakerUnknown when the event names nobody (a 1.3 server).
    static constexpr int kSpeakerUnknown = -1, kSpeakerAbsent = -2;
    void mpRemoteEntitySound(const std::string& alias, const Vec3& at, int stamp = 0, int speaker = kSpeakerUnknown);
    // One of those events in a network client's world: its impact sound and effects, the shooter's tracer and the whiz-by.
    // `shooter` is the client's world slot (< 0 unknown).
    // `turret`: the map turret that fired the bullet (the event's source entity; the tracer starts at its tag_flash).
    // ageMs > 0: a killcam's seed at its end, a shot made while it ran: only its marks (the rest was never shown).
    void mpRemoteBulletHit(int event, const Vec3& at, const Vec3& normal, const Vec3& reflect, int surface, int shooter, const Entity* turret = nullptr,
                           int ageMs = 0);
    // A network client's killcam starts (delayMs: how far back it is shown) or ends (docs/spec/mp-hud.md "Effects in the killcam").
    void mpRemoteFxReset(bool entering, int delayMs);
    // ageMs > 0: the explosion of the killcam's seed (it began that long ago), played without sound.
    void mpRemoteExplosion(bool rocket, const std::string& weapon, const Vec3& at, const Vec3& dir, int surface, int ageMs = 0);
    // A network client's grenade bounce event (MP cgame 0x4e1524): grenade_bounce_<surface> at the drawn missile of
    // that wire number and the impact table's grenade bounce effect.
    void mpRemoteGrenadeBounce(int wire, int surface);
    // The direction the cgame gives that effect: the event parameter (the surface type) through the direction-byte table
    // (MP 0x4268c0, docs/spec/net.md section 11 "Grenade bounces"); zero outside the surface types.
    static Vec3 mpBounceDirection(int parameter);
    void mpSetRemoteModels(const std::vector<RemoteModel>& models);
    // The entities mpSetRemoteModels reset since the last call: a body slot taken by a new body (docs/spec/net.md section 11,
    // "Entities", bodies). The front end draws them where they are now, without interpolating from the previous frame's
    // place or pose (that was the old body's).
    std::vector<int> takeMpRemoteResets() { return std::exchange(remoteResets_, {}); }
    void mpSetMenuNames(std::vector<std::string> names) { menus_ = std::move(names); }
    bool mpRemote() const { return mpRemote_; }

    // Spawns map entities and the player, then runs maps/<map>.gsc::main().
    void start();
    // start() = prepareStart() (cvars, map entities, vehicle nodes, turrets, path disconnects) + runLevelMain() (the level script's
    // main() and the first frame). A savegame load runs prepareStart() and then loadState() instead of runLevelMain().
    void prepareStart();
    // 0x4fc550: the actor drop to floor of every actor spawn and of the level-start spawner drop (0x5325f0); true when the
    // trace is allsolid (the origin is then left 1 higher).
    bool dropActorToFloor(Entity& e);
    // Client render fraction of this frame (0xf708d0): the sound_blend voices play the value interpolated between the last two server frames.
    void refreshSoundBlends(float frac);
    void runLevelMain();
    // Savegame state (src/game/savestate.cpp, docs/spec/savegame.md section 5). saveState only between frames.
    void saveState(script::StateWriter& w);
    // The corpse table (src/game/corpses.h) and a direct corpse conversion (0x4fdba0) for tests.
    const CorpseSlots& corpseSlots() const { return corpses_; }
    void debugMakeCorpse(Entity& e) { actorBecomeCorpse(e); }
    void debugReleaseSentient(Entity& e) { releaseSentient(e); }
    bool debugIsSentient(const Entity& e) const { return isSentient(e); }
    void debugQueueTouch(Entity& trigger, Entity& toucher) { actorTouches_.push_back({trigger.obj, toucher.obj}); }
    void debugDeliverTouches() { deliverActorTouches(); }
    void debugTouchFriendlyChain(Entity& trigger, Entity& other) { touchFriendlyChain(trigger, other); }
    int debugChainNode(const Entity& e) const { return e.friendlyChain; }
    // Target choice (src/game/perception.cpp), exposed for tests/test_aitarget.cpp.
    int debugThreat(Entity& actor, Entity& target) { return threatOf(actor, target); }
    bool debugActorOwnsTurret(const Entity& actor) { return actorOwnsTurret(actor); }
    const AccuracyGraph* debugAccuracyGraph(const std::string& weapon, bool targetClient) { return accuracyGraph(weapon, targetClient); }
    size_t debugTouchCount() const { return actorTouches_.size(); }
    void debugFree(Entity& e) { freeEntity(e); }
    void debugDamage(Entity& target, Entity* attacker, int amount, const std::string& mod) { damage(target, attacker, amount, {0, 0, 0}, target.obj->get("origin").asVector(), mod); }
    MoverChannel& debugMoverPos(Entity& e) { return movers_[e.number].pos; }
    const CollisionWorld& debugCollision() const { return *collision_; }
    void debugReleaseCorpseObject(Entity& e) { releaseCorpseObject(e); }
    void debugRestoreCorpsesOldSave() { restoreCorpses(nullptr); }
    Entity& debugSpawn(const std::string& classname) { return spawnEntity(classname); }
    Entity* debugEntity(int number) { return entityByNumber(number); }
    // Debug / tests (docs/spec/facial.md): what an entity's face does this frame. `jawTree` is j_jaw relative to j_head in the pose
    // of the animation tree for the model that carries the jaw (the pose a client draws), `jawServer` the same from the server's
    // bones (entityBones); `mouthGap` the distance between the left upper and lower lip bones in the tree pose. `nodes` lists the
    // active leaves whose animation moves the jaw as "name:weight:time", `talk` / `lookStraight` the weights of those tree nodes.
    struct FaceSample {
        std::string model;
        assets::Quat jawTree{0, 0, 0, 1}, jawServer{0, 0, 0, 1};
        float mouthGap = 0, mouthGapServer = 0;
        float talk = 0, lookStraight = 0;
        float eyeRotDelta = 0, eyePosDelta = 0; // tag_eye against its parent: tree pose minus bind pose (largest component)
        std::string nodes;
    };
    bool debugFaceSample(Entity& e, FaceSample& out); // false: no model of the entity has a jaw bone
    // The actor's current enemy (nullptr: none) and whether the eye-to-eye sight line to it is clear (IW2_ACTOR_TRACE).
    // The gunner's sight test of the turret target choice (0x51c260 as World::turretGunnerThink uses it): eye to eye, mask 0x801803,
    // not through smoke below 0.2.
    bool debugGunnerSightClear(Entity& gunner, Entity& x) {
        x.eyeFrameMs = -1; // the eye is cached per frame; x may have been moved in this one
        const Vec3 from = sightEye(gunner, nullptr), to = sightEye(x, nullptr);
        return !collision_->sightBlocked(from, to, {0, 0, 0}, {0, 0, 0}, 0x801803, gunner.number, x.number) && !(fxVisibility(from, to) < 0.2f);
    }
    Entity* debugEnemy(Entity& e, bool* sight) {
        Entity* en = entityOf(e.obj->get("enemy"));
        if (sight) *sight = en && canSee(e, *en);
        return en;
    }
    void debugLink(Entity& child, Entity& parent) { Link l; l.parent = parent.number; links_[child.number] = l; }
    bool debugLinked(const Entity& e) const { return links_.count(e.number) != 0; }
    void loadState(script::StateReader& r);
    // Debug / test: a text digest of the saved state (entities, threads, level fields, time), equal after save -> load.
    std::string stateDigest() const;
    // Save requests (0x44a140 queue, 0x44a230 processing; docs/spec/savegame.md section 3). queueSave returns the save id, or
    // -1 (g_reloading), -2 (second autosave this frame), -3 (3 pending). processSaves runs at the end of each frame: flags & 6
    // produce a file for the front end (takeSaveFiles), flags == 1 (savegamenocommit) keep the file until commitsave.
    struct SaveFile { std::string name; std::vector<uint8_t> bytes; bool manual = false; };
    int queueSave(const std::string& name, const std::string& description, const std::string& image, int type, int flags);
    std::vector<SaveFile> takeSaveFiles() { return std::exchange(saveFiles_, {}); }
    void markSaveLoaded() { saveRecentlyLoaded_ = true; } // issaverecentlyloaded (byte 0x1b15ac0)
    void clearSaveRecentlyLoaded() { saveRecentlyLoaded_ = false; }
    void setSaveFailed(bool f) { saveFailed_ = f; }       // issavesuccessful
    std::vector<script::Value> stateRoots() const; // objects the world holds besides the VM's own roots
    const std::vector<uint8_t>& bspData() const { return bspData_; }
    // Advances game time by one server frame (50 ms).
    void frame(bool advanceTime = true);

    script::VM& vm() { return vm_; }
    const assets::D3dBsp& bsp() const { return *bsp_; }
    int64_t timeMs() const { return timeMs_; }
    // setculldist value (configstring 8; 0 = unset). The renderer folds it into its far plane (farPlaneDistance in fog.h).
    float cullDist() const { return cullDist_; }
    // The renderer's fog state (gfx dll records 0x101d616c, selected record 0x101d620c), fed by the front end from the "fog" client
    // commands. The original archives those records in the savegame (0x402d60 -> refexport slot 0x84, DLL 0x1000bca0, on save
    // 0x4e3804 and load 0x4e4c11), so a loaded save keeps its fog although the level script does not run again
    // (docs/spec/render-hints.md "Fog across a savegame load"). Saved by saveState / restored by loadState.
    FogState clientFog;
    // The front end's movement state (velocity, stance, view height, pm flags and times, view angles): kept here for the save
    // (the original saves the whole client record, docs/spec/savegame.md "Client movement state"), refreshed by the front end
    // before each server frame and set by a load. present == false: no front end fed it, or the save is older than format 18.
    SavedClientMove clientMove;

    Entity* player() { return player_; }
    const std::vector<std::unique_ptr<Entity>>& entities() const { return entities_; }
    const std::vector<PathNode>& nodes() const { return nodes_; }

    // Debug bookkeeping of the actor spawn core (iw2game --report, src/game/softlock.cpp): per spawner entity number, how many AI the
    // script spawns made, the count at the first attempt, and the refusals by reason ("player can see spawnpoint", "spawnpoint would
    // telefrag", "no free actors", "ai_disableSpawn") with the time of the last one. Map-start placed actors are not recorded.
    struct SpawnerStats {
        int spawned = 0;
        int initialCount = -1;             // the spawner's count at the first attempt (-1: no attempt yet)
        std::map<std::string, int> refusals;
        std::string lastRefusal;
        int64_t lastRefusalMs = -1, lastSpawnMs = -1;
    };
    const std::map<int, SpawnerStats>& spawnerStats() const { return spawnerStats_; }

    // Debug: spawns one AI from each actor spawner (exercises the aitype/animscripts path).
    // Sets actorPoolUnlimited_ for the rest of the run: spawning every spawner at once would otherwise exhaust the
    // 32-slot actor pool, so later script spawns (turret gunners) would all fail.
    int spawnAllActors();
    // Test hooks for the spawn checks (src/game/spawnchecks.cpp): one spawn as dospawn (force false) or stalingradspawn,
    // the telefrag test, the force-spawn eviction, and the "level loaded" state (0x1c61048 cleared).
    Entity* debugSpawnActor(Entity& spawner, bool force) { return spawnActor(spawner, force); }
    bool debugWouldTelefrag(const Entity& spawner) { return spawnWouldTelefrag(spawner); }
    bool debugEvictForForceSpawn() { return freeActorForForceSpawn(); }
    void debugSetLevelLoaded(bool loaded) { levelInitializing_ = !loaded; }

    // Moves the player entity (set by the movement code each frame).
    void setPlayerOrigin(const Vec3& origin, const Vec3& angles);

    // The player's command (usercmd), set by the front end before each frame: forward / right −127…127, button bits
    // (attack 1, melee 4, +activate 8, reload 0x10, +usereload 0x20, jump 0x400) and the view angles.
    struct PlayerCommand {
        int forward = 0, right = 0;
        uint32_t buttons = 0;
        // The usercmd buttons as the client holds them even while freezecontrols is on (ClientThink 0x4e7bc0 only sets pm_flags 0x8000 and
        // still copies the command's buttons to client +0x8634 / +0x8640, which attackbuttonpressed / usebuttonpressed / meleebuttonpressed read).
        uint32_t rawButtons = 0;
        Vec3 viewAngles{};
        // Player state the use code reads (pmove runs in the front end): stance (pm_flags 1 prone → 2, 2 crouch → 1,
        // else 0), eye height above the origin (ps+0xd4), on the ground (ps+0x60 ≠ none), mantling (pm_flags 4),
        // weapon state (ps+0xb4) and the offhand fuse (ps+0x3c, cooking a grenade).
        int stance = 0;
        float viewHeight = 60.0f;
        bool onGround = true;
        bool mantling = false;
        int weaponState = 0;
        int grenadeFuseMs = 0;
        float lean = 0.0f;     // leanf
        float adsFrac = 0.0f;  // the aim fraction (client +0xb8), read by playerads
    };
    void setPlayerCommand(const PlayerCommand& c) {
        // ClientThink (0x4e7e4c..0x4e7e7d): +0x8638 = the old +0x8634, +0x8634 = the command's buttons, +0x863c = the bits newly down
        // (now & ~old) and +0x8640 |= those; the server frame end (ClientEndFrame 0x4e7f90, stores at 0x4e811c..0x4e8141) clears +0x8640.
        const uint32_t now = c.buttons | c.rawButtons;
        edgeButtons_ |= now & ~heldButtons_;
        heldButtons_ = now;
        useEdge_ |= c.buttons & ~prevCmdButtons_;
        prevCmdButtons_ = c.buttons;
        playerCmd_ = c;
    }
    // pm_flags bits of the vehicle code: 0x20000 in a vehicle, 0x40000 the view yaw turns with the vehicle.
    uint32_t playerPmFlags() const { return pmFlags_; }
    // Mirrors a flag the player move owns (pm_flags 0x4000 hold breath) into the flags the HUD reads.
    void setPlayerPmFlag(uint32_t bit, bool on) { pmFlags_ = on ? (pmFlags_ | bit) : (pmFlags_ & ~bit); }
    // On a turret (ps eFlags & 0x300, set by the turret use 0x51db50).
    // Debug (iw2view IW2_FIRE_TURRETS): one shot from every turret entity (number of turrets fired).
    int debugFireTurrets();
    void debugSetEnemy(Entity& a, Entity* b) { setEnemy(a, b, true); } // IW2_COMBAT_SCENE
    bool debugMayMoveToPoint(Entity& a, const Vec3& p) { return mayMoveToPoint(a, p); }
    bool debugLinked(Entity& a) { return links_.count(a.number) != 0; }
    bool debugPathNearPoint(Entity& a, const Vec3& p, float r2) { return pathNearPoint(a, p, r2); }
    void debugClaimNode(Entity& a, int node, bool takeOver) { claimNode(a, node, takeOver); }
    void debugStopNearGoalEdge(Entity& e) { stopNearGoalEdge(e); }
    void debugExposedSubstate(Entity& e) { exposedSubstate(e); }
    void debugExposedCombat(Entity& e) { exposedCombat(e); }
    int debugBadPlaceThink(Entity& e) { return badPlaceThink(e); }
    int debugDeathThink(Entity& e) { return deathThink(e); }
    bool debugPathToPoint(Entity& e, const Vec3& p) { return pathToPoint(e, p, false) && actorHasPath(e); }
    // Test hook: exposedNoncombat with node 0 claimed and flagged (0x8000), or no claimed node; returns the facing.
    int debugNoncombatFacing(Entity& e, bool flagged) {
        if (flagged) nodes_[0].spawnflags |= 0x8000; else nodes_[0].spawnflags &= ~0x8000;
        e.claimedNode = flagged ? 0 : -1;
        exposedNoncombat(e);
        return e.ai.facing;
    }
    bool debugGrenadePathLeadsAway(Entity& e, Entity& g) { return grenadePathLeadsAway(e, g); }
    int64_t debugTimeMs() const { return timeMs_; }
    // IW2_COMBAT_SCENE: puts b 120 units in front of a (a's yaw), same height.
    void debugPlaceBefore(Entity& b, Entity& a) {
        Vec3 p = a.obj->get("origin").asVector();
        const float yaw = a.obj->get("angles").asVector()[1] * 3.14159265f / 180.0f;
        p[0] += std::cos(yaw) * 120.0f;
        p[1] += std::sin(yaw) * 120.0f;
        b.obj->set("origin", Value(p));
        syncEntityClips(); // the clips are rebuilt once per frame; the scene shoots in the same frame
    }
    // IW2_TRAVERSE_SCENE: the `which`-th negotiation pair (begin node with target == an end node's targetname, both linked in
    // the graph) that has a node linked on each outer side. Puts `a` on the begin side's node and gives it the goal on the end
    // side. Returns the begin node (the end node in `endNode`) or -1.
    int debugTraversalSetup(Entity& a, int which, int& endNode) {
        int seen = 0;
        for (size_t i = 0; i < nodes_.size(); ++i) {
            if (nodes_[i].typeNum != 16) continue;
            const Value tg = nodes_[i].obj->get("target");
            if (!tg.isString()) continue;
            for (size_t j = 0; j < nodes_.size(); ++j) {
                if (nodes_[j].typeNum != 17) continue;
                const Value tn = nodes_[j].obj->get("targetname");
                if (!tn.isString() || tn.asString() != tg.asString()) continue;
                int from = -1, to = -1;
                for (const auto& l : paths_.links(i)) if (l.target != j && from < 0) from = l.target;
                for (const auto& l : paths_.links(j)) if (l.target != i && to < 0) to = l.target;
                if (from < 0 || to < 0) continue;
                const std::vector<int> route = paths_.findPath(from, to); // only pairs the shortest route really uses
                if (std::find(route.begin(), route.end(), int(i)) == route.end() || std::find(route.begin(), route.end(), int(j)) == route.end()) continue;
                if (seen++ != which) continue;
                a.obj->set("origin", nodes_[size_t(from)].obj->get("origin"));
                a.obj->set("$goalpos", nodes_[size_t(to)].obj->get("origin"));
                a.obj->set("$goalfrozen", Value(true));
                a.nodeCached = false;
                clearActorPath(a);
                a.ai.stopSoonMs = 0;
                a.obj->set("keepclaimednode", Value(int32_t(0)));
                a.obj->set("keepclaimednodeingoal", Value(int32_t(0)));
                if (a.claimedNode >= 0) releaseNode(a);
                a.obj->set("team", Value(std::string("neutral"))); // no enemies: the actor stays on the goal path
                endNode = int(j);
                return int(i);
            }
        }
        return -1;
    }
    // IW2_COMBAT_SCENE: one rifle bullet from a's muzzle height to b's chest, credited to a.
    // IW2_COMBAT_SCENE with IW2_SCENE_COVER=1: finds a cover node (types 2..9, not spawnflag 1) and puts b 150 units to its
    // side (in the open, node nearby) and a 300 units in front of the node facing it, with a clear shot a -> b. Returns
    // the node index or -1.
    int debugCoverSetup(Entity& a, Entity& b) {
        for (size_t i = 0; i < nodes_.size(); ++i) {
            const PathNode& n = nodes_[i];
            if (n.typeNum < 2 || n.typeNum > 9 || (n.spawnflags & 1)) continue;
            const Vec3 no = n.obj->get("origin").asVector();
            const float yaw = n.obj->get("angles").asVector()[1] * 3.14159265f / 180.0f;
            const float fx = std::cos(yaw), fy = std::sin(yaw);
            for (float side : {150.0f, -150.0f}) {
                Vec3 bp = {no[0] - fy * side, no[1] + fx * side, no[2]};
                Vec3 ap = {no[0] + fx * 300.0f, no[1] + fy * 300.0f, no[2]};
                b.obj->set("origin", Value(bp));
                a.obj->set("origin", Value(ap));
                a.obj->set("angles", Value(Vec3{0, n.obj->get("angles").asVector()[1] + 180.0f, 0}));
                syncEntityClips();
                if (debugClearShot(a, b)) {
                    b.obj->set("$goalpos", Value(bp)); // the cover search stays inside the goal volume around this point
                    b.obj->set("goalradius", Value(512.0f));
                    return int(i);
                }
            }
        }
        return -1;
    }
    // IW2_COMBAT_SCENE: true when a bullet from a reaches b (hit boxes, no damage).
    bool debugClearShot(Entity& a, Entity& b) {
        Vec3 s = a.obj->get("origin").asVector(), t = b.obj->get("origin").asVector();
        s[2] += 56.0f;
        t[2] += 20.0f;
        int loc = 0;
        return locationalTrace(s, t, Contents::BulletMask, &a, kHitPriorityDefault, loc).entity == b.number;
    }
    int debugShoot(Entity& a, Entity& b) {
        Vec3 s = a.obj->get("origin").asVector(), t = b.obj->get("origin").asVector();
        s[2] += 56.0f;
        t[2] += 20.0f; // a scripted-pose actor is low; the hit boxes follow the pose
        Entity* h = fireBullet(a, s, t, 10, &a);
        return h ? h->number : -1;
    }
    bool playerOnTurret() const { return (playerEFlags_ & 0x300u) != 0; }
    uint32_t playerTurretBits() const { return playerOnTurret() ? playerEFlags_ & 0x300u : 0u; } // eFlags 0x100 / 0x200 / 0x300 of the turret use
    // The eye on a turret (0x4e8b70 → 0x4d7730): the turret's tag_player.
    // Cursor hint of what the use key would use (ps+0x578 hint, +0x57c string; 0x534d40). hint: 0 none, 1 HINT_NONE,
    // 2 HINT_ACTIVATE, 3 HINT_HEALTH, 4 HINT_FRIENDLY (setcursorhint 0x4f0c50, table 0x5a965c); a weapon hint
    // (weapon index + 4) is given as `weapon`. text: the localized string key of the hint string, "" for none.
    struct PlayerUseHint {
        int hint = 0;
        std::string weapon;
        std::string text;
    };
    const HintStringTable& hintStrings() const { return hintStrings_; }
    const PlayerUseHint& playerUseHint() const { return playerUseHint_; }
    // The use hint of a usable vehicle (0x534d40 case 0xc, entity type 0xc): hint 2, and when its weapon (entityState +2, the vehicle's
    // turretWeapon) has a useHintString (weapon def +0x56c non-empty) that string (def +0x574); otherwise no text.
    PlayerUseHint vehicleUseHint(const std::string& turretWeapon);
    // A float dvar by name (cvars, case-insensitive) or `def` when it is unset or not a number.
    float cvarFloat(const std::string& name, float def) const;
    // cg_fov (float, default 80, range 1..160, registered at 0x4a11a9): the base field of view of the player view. CG_CalcFov (0x4ae7b0) starts
    // from it, the aim zoom moves from it towards the weapon's adsZoomFov, and the look sensitivity divides by it (0x4ae970). Scripts change it
    // with setsavedcvar (duhoc_assault.gsc:1163 narrows it to 55 while the player lies shell-shocked on the beach). Clamped to the range.
    float cgFov() const { return std::clamp(cvarFloat("cg_fov", 80.0f), 1.0f, 160.0f); }
    // The text of an iprintln / iprintlnbold call (the message builder 0x4eb9b0, in the 1.3 Linux dedicated server 0x8110720):
    // the arguments joined by buildHintString (a localized reference behind 0x14 unless it comes first, a plain value or a
    // player's name behind 0x15), so a localized argument such as &"WEAPON_MP40" is localized by the client too. Throws the
    // script errors of the builder; `warn` receives its letter warning.
    std::string gameMessageText(script::CallContext& c, std::string* warn = nullptr) const;
    // After the player's death: no view weapon (ent+2 = 0, cgame 0x4b6a0a) and the dead view yaw (ps+0x10c).
    bool playerDeadWeaponless() const { return playerDeadWeaponless_; }
    // P_DamageFeedback (0x4e7040): damageEvent (ps+0xf8) counts damage frames; pitch/yaw (ps+0x100/+0xfc) are the
    // damage direction's angles · 256/360 (255/255 for world damage), count (ps+0x104) = min(127, blood · 100 /
    // max health). The aim spread scale also grows by count (ps+0x5b0).
    struct DamageFeedback { int event = 0, pitch = 0, yaw = 0, count = 0; };
    const DamageFeedback& playerDamageFeedback() const { return damageFeedback_; }
    // A network client: the player state's damage feedback fields (docs/spec/mp-hud.md "Hit direction and damage
    // feedback"); a new damageEvent value is a new damage frame.
    void mpSetRemoteDamageFeedback(int event, int yaw, int pitch, int count);
    // A network client: the snapshot's player state belongs to another client or another life than the previous one's (clientNum
    // or the spawn count in stats[5] changed; MP cgame 0x4df9f1..0x4dfafc). The new damageEvent is no new damage, and the front
    // end's respawn reset is due (takeDamageFeedbackReset).
    void mpRemoteIdentityChanged(int event);
    // A network client's in-place restart (server command B / n): the next snapshot's damage counter is a new baseline, not
    // new damage (the restarted server's player state starts its counter again; docs/spec/mp.md "Fast restart").
    void mpRemoteRestarted() { remoteDamageEvent_ = -1; }
    // The multiplayer client's respawn reset of the damage feedback (MP 0x4e0190: kicks, kick time and direction icons cleared): true
    // once after a spawn of the own client or a change of identity of a network client's player state.
    bool takeDamageFeedbackReset() { return std::exchange(damageFeedbackReset_, false); }
    // How many of those respawn resets happened (the same moments): the low-health overlay restarts on each (0x4e0190), so the
    // health of a killcam's followed client does not keep it pulsing after the own respawn.
    int mpRespawnResets() const { return respawnResets_; }
    // Game time (ms) of the last damage the player dealt to a living enemy actor (hitMarkerTrigger), -1 before the first. The front end
    // draws the hit marker from it when the option iw2_hitMarker is on (src/game/hitmarker.h).
    int64_t playerHitMarkerMs() const { return hitMarkerMs_; }
    // Game time (ms) of the last of those hits that killed the actor (it reached the death branch of the damage), -1 before the first.
    int64_t playerHitMarkerKillMs() const { return hitMarkerKillMs_; }
    // Drawn vehicle fields a freed vehicle (script_vehicle_corpse, eType 0xd) kept from freevehicle; none for other entities.
    struct CorpseVehicle { float turretPitch = 0, turretYaw = 0, bodyPitch = 0, bodyRoll = 0, steer = 0, travel = 0; };
    static std::optional<CorpseVehicle> corpseVehicle(const Entity& e) {
        if (e.vehicle) return std::nullopt;
        const script::Value p = e.obj->get("$corpseTurretPitch"), y = e.obj->get("$corpseTurretYaw");
        if (!p.isNumber() || !y.isNumber()) return std::nullopt;
        auto num = [&](const char* k) { const script::Value v = e.obj->get(k); return v.isNumber() ? v.asFloat() : 0.0f; };
        return CorpseVehicle{p.asFloat(), y.asFloat(), num("$corpseBodyPitch"), num("$corpseBodyRoll"), num("$corpseSteer"), num("$corpseTravel")};
    }
    // One player-state event of the own player (pmove): its cgame sounds and, for a hard landing, the fall damage.
    void applyPlayerEvent(int ev, int parm);
    // The fall damage of a landing event (0x74..0x8a) on a client entity: ClientEvents (SP 0x4e75f0, MP 0x80f52da) -> G_Damage with
    // MOD_FALLING; in multiplayer that goes to CodeCallback_PlayerDamage (docs/spec/mp-pmove.md).
    void clientFallEvent(Entity& client, int ev, int parm);
    void otherPlayerMoveEventSound(const Entity& client, int ev);
    void moveEventSoundAt(const Vec3& at, int ev); // the same sounds at a point (the killcam replays a puppet's archived steps)
    // Shell shock of the player (shellshock / stopshellshock builtins, src/game/shellshockworld.cpp): the precached
    // name index (1-based, 0 = none), the start time and the duration; shellShockRecord() is the loaded record, null
    // without an active shock. The shock is over once timeMs() >= startMs + durationMs.
    struct ShellShockState {
        int index = 0;
        int64_t startMs = 0;
        int durationMs = 0;
    };
    // In multiplayer every client has its own shock (MpClient); this is the local client's.
    ShellShockState shellShock() const;
    const ShockRecord* shellShockRecord() const;
    // precacheshellshock names in precache order (index - 1); the network server publishes them as configstrings.
    const std::vector<std::string>& shellShockNames() const { return shockNames_; }
    // A network client's world: the local player's shock from the snapshot (name "" = none), loading the record by name.
    void mpSetRemoteShellShock(const std::string& name, int64_t startMs, int durationMs);
    // A network client's world: the cursor hint of the snapshot's player state (hint 0 = none, text "" = no string).
    // hint: the player state's hintType; weapon: for a weapon hint (weapon number + 4, above 4) the weapon's name.
    // The weapon of the newest snapshot's player state (ps weapon): the "current weapon" the pickup prompt compares with.
    void mpSetRemoteWeapon(const std::string& weapon);
    void mpSetRemoteUseHint(int hint, const std::string& text, const std::string& weapon = std::string());
    // earthquake (0x4f4330) sends event 0xc7 (scale in event param, duration ms, origin, radius) to the clients: kept as a log for the
    // front end (TODO(spec): [stays: cgame handler not read] the cgame handler's shake). viewkick (0x4f7a40) stores client +0x8658 (count) and +0x865c (player origin - arg).
    struct Earthquake { float scale; int durationMs; Vec3 origin; float radius; int64_t startMs; };
    const std::vector<Earthquake>& earthquakes() const { return earthquakes_; }
    const std::optional<Vec3>& sunlightOverride() const { return sunlight_; }
    // pm_flags 0x100000 (friendly under the crosshair, within g_friendlyfireDist) and 0x200000 (enemy within the
    // weapon's enemyCrosshairRange), set by the client think (0x535070).
    uint32_t playerCrosshairFlags() const { return crosshairFlags_; }
    // The crosshair name target (ps+0x8678, 0x535070) of the last update as the two HUD lines 0x534aa0 sends as configstrings
    // 0xb (name) and 0xc (weapon display name) for an actor; empty when there is no target or it has no name.
    // ps+0x8678 as an entity number (-1 = none): the entity islookingat (0x5399b0) compares against.
    int crosshairTarget() const { return crosshairTarget_; }
    const std::string& crosshairNameLine() const { return crosshairName_; }
    const std::string& crosshairWeaponLine() const { return crosshairWeaponLine_; }
    std::optional<float> playerDeadYaw() const { return playerDeadYaw_; }
    // Whether an actor may take a turret (0x51d6d0, docs/spec/turrets.md "Gunner methods"): owner, free, and the enemy rules.
    bool turretUsableBy(Entity& actor, Entity& turret);
    bool turretEnemyAllows(Entity& actor, Entity& turret); // 0x51d3c0
    bool playerTurretEye(Vec3& eye);
    // Per rendered frame on a turret: the pitch/yaw the turret takes toward `view`
    // inside its arcs, and tag_player at a given pitch/yaw, so the drawn gun and the eye use one pair.
    bool playerTurretAnglesFor(const Vec3& view, float& pitch, float& yaw);
    bool playerTurretEyeAt(float pitch, float yaw, Vec3& eye);
    // The weapon of the turret the player uses (ps+0x568's weaponinfo), "" when not on one.
    // The turretWeapon of the vehicle the player rides ("" when none). 0xf70e50 is ps+0x568 (cg ps base 0xf708e8, weapon ps+0xb0 =
    // 0xf70998), the entity number VEH_LinkPlayer stores there (0x511774, 0x7ff = none); 0x4bd000 reads that entity's centity byte
    // +0xa2 = entityState weapon (+2), which the vehicle setup writes (0x50d8a3) as the weapon index of its turretWeapon name.
    std::string playerVehicleTurretWeapon();
    // The turret view jitter (cgame 0x4aee10): true while the player's turret fired in its last think (ps+0x564 == 2, set by the
    // fire function 0x51b250 after the idle think set it to 1); vert / horiz are the weapon's vertViewJitter / horizViewJitter (degrees).
    bool playerTurretFireJitter(float& vert, float& horiz) {
        if (!playerOnTurret() || !playerTurret_ || !playerTurret_->turret || playerViewLocked_ != 2) return false;
        vert = weaponFloat(playerTurret_->turret->weapon, "vertviewjitter");
        horiz = weaponFloat(playerTurret_->turret->weapon, "horizviewjitter");
        return true;
    }
    Entity* playerTurretEntity() const { return playerOnTurret() && playerTurret_ && playerTurret_->turret && !playerTurret_->obj->removed ? playerTurret_ : nullptr; }
    std::string playerTurretWeapon() const { return playerOnTurret() && playerTurret_ && playerTurret_->turret ? playerTurret_->turret->weapon : std::string(); }
    // The view clamp on a turret (PM_UpdateViewAngles 0x50b120 with eFlags & 0x300): pitch and yaw within
    // base ± range (ps+0xe8 / +0xec, +0xf0 / +0xf4).
    void clampPlayerView(float& pitch, float& yaw) const;
    // Getting off a turret (0x51b3d0): the origin to continue from and the stance to return to (client stance
    // event 0x8e prone / 0x8d crouch / 0x8c stand from turret +0x68; −1 none). Taken once by the front end.
    struct TurretRelease { Vec3 origin; int stance = -1; };
    std::optional<TurretRelease> takeTurretRelease() { return std::exchange(turretRelease_, std::nullopt); }
    // The last turret shot's bullet (tests): the turret's entity number, the start and the end with its spread.
    struct TurretShot { int turret = -1; Vec3 start{}, end{}; };
    const TurretShot& lastTurretShot() const { return lastTurretShot_; }
    // Script teleports of the player for the front end's player state: setorigin (0x538410 → SetClientOrigin
    // 0x4e8890) and setplayerangles (0x538560 → 0x4e8940).
    std::optional<Vec3> takePlayerTeleport() { return std::exchange(playerTeleport_, std::nullopt); }
    std::optional<Vec3> takePlayerViewAngles() { return std::exchange(playerViewAngles_, std::nullopt); }
    // A multiplayer client spawn of the local player (ClientSpawn clears the whole player state, docs/spec/mp.md): the front
    // end restarts its movement state (stance, view height, lean, aim) at the spawn origin. Taken once.
    std::optional<Vec3> takePlayerSpawn() { return std::exchange(playerSpawn_, std::nullopt); }
    // The view angles the player link (playerlinktodelta / playerlinktoabsolute) computed in the last server frame(s); `absolute`
    // for an absolute link (the angles are the tag's), else the view turned by the tag's rotation since the last frame.
    struct LinkView {
        Vec3 angles;
        bool absolute = false;
    };
    // dontinterpolate on the player since the last call: the next snapshot is not interpolated with the previous one.
    bool takePlayerNoInterp() { return std::exchange(playerNoInterp_, false); }
    std::optional<LinkView> takePlayerLinkView() { return std::exchange(playerLinkView_, std::nullopt); }
    // playerlinktodelta / playerlinktoabsolute: the player is placed by the link (pm_type 1, no own movement);
    // absolute links also set pm_flags 0x8000 / 0x10000000 (src/game/playerlink.cpp).
    bool playerLinked() const { return playerLink_.has_value(); }
    bool entityLinked(int number) const { return links_.count(number) != 0; } // has a linkto parent (ent+0x1c8)
    // Entity +0x1c8 (tagInfo) is set by every link to a parent (`linkto`, the vehicle seat, `playerlinkto*`): ClientThink 0x4e7c05 reads it for pm_type.
    bool playerHasLinkParent() const { return playerLink_.has_value() || (player_ && links_.count(player_->number) != 0); }
    // The cheat commands noclip / ufo (G_ClientCommand 0x4ea9b1 / 0x4ea9d8 -> 0x4ea170 / 0x4ea220): behind the cheat gate
    // (0x4e9500: sv_cheats set, else the client command `print "GAME_CHEATSNOTENABLED"`; player health above 0, else
    // `print "GAME_MUSTBEALIVECOMMAND"`) they toggle client+0x8628 / +0x862c and print GAME_NOCLIPON/OFF, GAME_UFOON/OFF.
    // Return whether the flag was toggled.
    bool cheatNoclip() { return cheatToggle(noclip_, "GAME_NOCLIPON", "GAME_NOCLIPOFF"); }
    bool cheatUfo() { return cheatToggle(ufo_, "GAME_UFOON", "GAME_UFOOFF"); }
    // god / demigod / notarget (0x4e9f90 / 0x4ea030 / 0x4ea0d0, same gate 0x4e9500): toggle client-entity flags +0x128 & 1 / 2 / 4 and print
    // GAME_GODMODE_ON/OFF, GAME_DEMI_GODMODE_ON/OFF, GAME_NOTARGETON/OFF. Effects: god is read by combat ($godmode on the player);
    // Consumers: god and demigod in G_Damage (0x5282b3 / 0x5283d2: the entity objects carry `$godmode` / `$demigod`), notarget in the enemy search
    // 0x54e230 (0x54e326), the cover script check 0x54bb30 (0x54bbc9) and getclosestenemysqdist 0x53c290 (0x53c37b): `$notarget` next to `ignoreme`.
    // EV_GRENADE_SUICIDE (0xc8, 0x4e776b: health 0 and player_die unless god / demigod): World::playerGrenadeInHand.
    bool cheatGod();
    bool cheatDemigod();
    bool cheatGodCycle(); // F10: god on -> demigod on -> off, one message per step
    bool godOn() const { return playerFlag("$godmode"); }
    bool demigodOn() const { return playerFlag("$demigod"); }
    bool cheatNotarget();
    bool playerGod() const { return playerFlag("$godmode"); }
    bool playerDemigod() const { return playerFlag("$demigod"); }
    bool playerNotarget() const { return playerFlag("$notarget"); }
    bool playerNoclip() const { return noclip_; }
    bool playerUfo() const { return ufo_; }
    // ClientThink's pm_type for the player (0x4e7c05..0x4e7c5a): noclip 2, ufo 3, else by health and the link
    // (pmClientType, pmove.h). `linked` is the playerlinkto link (TODO(spec): [stays: not read] other entity links, ent+0x1c8).
    int playerPmType() const;
    // The key table of the client (buttonpressed / getcommandfromkey); null in a headless run, where no key is bound or down.
    const ClientInput* clientInput = nullptr;
    // Bone controls of a turret model (0x51d740 / 0x4ab0d0) for turret pitch and yaw relative to its angles.
    // Client prone tilt of an actor's tag_origin at client time `nowMs` (0x4c1cc0): mode 1 (prone) pitch = f x +0x168,
    // roll 0; mode 2 (corpse blend) pitch f x +0x168, roll f x +0x16c; lift f x +0x164; false when neither applies.
    bool actorProneTilt(const Entity& e, int64_t nowMs, float& pitch, float& roll, float& lift) const;
    static std::vector<std::pair<int, assets::Quat>> turretBoneControls(const assets::XModelParts& parts, float pitch, float yaw,
                                                                         float drop = 0.0f);
    // The gun's own animation as a multiplayer client draws it (docs/spec/turrets.md "The gun's own animation"; VAs in the
    // patch 1.3 MP executable: tree 0x4cc350, per-frame set 0x4cc3d0, step 0x4cfbb0). `turretDrawnFiring`: the animation
    // wanted now, the weapon's fireAnim (true: the gun's eFlags 0x40, unless it is the turret of the shown player state) or its
    // idleAnim. `turretDrawPose` steps the gun's tree from the render time of its last call to `renderMs`, sets the wanted
    // animation and returns the pose with the bone controls on it; nullopt outside multiplayer and for a weapon without the two
    // animations (the caller draws the bind pose with the controls). `turretDrawFireWeight`: the fire animation's weight, 0..1.
    bool turretDrawnFiring(const Entity& t) const;
    std::optional<assets::XPose> turretDrawPose(Entity& t, const assets::XModelParts& parts, float pitch, float yaw, int64_t renderMs);
    float turretDrawFireWeight(const Entity& t) const;
    float turretDrawFireTime(const Entity& t) const; // the fire animation's time, 0..1 of its cycle
    // Bone controls of a vehicle model (the server controller 0x5127a0, entity handlers 9 and 10 of the table 0x5a5750):
    // tag_body, tag_turret and tag_barrel from the vehicle's jolt and turret angles.
    static std::vector<std::pair<int, assets::Quat>> vehicleBoneControls(const assets::XModelParts& parts, const VehicleState& v);
    // The ridden vehicle's tag_body axes (rows forward, left, up); false when the player is not in a vehicle.
    bool playerVehicleBodyAxis(std::array<Vec3, 3>& axis);
    // The ridden vehicle's tag_player world position and up axis, and the player's eye (origin + view height 60); false
    // when the player is not in a vehicle. For --drive output and tests.
    bool playerVehicleSeat(Vec3& tagPos, Vec3& tagUp, Vec3& eye);
    // The tank direction ownerdraws' (90 / 91, cgame 0x4aa1b0 / 0x4aa360) world yaws: the ridden vehicle's angles[1] (centity +0x158)
    // and the yaw of its tag_barrel forward (0x4ab9e0 + axis to angles 0x424b70); false when not in a vehicle.
    bool playerVehicleHudYaws(float& bodyYaw, float& barrelYaw, bool& hasBarrel);

    // Bounds of brush submodel "*N" (lump 35), used by triggers and brush models.
    bool submodelBounds(const std::string& model, Vec3& mins, Vec3& maxs) const;
    // Brush-model positions (docs/spec/entities.md "Brush-model positions"): what `getorigin` answers (0x4ee250: a brush model's linked box
    // centre, any other entity its origin) and where the client plays the entity's loop sound (0x4aaf90: the origin plus, for a brush model,
    // the unrotated centre of the submodel bounds; nullopt without an origin).
    script::Value scriptGetOrigin(const script::ObjectPtr& o) const;
    std::optional<Vec3> loopSoundOrigin(const script::ObjectPtr& o) const;
    // The bounds of the map's world model (model 0); false when the map has none.
    bool worldBounds(Vec3& mins, Vec3& maxs) const {
        if (submodels_.empty()) return false;
        mins = submodels_[0].first;
        maxs = submodels_[0].second;
        return true;
    }
    std::string vehicleCollmap(Entity& vehicle);
    std::string lookupVehicleCollmap(Entity& vehicle);
    static std::string corpseCollmap(const Entity& e); // the collmap brush ("*N") a freed vehicle keeps, else empty
    bool tryPushEntity(Entity& ent, Entity& pusher, const Vec3& move, const Vec3& turn);
    void updateVehicleEngineSound(Entity& e);
    float soundBlendValue(const Entity& e) const;
    float soundBlendFrac_ = 1.0f; // the client render fraction of the last refresh; 1 = the latest value (hosts that never refresh)
    void updateSoundBlend(Entity& e); // client side of a sound_blend entity (ET_SOUND_BLEND, cgame 0x4ac8a0)
    void vehicleJolt(Entity& e, const Vec3& dir, float intensity, float speedFraction = 0.0f, float decel = 0.0f);
    void vehicleTouch(Entity& e, const Vec3& prevOrigin, const Vec3& prevAngles);
    void vehicleTouchTriggers(Entity& v); // G_TouchTriggers (0x4e7320) for a vehicle (src/game/vehicletriggers.cpp)
    void actorTouchTriggers(Entity& a);   // G_TouchTriggers (0x4e7320) for an actor (src/game/actortriggers.cpp)
    void deliverActorTouches();           // the recorded actor touches become "trigger" notifies (stage 3, 0x4dab00)

    // Built-ins the scripts called that are not implemented yet, with call counts.
    const std::map<std::string, int>& missingBuiltins() const { return missing_; }
    // Called-by-scripts names that have no implementation (registered as counting no-ops by registerMissingStubs).
    const std::set<std::string>& stubbedBuiltins() const { return stubbed_; }
    std::function<void(const std::string&)> print = [](const std::string&) {};

    // Sound output, set by the front end. playSound(alias, origin or nullptr for local, &duration seconds, owner): `owner` is the slot owner of the
    // generic play 0x4423d0 (entity number, kWorldSoundOwner for world events, -1 none), see audio::PlayOptions.
    // returns a handle (0 = nothing played); stopSound(handle).
    std::function<int(const std::string&, const Vec3*, float*, int)> playSound = [](const std::string&, const Vec3*, float*, int) { return 0; };
    std::function<bool(const std::string&)> soundExists = [](const std::string&) { return true; }; // soundexists (0x4ef380 -> 0x428320)
    // Whether an alias plays on the voice channel; set by the front end (docs/spec/facial.md "OpenIW2 extra: MP talking faces").
    std::function<bool(const std::string&)> soundIsVoice;
    // OpenIW2 extra (src/game/mptalk.cpp): how far a drawn multiplayer client's mouth is open for a voice line at the render clock
    // (0..1), and the talker animation to mix over the pose of its models: `frame` of `anim` at `weight` against the tree's 1.
    float mpTalkWeight(const Entity& e, int64_t renderMs) const;
    bool mpTalkOverlay(const Entity& e, int64_t renderMs, const assets::XAnim*& anim, float& frame, float& weight);
    // A sound of `seconds` started: a voice line makes its speaker talk. `speaker` is the entity the sound was started on or
    // that the server's event names, kSpeakerAbsent, or kSpeakerUnknown for a network client's event that names nobody (then
    // the player nearest to `origin`, the local one included).
    void mpTalkSound(const std::string& alias, const Vec3* origin, int speaker, float seconds);
    // Debug / tests: whether the entity holds a voice line at that time, drawn or not.
    bool debugMpTalking(int entity, int64_t ms) const {
        const auto it = mpTalk_.find(entity);
        return it != mpTalk_.end() && ms > it->second.startMs && ms < it->second.endMs;
    }
    // Debug (IW2_SHOT_TALK): the entity speaks a line from startMs to endMs.
    void debugMpTalk(int entity, int64_t startMs, int64_t endMs) { mpTalk_[entity] = {startMs, endMs}; }
    std::function<void(int)> stopSound = [](int) {};
    // Vehicle engine loop: a low/high alias pair blended by a fraction (Mixer::playBlend / setBlend).
    // playBlendSound(low, high, fraction, origin, owner) -> handle; setBlendSound(handle, fraction, origin) -> false when the voice is gone (culled
    // beyond the blended dist_max, stolen or stopped), see Mixer::setBlend.
    std::function<int(const std::string&, const std::string&, float, const Vec3&, int)> playBlendSound =
        [](const std::string&, const std::string&, float, const Vec3&, int) { return 0; };
    std::function<bool(int, float, const Vec3&)> setBlendSound = [](int, float, const Vec3&) { return false; };

    // Live script HUD elements (kind "hudelem"); fields as set by scripts, "$…" fields by built-ins.
    const std::vector<ObjectPtr>& hudElems() const { return hudElems_; }
    // HUD grenade indicator input (cgame 0x4be210 reads pos.trBase / pos.trDelta of eType 3 entities whose weapon has
    // projExplosionType "grenade", def +0x390 == 0): one entry per live grenade missile.
    struct HudGrenade { Vec3 base, delta; };
    std::vector<HudGrenade> hudGrenades();
    // HUD stock of the player's weapon when it has a shared cap group (0x4dcd60 group sum); -1 otherwise (use the weapon's own counters).
    int hudGroupStock(const std::string& weapon);

    const std::array<Objective, 16>& objectives() const { return objectives_; }
    // The worldspawn "northyaw" (configstring 10) as degrees; 0 when empty.
    float northYaw() const { return float(std::atof(northYaw_.c_str())); }
    // Compass friendlies (ownerdraw 87, server 0x4db2ee..0x4db37b): with drawcompassfriendlies (0x4f4450, flag 0x1c61050) on, every
    // living ally actor whose `drawoncompass` field (actor +0x2120) is set is listed with its origin and yaw.
    // pingEndMs: the entry's sound-ping end (0xf79a88 +16, 0 = none), read by the friendly pass of 0x4c0f20.
    // chatPingEndMs: the compass slot's quick-message ping time (docs/spec/mp-chat.md "Compass ping"; 0 = none): while it lies ahead the
    // arrow blinks with objective_friendly_chat (game::mpCompassPingBlinkOn).
    struct CompassMarker { Vec3 pos{}; float yaw = 0; int64_t pingEndMs = 0; int64_t chatPingEndMs = 0; };
    std::vector<CompassMarker> compassFriendlies() const;
    // Compass sound pings (0x4c0e20): an actor's weapon fire (EV_FIRE_WEAPON 0x4b7800 -> 0x4b79bb, length of the fire sound) and an
    // actor's MG42 fire (0x4bb0b6, 50 ms at the turret origin). Axis actors' pings are drawn by ownerdraw 87 (compassping_enemyfiring).
    const CompassPings& compassPings() const { return compassPings_; }
    // Registers a ping for an actor (team string from its `team` field) at pos lasting durationMs (0x4c0e20).
    void compassPing(const Entity& actor, const Vec3& pos, int durationMs);
    // Compass tanks (ownerdraw 88, 0x4c1700): vehicles with addvehicletocompass set (+0x190), entity type 0xc: origin and yaw.
    std::vector<CompassMarker> compassVehicles() const;
    // Test hook (IW2_KILL_VEHICLES): damage an entity as an explosion without an attacker.
    // Debug (iw2game --item-test): a weapon item at the player's origin and the player's stock / clip of a weapon.
    void debugSpawnItem(const std::string& weapon);
    void debugLinkPlayer(int parent) { Link l; l.parent = parent; l.tag = ""; links_[player_->number] = l; } // as `player linkto(parent)`
    void debugUnlinkPlayer() { links_.erase(player_->number); }
    // Test hook: a weapon item of `weapon` at `origin` flying with `velocity` (TR_GRAVITY from now), run by G_RunItem (runItems).
    Entity& debugDropItem(const std::string& weapon, const Vec3& origin, const Vec3& velocity);
    static constexpr int kItemNoGround = 0x7ff; // groundEntityNum (+0xc) ENTITYNUM_NONE
    // Test hook: a rocket of `weapon` fired by the player from `start` along `dir` (G_FireRocket 0x527810).
    Entity& debugSpawnRocket(const std::string& weapon, const Vec3& start, const Vec3& dir) { return spawnRocket(*player_, weapon, start, dir); }
    // tests: id of the entity a bullet-mask locational trace (Bullet_Fire, mask 0x280e831) from start to end hits first, -1 for none.
    int debugBulletTraceEntity(const Vec3& start, const Vec3& end) {
        int loc = 0;
        return locationalTrace(start, end, 0x280e831u, nullptr, nullptr, loc).entity;
    }
    Entity& debugSpawnRocketFrom(Entity& parent, const std::string& weapon, const Vec3& start, const Vec3& dir) { return spawnRocket(parent, weapon, start, dir); }
    // Test hook: Bullet_Fire from the player along start -> end; the entity the bullet hit, else null.
    void debugResetPrediction() { predictionDepth_ = 0; predictionSaves_.clear(); } // test hook: a script error leaves the counter set
    void debugAddAmmo(Entity& player, const std::string& w, int amount) { addAmmo(inventory(player), w, amount, false); }
    Entity* debugFireBullet(const Vec3& start, const Vec3& end) { return fireBullet(*player_, start, end, 10, player_); }
    // Test hook: Bullet_Fire from any entity (its `weapon` field names the weapon, as for actors).
    Entity* debugFireBulletFrom(Entity& shooter, const Vec3& start, const Vec3& end) { return fireBullet(shooter, start, end, 10, &shooter); }
    bool debugTurretMuzzle(Entity& turret, Vec3& pos) { return turretTag(turret, "tag_flash", pos); } // tests
    // Test hook: a vehicle's turret shot, Bullet_Fire with the turret weapon named (as fireturret passes it) and that weapon's damage.
    Entity* debugFireTurretBullet(Entity& vehicle, const Vec3& start, const Vec3& end, const std::string& weaponName) {
        return fireBullet(vehicle, start, end, weaponDamage(weaponName), &vehicle, weaponName);
    }
    void debugExpireDangerPlanes(Entity& e) { expireDangerPlanes(e); } // test hook: the per-think expiry 0x54b4d0
    bool debugMuzzlePosition(Entity& e, Vec3& out) { return muzzlePosition(e, out); } // test hook: the muzzle 0x500b40
    void debugAddDangerPlane(Entity& e, const Entity& source, const Vec3& a, const Vec3& b) { addDangerPlane(e, source, a, b); }
    Entity& debugSpawnGrenade(const std::string& weapon, const Vec3& start, const Vec3& velocity, int fuseMs) {
        return spawnGrenade(*player_, weapon, start, velocity, fuseMs);
    }
    // Test hook: a weapon item of `weapon` with the given item ammo (stock, clip; 0 = unset) at the player, used like F (0x5341a0 ->
    // Pickup_Weapon). Returns the dropped item (the swapped-out weapon), or nullptr.
    Entity* debugUseWeaponItem(const std::string& weapon, int stock, int clip);
    // Test hooks: a weapon item at `origin` / `angles` (left to G_RunItem, it settles like a map item), and using an existing item
    // like F; debugUseItem returns the dropped item (the swapped-out weapon), or nullptr.
    Entity& debugSpawnWeaponItem(const std::string& weapon, const Vec3& origin, const Vec3& angles);
    Entity* debugUseItem(Entity& item);
    void debugSetClip(const std::string& weapon, int rounds);
    std::pair<int, int> debugAmmo(const std::string& weapon);
    // Tests: the hit-location multiplier (0x528100) for an attacker holding `weapon` ("" = no weapon).
    // Vehicle immunity filter of G_Damage (0x5122f0, called at the top of 0x528050 when ent+0x108 is set): true = ignored.
    static bool vehicleIgnoresDamage(const VehicleInfo& info, int mod, int dflags);
    // The effect whose marks a bullet of impact `type` adds on `surface`, or "" (deliberate deviation, docs/spec/effects.md).
    std::string impactMarkFallback(int type, int surface);
    float debugLocMultiplier(const std::string& weapon, const std::string& location) {
        player_->obj->set("$weapon", script::Value(weapon));
        return hitLocationMultiplier(weapon.empty() ? nullptr : player_, location);
    }
    void debugDamage(Entity& e, int amount);
    // Tests: an explosion at a point (the splash of a rocket that went off there).
    void debugRadiusDamage(const Vec3& origin, Entity* attacker, float inner, float outer, float radius, const std::string& mod) {
        radiusDamage(origin, attacker, inner, outer, radius, nullptr, mod);
    }
    // Tests: pushing a state on an actor's stack at once (request applied); the precacheshellshock names are shellShockNames() above.
    void debugPushAiState(Entity& e, int state) { aiPushState(e, state); aiApplyRequests(e); }
    void debugDamageAt(Entity& e, Entity* attacker, int amount, const Vec3& dir, const std::string& location, Entity* inflictor = nullptr,
                       const std::string& mod = "MOD_UNKNOWN") {
        damage(e, attacker, amount, dir, e.obj->get("origin").asVector(), mod, location, 0, inflictor);
    }
    float debugHitLocationMultiplier(const std::string& location) { return hitLocationMultiplier(nullptr, location); }
    void debugSetNoclip(bool noclip, bool ufo) { noclip_ = noclip; ufo_ = ufo; }
    size_t debugKnockbackCount() const { return playerKnockbacks_.size(); }
    // Tests: the damage feedback fields a viewkick writes (client +0x8658 count, +0x865c direction).
    int debugDamageBlood() const { return damageBlood_; }
    Vec3 debugDamageFrom() const { return damageFrom_; }
    void debugActorDelayedDeath(Entity& e) { actorDelayedDeath(e); }
    void debugSetActorAnimScript(Entity& e, const std::string& name, int movemode, int animMode); // tests: the animscript switch 0x53ac90
    // Debug (iw2game --autoplay): a point where the player's standing box touches the trigger entity (triggerContact with the
    // player box of runTriggers), sampled over the trigger's bounds (brush submodel or radius); false when none is found.
    bool debugTriggerEntryPoint(Entity& e, Vec3& out);
    bool debugTriggerTouches(Entity& e, const Vec3& feet); // the player standing box at `feet` touches the trigger
    // Debug (iw2game --autoplay): what the use key would pick from this eye position looking along `forward` (the use scan
    // 0x534490 with the eye → target line test), without moving the player; null when nothing.
    Entity* debugUseTarget(const Vec3& eye, const Vec3& forward);
    // Test hooks (iw2game IW2_TOUCH_TEST / IW2_ROCKET_TEST): the vehicle touch callback with the vehicle placed 100 units
    // behind `t` moving at 400 units/s towards it; a vehicle rocket fired from 300 units away at `t`.
    void debugVehicleTouch(Entity& v, Entity& t);
    void debugVehicleRocket(Entity& v, Entity& t);
    bool drawCompassFriendlies() const { return drawCompassFriendlies_; }
    void setDrawCompassFriendlies(bool on) { drawCompassFriendlies_ = on; }
    std::vector<ClientCommand> takeClientCommands() { return std::exchange(clientCommands_, {}); }
    // Script menus (src/game/menus.cpp): the client command "cmd mr <menu index> <response>" (exe 0x4ea700) notifies the player
    // "menuresponse" (menu name, response). menuNames() is the precached list (configstrings 0x4ad+index).
    void menuResponse(int menuIndex, const std::string& response);
    const std::vector<std::string>& menuNames() const { return menus_; }
    // Names given to precacheItem / precacheModel / precacheShader / precacheString (key: the builtin name in lower
    // case) in call order; localized strings by their key.
    // The fog (setExpFog / setCullFog, "<near> <far> <density> <r> <g> <b> <ms>") and ambient ("n\<alias>\t\<time>",
    // "t\<time>") as the configstrings of a network game carry them; empty until set.
    const std::string& fogConfig() const { return fogConfig_; }
    // A sound alias the scripts played: a network server registers it as a sound configstring (docs/spec/net.md
    // section 11), in first-play order; precached("sound").
    void noteSound(const std::string& alias) {
        auto& l = precached_["sound"];
        if (!alias.empty() && std::find(l.begin(), l.end(), alias) == l.end()) l.push_back(alias);
    }
    // playLoopedFx calls: (loadfx index, repeat delay in s, origin).
    std::string fxName(int id) const { return id >= 0 && size_t(id) < fxNames_.size() ? fxNames_[size_t(id)] : std::string(); } // loadfx's path
    std::vector<std::tuple<int, float, Vec3>> loopedFxList() const {
        std::vector<std::tuple<int, float, Vec3>> out;
        for (const auto& l : loopedFx_) out.emplace_back(l.id, l.delayS, l.origin);
        return out;
    }
    const std::string& ambientConfig() const { return ambientConfig_; }
    const std::vector<std::string>& precached(const std::string& kind) const {
        static const std::vector<std::string> none;
        const auto it = precached_.find(kind);
        return it == precached_.end() ? none : it->second;
    }
    // freezecontrols(): client +0x8630 (0x5392e0); the front end ignores movement and button input while it is set.
    bool controlsFrozen() const { return controlsFrozen_; }
    // ClientThink 0x4e7bc0: pm_flags 0x8000 is set by freezecontrols (client +0x8630) or an absolute playerlinkto (+0x8698).
    bool playerControlsFrozen() const { return controlsFrozen_ || (playerLink_ && playerLink_->absolute); }
    // A level change requested by changelevel/missionsuccess/missionfailed that is due now (empty otherwise).
    std::optional<LevelChange> dueLevelChange() const {
        if (levelChange_.pending && timeMs_ >= levelChange_.atMs) return levelChange_;
        return std::nullopt;
    }
    // The server frame's handling of a due change (0x4d9f90): clears the due time (0x1c60f54) and returns what happens. With the
    // movie-pending flag (0x1c60fe4) the flag is cleared and either the stored cinematic plays (`cinematic <name> 0`, whose end
    // loads the map) or, without a name, the client gets `openvictoryscreen` (victoryScreen set, also queued as a client command)
    // and the map stays stored for `nextlevel`. Otherwise loadgame_continue (failed) or the map load (0x4d9f00).
    std::optional<LevelChange> takeDueLevelChange();
    // The stored next map (0x1c57d88) and the persistent flag of the last changelevel (0x1c60ff0), read by `nextlevel` (0x4d9f00).
    const std::string& storedNextMap() const { return levelChange_.map; }
    bool storedPersistent() const { return levelChange_.persistent; }
    // Player state handed over by a persistent level change (0x4d9dd1 -> 0x4e6c20 writes the client into a memory save). Set before
    // start(); prepareStart() gives it to the new player before the level script runs (stance, origin, view angles and pm_flags
    // are not part of the save).
    // Persistent level change (writer 0x4e6c20, reader 0x4e6de0): the player entity's +0x13c health and +0x140 maxhealth (range table
    // 0x56eeb0), the client's stats words ps+0x108..+0x117 (range table 0x56eec8: +0x108 health copy, +0x10c dead yaw, +0x110 max
    // health, +0x114 a byte flag) and the weapons. TODO(spec): [stays: no port counterpart] the +0x114 byte flag (no port counterpart).
    struct CarriedPlayer {
        Inventory inventory;
        std::string weapon;
        std::optional<int> health, maxhealth; // entity +0x13c / +0x140 (the stats words +0x108 / +0x110 are copies of them)
        std::optional<float> deadYaw;         // ps+0x10c
    };
    void setCarriedPlayer(CarriedPlayer c) { carriedPlayer_ = std::move(c); }
    std::optional<CarriedPlayer> carriedPlayerState();
    // cinematic(name [, timeout]) (0x4f4220) only records the movie (client state 0x1c60ff4, up to 63 characters); it is played when
    // the level change falls due (0x4d9f90 runs `cinematic <name> 0`, whose end continues the level load, 0x49db20 -> 0x4d9f00).
    // The front end takes it with takeCinematic() right before it loads the next map.
    std::string takeCinematic() { return std::exchange(cinematic_, {}); }
    const std::string& mapName() const { return mapName_; }
    // Real (wall-clock) time in ms for the timers the original runs on timeGetTime (the death screen's
    // g_deathDelay). Hosts that never set it (iw2game) run them on world time.
    void setRealTimeMs(int64_t ms) { realMs_ = ms; }

    // Effects started by scripts since the last call: path, origin, forward.
    // entity/tag: bolted (0x4853f0). noMarks: played under 0xf79778 (EV_ROCKET_EXPLODE_NOMARKS / EV_CUSTOM_EXPLODE_NOMARKS).
    struct FxEvent { std::string path; Vec3 origin; Vec3 forward; int entity = -1; std::string tag{}; bool noMarks = false; bool marksOnly = false; int ageMs = 0;
                   bool looped = false; /* a map's looped effect (the network client repeats it), not the effect of an event */ };
    // ageMs: the effect began that long ago (the killcam seeds the effects that were running, played at the drawn time minus the age).
    // takeFxReset: the effects running are not the world's (the killcam starts or ends): drop them before playing these events.
    bool takeFxReset() { return std::exchange(fxReset_, false); }
    // World position of an entity tag (lower case), false when the entity or tag is gone.
    bool entityTagPosition(int number, const std::string& tag, Vec3& out);
    // What the script tag queries read (gettagorigin / gettagangles 0x4eec20): the tag's world position and angles of the server pose.
    bool scriptTagFrame(Entity& e, const std::string& tag, Vec3& origin, Vec3& angles);
    // The tag's world position and axis rows (forward, left, up = the bone rotation applied to x, y, z); hasAxes is false for
    // vehicle tags, whose rotation the bone-control path does not provide.
    bool entityTagOrientation(int number, const std::string& tag, Vec3& origin, std::array<Vec3, 3>& axes, bool& hasAxes);
    std::vector<FxEvent> takeFxEvents() { return std::exchange(fxEvents_, {}); }
    // Hits that push the player since the last call; the host applies them to its PlayerState (applyKnockback, pmove.h).
    // The multiplayer pushes of one client since the last call (finishPlayerDamage; docs/spec/mp.md). The host's own client
    // goes through takePlayerKnockbacks, the others are drained by their movement (bots, network clients).
    std::vector<KnockbackHit> mpTakeKnockbacks(int client);
    float debugMpRadiusVisibility(Entity& t, const Vec3& from) { return mpRadiusVisibility(t, from); }
    std::vector<KnockbackHit> takePlayerKnockbacks() { return std::exchange(playerKnockbacks_, {}); }
    // Screen-shake events for the front end (ViewShake, cgame 0x4bf5e0): MG42 fire (event 0xaf: 0.05, 100 ms, radius 100) and earthquake (0xc7).
    struct ShakeEvent { Vec3 origin; float scale; int durationMs; float radius; int64_t startMs; };
    std::vector<ShakeEvent> takeShakeEvents() { return std::exchange(shakeEvents_, {}); }
    std::vector<ShakeEvent> shakeEvents_;
    // The local player's pickup events 0x90 (new weapon) / 0x91 (ammunition only) for the front end's HUD part (0x4ba680): the weapon, its
    // class "item" / offhand flags (def weaponClass, offhandClass) and whether the weapon is now the player's offhand.
    struct PickupEvent { std::string weapon; bool ammoOnly = false, itemClass = false, offhand = false; };
    std::vector<PickupEvent> takePickupEvents() { return std::exchange(pickupEvents_, {}); }
    std::vector<PickupEvent> pickupEvents_;
    void raisePickupEvent(const std::string& weapon, bool ammoOnly);
    void playPickupSound(const std::string& alias);
    std::vector<FxEvent> fxEvents_;
    std::vector<KnockbackHit> playerKnockbacks_;
    // Bullet tracers requested by impact events (0x4b8140): muzzle point and impact point; the host applies the
    // cg_tracerchance roll and draws them (FxSystem::addTracer).
    struct TracerEvent { Vec3 from, to; };
    std::vector<TracerEvent> takeTracerEvents() { return std::exchange(tracerEvents_, {}); }
    std::vector<TracerEvent> tracerEvents_;
    // Sight-blocking particles of the effect runtime, rebuilt by the host after each effects update (0x48b000).
    void setFxSightBlockers(std::vector<FxSightBlocker> b) { fxSightBlockers_ = std::move(b); }
    // Visibility (0..1) through sight-blocking effects between two points (0x48b090).
    float fxVisibility(const Vec3& start, const Vec3& end) const;
    bool actorSightClear(Entity& actor, Entity& target, const Vec3& from, const Vec3& to, float maxDistSq);

    // The player's weapon inventory (throws for non-players).
    // Out-of-ammo weapon switch (cgame 0x4b7090): the weapon to select, or empty to keep the current one.
    std::string outOfAmmoSwitch(const Inventory& inv, const std::string& current);
    // The last round of a clipOnly weapon was fired (PM_Weapon 0x4de4c0): the weapon is taken from the player's inventory (0x4dc8a0) and
    // leaves the hand at once, as takeweapon does (docs/spec/inventory.md).
    void weaponExhausted(Entity& player, const std::string& weapon);
    // Debug: spawns a weapon_<name> item at the player (iw2view IW2_DEBUG_ITEM, to exercise the touch pickup live).
    void debugSpawnWeaponItem(const std::string& name);
    Inventory& inventory(Entity& player);

    // Dvar names compare case-insensitively (dvar lookup 0x431260 -> 0x43f6d0, the same compare dvarStrList uses): scripts read
    // getCvar("g_gameSkill") for the dvar registered as g_gameskill.
    struct CvarNameLess {
        bool operator()(const std::string& a, const std::string& b) const {
            return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                                [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) < std::tolower(static_cast<unsigned char>(y)); });
        }
    };
    std::map<std::string, std::string, CvarNameLess> cvars;
    // Key bindings of the front end: command (e.g. "+attack") → key names (getkeybinding).
    std::map<std::string, std::vector<std::string>> keyBindings;

    // Weapon definition (weapons/sp/<name>: "WEAPONFILE\\key\\value\\…"), or nullptr.
    const std::map<std::string, std::string>* weapon(const std::string& name);
    AnimLibrary& animLibrary() { return animLib_; }
    const CollisionWorld& collision() const { return *collision_; }

    // Player fires the current weapon from `eye` along `forward` (unit vector).
    // lastShot: the clip ran empty with this shot (event 0xa0 instead of 0x9e: the last-shot sound replaces the fire sound).
    // FireWeapon for the player (0x531c40). spreadDeg is the aim spread angle (fireSpreadDegrees, pmove.h), gunOffset the
    // usercmd gun offset added to the eye. Returns the velocity the shooter loses (a projectile weapon: forward * 64).
    Vec3 playerFire(const Vec3& eye, const Vec3& forward, bool lastShot = false, float spreadDeg = 0, const Vec3& gunOffset = {0, 0, 0});
    // The spread angle of a shot of that weapon in degrees: fireSpreadDegrees (pmove.h) with the weapon's hip spread
    // ranges and adsSpread. aimSpread is the scale from before the command's move.
    float weaponFireSpread(const std::string& weaponName, float viewHeight, float aimSpread, float adsFrac);
    // The same actions for any player entity (the local player's functions call these with the player; the network game
    // calls them for its clients, src/netgame/netcombat.cpp). shooter must be a player entity.
    Vec3 clientFire(Entity& shooter, const Vec3& eye, const Vec3& forward, bool lastShot = false, float spreadDeg = 0,
                    const Vec3& gunOffset = {0, 0, 0});
    void clientMelee(Entity& p, const Vec3& eye, const Vec3& viewAngles);
    void clientThrowGrenade(Entity& p, const std::string& weaponName, const Vec3& eye, const Vec3& viewAngles,
                            const Vec3& playerVelocity, int cookedFuseMs = 0);
    void clientGrenadeInHand(Entity& p, const Vec3& eye, const std::string& weaponName);
    // OpenIW2 extension (docs/spec/grenades.md "Dropping a cooked grenade on death"): the weapon drivers publish the grenade a player
    // is cooking (noteCooking, every step; weapon "" or fuse 0 clears it); a player who dies with one in hand drops it live
    // (dropCookedGrenade, called from the death paths before the death scripts run). Options iw2_grenadeCook and iw2_grenadeDropOnDeath.
    void noteCooking(Entity& p, const std::string& weaponName, int fuseMs);
    void dropCookedGrenade(Entity& p);
    std::string clientOffhandFor(Entity& p, const std::string& offhandClass);
    // Player weapon events (src/game/playeractions.cpp): the melee blow, the offhand throw and the offhand pick.
    void playerMelee(const Vec3& eye, const Vec3& viewAngles);
    void meleeBlow(Entity& attacker, const Vec3& eye, const Vec3& f, const Vec3& r, const Vec3& u, const std::string& weapon);
    void aiMelee(Entity& a);
    // trigger_damage (triggerdamage.cpp).
    void spawnTriggerDamage(Entity& e);
    void triggerDamageApply(Entity& e, Entity* attacker, int damage, int mod);
    void triggerDamageHit(Entity& e, Entity* attacker, int amount, const std::string& mod);
    void triggerDamageUse(Entity& e); // 0x529450
    void triggerDamageSegment(Entity* attacker, const Vec3& start, const Vec3& end, int damage, int mod, bool grenadeTouchOnly = false);
    void playerThrowGrenade(const std::string& weaponName, const Vec3& eye, const Vec3& viewAngles, const Vec3& playerVelocity,
                            int cookedFuseMs = 0);
    std::string playerOffhandFor(const std::string& offhandClass);
    void playerGrenadeInHand(const Vec3& eye, const std::string& weaponName);
    // Script notify on the player entity (ClientEvents 0x4e75f0: binocular events 0xa8..0xac -> "binocular_enter", "_exit",
    // "_fire", "_release", "_drop" via 0x46d0f0).
    void notifyPlayer(const std::string& name);
    // 0x4dc660: the first registered weapon with weaponType binoculars, nullptr when none is registered (here: loaded).
    const std::map<std::string, std::string>* binocularWeapon();
    bool isAlive(const Entity& e) const;
    bool takesDamage(const Entity& e) const;
    void bulletImpact(Entity& shooter, const std::map<std::string, std::string>* def, const Vec3& start, const Vec3& end,
                      const TraceResult& tr, Entity* hit);
    // The events of a damaged client (finishPlayerDamage; docs/spec/net.md section 13 "Bullet hit events"): the flesh impact
    // for everybody but the victim and the victim's own sound, when the damage's weapon is a bullet weapon.
    void mpClientHitEvents(Entity& victim, const Entity* inflictor, const Entity* attacker, const std::string& weaponName,
                           const Vec3& at, const Vec3& dir);
    void mpPushBulletHit(const MpState::BulletHit& h);
    void mpPushScriptFx(const MpState::ScriptFx& f);
    bool marksOnlyImpact_ = false; // playBulletImpact makes only the marks (a killcam network seed)
    int marksAgeMs_ = 0;
    // The sound and effects of one impact (the table type 0 small, 2 large, 4 shotgun, 6 armor piercing; `soundBase` the alias
    // prefix) and the tracer with its whiz-by, shared by the traced shot and the network client's impact events.
    void playBulletImpact(int type, int surface, const std::string& soundBase, const Vec3& at, const Vec3& normal, const Vec3& reflect,
                          bool killcam);
    void bulletTracer(const Entity& shooter, const Vec3& at, bool killcam);
    int64_t lastBloodMs_ = -100000; // time of the last flesh impact with blood (0xf7e8c0)
    bool canSee(Entity& from, Entity& to);
    void noteAiShot(const Entity& shooter, const Entity* attacker);
    struct Stats { int shots = 0, hits = 0, kills = 0, grenades = 0, grenadeExplosions = 0, bulletImpacts = 0, lookatTouches = 0, bulletPenetrations = 0, playerNoise = 0, actorNoise = 0, actorFoliage = 0, floatingActors = 0, groundHit = 0, groundMiss = 0, grenadeFlee = 0, grenadeCower = 0, grenadeFleeRetry = 0, rockets = 0, followLinks = 0, followReleases = 0, waterSplashes = 0, remoteBulletHits = 0, predictedPlayerHits = 0, fleshImpacts = 0; } stats;
    const PathGraph& paths() const { return paths_; }
    // Debug: the player-inventory calls the scripts made (giveweapon, takeweapon, takeallweapons, setweaponslotweapon), with the call
    // site; iw2game --inventory-check compares them with the inventory carried over a level change.
    struct LoadoutEvent { int64_t ms = 0; std::string call, arg, site; };
    std::vector<LoadoutEvent> loadoutLog;
    void logLoadout(script::CallContext& c, const char* call, const std::string& arg);
    FireMonitor fireMon; // AI fire-rate counters (iw2game --report); sampled only when fireMon.enabled
    void sampleFireMonitor(); // one 50 ms step of the monitor (combat.cpp)

private:
    Entity& spawnEntity(const std::string& classname);
    // force = the exe's third argument of the spawn core 0x532200: stalingradspawn passes 1 (skips the telefrag and the
    // player-sight tests), dospawn passes 0.
    Entity* spawnActor(Entity& spawner, bool force = true, const Value& targetname = Value());
    // Spawn checks (src/game/spawnchecks.cpp): the telefrag test 0x4e8500, the actor-box sight probe 0x532100, the
    // force-spawn eviction 0x4fcaf0 and the player's r.maxs[2] (stance box from pmove).
    bool spawnWouldTelefrag(const Entity& spawner);
    bool sightToActorBox(const Vec3& eye, const Vec3& pos, int pass1, int pass2) const;
    bool freeActorForForceSpawn();
    float playerBoxHeight() const;
    // Script delete (0x4ef570): notify "death", then G_FreeEntity (0x4d7c30).
    void deleteEntityScripted(Entity& e);
    void stopEntitySounds(Entity& e); // the loops the entity owns end when it is freed
    // G_FreeEntity's script part (0x4d7c30 -> 0x4670b0 at 0x4d7ea7): every entity free queues its script object for the VM.
    void freeEntity(Entity& e);
    void releaseFreedEntityState(Entity& e); // drops the animation state of a freed entity (frame end, savegame load)
    void releaseEntityLinks(Entity& e);
    void unlinkEntity(Entity& e);      // 0x4d6720
    void releaseSentient(Entity& e);   // 0x514d50
    void clearActorReferences(Entity& e);
    void releaseCorpseObject(Entity& e); // 0x4670b0 from 0x4fdd31
    static void stripCorpseFields(script::Object& o);
    // 0x1c61048: set by G_InitGame (0x4d99cb: 1, or 2 for a savegame load) and cleared by 0x4da540 once the level is
    // loaded (0x448aab, after the entity spawn, the level script's start and the first G_RunFrame). Here: until the end
    // of runLevelMain() or loadState().
    bool levelInitializing_ = true;
    bool mpRemote_ = false;
    bool mpDedicated_ = false; // no local player: mp_->localClient is -1 (a dedicated server)
    std::map<int, Entity*> remoteModels_; // wire number -> puppet entity (src/game/mpremote.cpp)
    // 0x1c61064: the entity number G_RunFrame's entity pass is running (0x4db022..0x4db0d3), -1 outside it. Here the
    // actor think loop sets it.
    int runEntityNumber_ = -1;
    Entity* entityOf(const Value& v);
    void spawnMapEntities();
    void dropPathNodes(); // 0x515f80 / 0x515d70: path nodes put on the ground at level start
    void dropSpawners();  // 0x5325f0: spawners put on the ground at level start
    bool actorPoolUnlimited_ = false; // debug (--spawn-all): the 32-slot actor pool limit of spawnActor is not applied
    std::map<int, SpawnerStats> spawnerStats_;
    void recordSpawnRefusal(const Entity& spawner, const Value& count, const std::string& reason);
    bool mapStartSpawn_ = false; // spawnActor runs for the map-start placed actors (their drop sees the earlier entities only)
    void setLevelStartDropClips();
    void registerBuiltins();
    void registerMissingStubs();
    void runTriggers();
    bool triggerContact(Entity& e, const Vec3& absmin, const Vec3& absmax);
    void useAnimTree(Entity& e, const std::string& tree);
    void registerAnimBuiltins();
    void thinkActor(Entity& e);
    void updatePlayerMoved();
    void debugActorCounts();
    // G_RunFrame stage 8 (0x4db048): G_RunEntity (0x4da7e0) of one entity, once per frame (+0x130), its link parent
    // (+0x1c8) first; runEntityPass runs every entity in number order.
    void runEntity(Entity& e);
    void runEntityPass();
    std::vector<int> entityRunFrame_; // by entity number: the frame number of the last G_RunEntity (+0x130)
    int64_t frameNumber_ = 0;         // level.framenum (0x1c60530)
    void moveActor(Entity& e, float dt);

    // Combat (src/game/combat.cpp)
    struct BoneXform {
        Vec3 position;
        assets::Quat rotation;
    };
    const assets::XModelParts* skeleton(const std::string& model);
    // misc_model entities of the map as static collision (FUN_004152b0), set on the collision world; docs/spec/collision.md.
    void loadStaticModels();
    std::unordered_map<std::string, BoneXform> entityBones(Entity& e);
    // The entity's models (body, then attachments) posed in entity space, with their hit boxes.
    std::vector<HitBoxModel> entityModels(Entity& e);
    // G_LocationalTrace (FUN_0044bf00 with locational set): world and entity clips, actors by hit boxes when a
    // priority map is given; `location` gets the hit location (0 when none).
    TraceResult locationalTrace(const Vec3& start, const Vec3& end, uint32_t mask, const Entity* pass, const uint8_t* priority,
                                int& location);
    Vec3 eyePosition(Entity& e);
    // How far a client's lean moved its head (j_head) and chest (j_spine4) from where the upright body has them, in world axes (zero
    // without a lean); cached for the level time.
    void leanShifts(Entity& e, Vec3& head, Vec3& chest);
    void damage(Entity& target, Entity* attacker, int amount, const Vec3& dir, const Vec3& point, const std::string& mod,
                const std::string& location = "none", int dflags = 0, Entity* inflictor = nullptr);
    // attacker: the entity credited with the damage (nullptr = the world). inflictor: the entity that did it (a grenade, a
    // rocket; nullptr = the attacker itself); the damage's weapon is the inflictor's, else the attacker's (damageWeapon).
    std::string damageWeapon(const Entity* inflictor, const Entity* attacker) const;
    bool playerLastShot_ = false;
    bool suppressFireSound_ = false; // the later pellets of a spread weapon's shot (one fire event per shot)
    void playWeaponFireSound(Entity& shooter, const std::map<std::string, std::string>& def, const Vec3& start, bool lastShot,
                             const std::string& weaponName = std::string());
    // damageScale / ignore: the multiplayer pass-through of a rifle bullet (docs/spec/mp-pmove.md, "Bullets") continues with half
    // the damage, skipping the client it went through.
    // One weapon shot of a client (players, bots, network clients): bullet, spread (pellets) or projectile, along the
    // axes of `forward` with the spread angle; `weaponName` empty = the shooter's $weapon. Returns the projectile kick.
    Vec3 fireWeaponShot(Entity& shooter, const std::string& weaponName, const Vec3& origin, const Vec3& forward, bool lastShot,
                        float spreadDeg);
    Entity* fireBullet(Entity& shooter, const Vec3& start, const Vec3& end, int damageAmount, Entity* attacker,
                      const std::string& weaponName = std::string(), int depth = 0, float damageScale = 1.0f,
                      const Entity* passEntity = nullptr);
    // Multiplayer OnSameTeam (docs/spec/mp-pmove.md): two clients with the same sessionteam other than "none".
    bool mpSameTeam(const Entity& a, const Entity& b) const;
    int weaponDamage(const std::string& weaponName);
    // Accuracy graph of a weapon for the target kind (weapon fields aiVsPlayerAccuracyGraph / aiVsAiAccuracyGraph); null without one.
    const AccuracyGraph* accuracyGraph(const std::string& weaponName, bool targetClient);
    std::map<std::string, std::optional<AccuracyGraph>> accuracyGraphs_;
    void updatePerception(Entity& e);
    // Perception helpers (src/game/perception.cpp)
    bool isSentient(const Entity& e) const;
    Vec3 sightEye(Entity& e, Vec3* forward);
    bool sightTest(Entity& from, const Vec3& eye, const Vec3& forward, const Vec3& target, float fovCos, float maxDistSq);
    bool sightCheck(Entity& actor, Entity& target);
    bool seesWithin(Entity& actor, Entity& target, int64_t withinMs); // 0x54ce10
    int threatOf(Entity& actor, Entity& target);
    bool actorOwnsTurret(const Entity& actor);
    float threatAccuracy(Entity& who, float dist);
    void selectEnemy(Entity& actor);
    void setEnemy(Entity& actor, Entity* enemy, bool notify);
    void updateLastEnemySightPos(Entity& actor); // 0x4fe830
    int nearestNodeWithin(const Vec3& p, float radius) const;
    void registerCombatBuiltins();
    void registerSoundBuiltins();
    void registerShellShockBuiltins();
    int precacheShellShock(const std::string& name); // 1-based index of the (possibly new) slot, 0 when the 15 slots are full
    void addShellShock(const std::string& name);     // appends a precached shell shock (name + record from shock/<name>.shock)
    void registerHudBuiltins();
    void registerInventoryBuiltins();
    void registerMoverBuiltins();
    // animscripted (src/game/animscripted.cpp).
    void registerScriptedAnimBuiltins();
    void registerPlayerLinkBuiltins();
    void updatePlayerLink();
    bool linkParentFrame(const Link& l, Vec3& origin, Axis& axis);
    void startScriptedAnim(Entity& e, const Vec3& origin, const Vec3& angles, int anim, int root, const std::string& notify,
                           bool deathplant);
    void updateScriptedAnim(Entity& e);
    void updateScriptedPose(Entity& e, bool slide);
    void stopScriptedAnim(Entity& e);
    int scriptedThink(Entity& e);
    void registerCampaignBuiltins();
    void objectiveMessage(int state, const std::string& text);
    std::array<Objective, 16> objectives_{};
    std::vector<ClientCommand> clientCommands_;
    bool noclip_ = false, ufo_ = false; // client+0x8628 / +0x862c
    // The cheat flags are the player entity's flags (+0x128 & 1 / 2 / 4), kept only on its script object ($godmode / $demigod /
    // $notarget), which a saved game restores; a separate copy went stale after a load (docs/spec/controls.md "Cheat flags").
    bool playerFlag(const char* key) const;
    bool cheatToggleFlag(const char* key, const char* on, const char* off);
    bool cheatToggle(bool& flag, const char* on, const char* off);
    std::vector<std::string> shockNames_;                 // precacheshellshock names (index - 1)
    std::vector<std::shared_ptr<const ShockRecord>> shockRecords_; // parallel to shockNames_
    ShellShockState shellShock_;
    int64_t lastObjectiveMessageMs_ = -1000;
    LevelChange levelChange_;
    std::string cinematic_; // pending cinematic name (video/<name>.roq)
    bool moviePending_ = false; // 0x1c60fe4: set by missionsuccess (0x4f4066) and cinematic (0x4f4220), consumed when the change is due
    std::optional<CarriedPlayer> carriedPlayer_;
    int exitMs_ = 0;        // level change / cinematic exit time (0x1c60fec)
    // Death screen (docs/spec/campaign.md "Death screen"): 0x4e8e10 and its timers.
    void openDeathScreen();
    void runDeathScreen();
    int64_t realNowMs() const { return realMs_ >= 0 ? realMs_ : timeMs_; }
    int64_t realMs_ = -1;
    int64_t playerRespawnMs_ = -1;   // client +0x866c: level time + 1700 when the player died (0x527e85)
    bool reloading_ = false;         // g_reloading
    int64_t loadGameAtRealMs_ = -1;  // 0x1c60f58: when loadgame_continue runs
    void runMover(Entity& e);
    void pruneMovers();
    void followLink(Entity& child);
    Entity* entityByNumber(int number);
    std::map<int, MoverState> movers_;
    std::map<int, Link> links_;
    std::map<int, Inventory> inventories_;
    bool autoPickup_ = true;          // setautopickup (client +0x86ac == 0)
    void touchItems();                // G_TouchTriggers for weapon items (0x4e7320 -> Touch_Item 0x521a90)
    bool touchWeaponItem(Entity& item); // Pickup_Weapon (0x521170) by touch; true when the item was used up
    bool pickUpOwnedWeapon(Entity& item, const std::string& weapon, bool byUse); // the owned-weapon branch of Pickup_Weapon (0x521656); true when the item was used up
    int weaponRoom(Inventory& inv, const std::string& weapon); // 0x4dcc00
    int hudStock(Inventory& inv, const std::string& weapon); // 0x4dcd60 (HUD stock incl. the shared-ammo-cap group sum)
    void trimSharedAmmo(Inventory& inv, const std::string& weapon); // 0x520f3d..0x520ff5 (sharedAmmoCap over-fill)
    uint32_t meleeSeed_ = 0x89abcdef; // rand() state (0x5a56f4) for the melee damage spread
    std::string weaponField(const std::string& weaponName, const char* key);
    int weaponInt(const std::string& weaponName, const char* key);
    void fillClip(Inventory& inv, const std::string& weapon);
    void addAmmo(Inventory& inv, const std::string& weapon, int amount, bool fillClipToo);
    bool giveWeapon(Inventory& inv, const std::string& weapon);
    void takeWeapon(Inventory& inv, const std::string& weapon);
    std::vector<ObjectPtr> hudElems_;
    int soundStamp() const;
    struct MpTalk { int64_t startMs = 0, endMs = 0; };
    std::unordered_map<int, MpTalk> mpTalk_; // the running voice line by entity number; not saved, not sent
    // OpenIW2 choice (docs/spec/sound.md "A death cuts the speaker's voice"): the voice-channel sounds each entity speaks, by
    // entity number (handle, end time); a death stops them and the MP talking face. Not saved, not sent.
    struct SpeakerVoice { int handle = 0; int64_t endMs = 0; };
    std::unordered_map<int, std::vector<SpeakerVoice>> speakerVoices_;
    void noteSpeakerVoice(int entity, const std::string& alias, int handle, float seconds);
public:
    // The entity died: its running voice lines stop and (MP) its mouth closes.
    void stopSpeakerVoices(int entity);
    // Debug / tests: how many voice lines of the entity are still noted as sounding.
    size_t debugSpeakerVoices(int entity) const {
        const auto it = speakerVoices_.find(entity);
        return it == speakerVoices_.end() ? 0 : it->second.size();
    }
private:
    // Starts a sound; `seconds` receives its length (0 when nothing started).
    int startSound(const std::string& alias, const Vec3* origin, int owner = -1, float* seconds = nullptr);
    static constexpr int kWorldSoundOwner = 0x7fe; // owner of the grenade / rocket bounce and explosion event sounds (0x4bb2ec, 0x4bb370, 0x4bb47c)
    // The sound end notify of playsound / playsoundasmaster (docs/spec/sound.md "Battle chatter notify"): one request per entity
    // (ent+0x1b8 notify, +0x1ba alias, +0x1bc flag, +0x1c0 start, +0x1c4 length).
    struct SoundNotify {
        int64_t atMs = 0;     // start + length
        ObjectPtr obj;
        std::string name;     // the notify
        std::string alias;
        int64_t startMs = 0;
        bool interruptible = false; // the third argument
    };
    std::vector<SoundNotify> pendingNotifies_; // at most one per entity
    void requestSoundNotify(const ObjectPtr& obj, const std::string& notify, const std::string& alias, bool interruptible, float seconds);
    struct ActorTouch { script::ObjectPtr trigger, toucher; };
    std::vector<ActorTouch> actorTouches_;  // the touch records (0x1c610b4), saved by 0x4e3d11 and restored by 0x4e528c
    std::vector<Entity*> actorTriggers_;    // this frame's triggers an actor can touch
    int64_t actorTriggersFrame_ = -1;

    int nearestNode(const std::array<float, 3>& p) const;

    // Script menus (src/game/menus.cpp)
    void registerMenuBuiltins();
    std::vector<std::string> menus_;
    std::map<std::string, std::vector<std::string>> precached_;
    std::string fogConfig_, ambientConfig_;
    bool controlsFrozen_ = false;
    // Vehicles (src/game/vehicles.cpp)
    void registerVehicleBuiltins();
    // Turrets (src/game/turrets.cpp)
    void registerTurretBuiltins();
    void initTurret(Entity& e, const std::string& weaponInfo);
    void initMapTurrets();
    TurretState& turretOf(const Value& self);
    // Turret think (src/game/turretthink.cpp)
    void restoreDefaultDropPitch(Entity& t); // 0x51cf10
    // Actor turret state (src/game/actorturret.cpp)
    void releaseTurret(Entity& turret);
    const TurretState* nodeTurret(const PathNode& n); // the turret set by setturretnode (node +0x58), or null
    bool actorInGoal(Entity& e, float extra);
    bool goalVolumeHolds(Entity& e, const Vec3& p);
    bool workGoalVolumeHolds(Entity& e, const Vec3& p); // the working goal volume (+0x75c)
    bool inScriptGoal(Entity& e, const Vec3& p);         // 0x4fef50's test of the script goal block (+0x764)
    bool turretStateStart(Entity& e);
    int turretStateThink(Entity& e);
    int turretPoseStep(Entity& e, Entity& turret); // 0x549ba0
    bool turretObstruction(Entity& e, Entity& turret); // 0x54a8bc..0x54ab4d
    void turretStateFinish(Entity& e);
    // Actor state machine (src/game/actorstate.cpp)
    void aiRequest(Entity& e, int type, int state);
    void aiSetState(Entity& e, int state);
    bool aiPushState(Entity& e, int state);
    void actorDelayedDeath(Entity& e);
    void aiPopState(Entity& e);
    void aiKillState(Entity& e, int state);
    void aiApplyRequests(Entity& e);
    void aiResumeBelow(Entity& e);
    bool aiStart(Entity& e, int state);
    void aiFinish(Entity& e, int state);
    void aiSuspend(Entity& e, int state);
    bool aiResume(Entity& e, int state);
    int aiThink(Entity& e, int state);
    void actorThink(Entity& e);
    void actorPerceive(Entity& e);
    void actorPain(Entity& e, Entity* attacker);
    void actorPainNode(Entity& e, Entity* attacker, bool nodeRelease);
    void actorMoveNoise(Entity& e);
    void actorFoliageSound(Entity& e); // 0x548650
    void blockFacingNodes(Entity& e);
    void actorDie(Entity& e, Entity* attacker);
    void actorBecomeCorpse(Entity& e);
    int corpseCountDvar() const;       // ai_corpseCount, clamped to its range 0..64 (0x4d8889)
    int takeCorpseSlot();              // 0x4fd0d0: picks the slot and frees the corpse in it
    void trimCorpses();                // 0x4d9710
    void restoreCorpses(const std::array<int, kCorpseSlots>* saved); // the table after a load (0x4e524b)
    CorpseSlots corpses_;
    void setActorAnimScript(Entity& e, const std::string& name, int movemode, int animMode);
    static void actorFaceDefault(ActorAi& ai); // 0x5063f0
    void killActorAnimScript(Entity& e);
    bool actorAnimScriptDone(Entity& e);
    int exposedThink(Entity& e);
    void exposedSubstate(Entity& e);
    void exposedCombat(Entity& e);
    void stopNearGoalEdge(Entity& e);
    void exposedNoncombat(Entity& e);
    void actorFacing(Entity& e); // 0x505d80 + 0x504ca0 (goal facing)
    void setFacing(Entity& e, bool override, float pitch, float yaw);  // 0x504950
    void setFacingDir(Entity& e, bool override, const Vec3& dir);      // 0x5055d0
    void faceMotion(Entity& e, bool override);                         // 0x505630
    bool mayFaceEnemyMoving(const Entity& e, const Vec3& dir) const;   // 0x545580
    // The rest of the move frame (actorfacing.cpp; the selector above is actorFacing).
    void setLookAngles(Entity& e, float pitch, float yaw);            // 0x5049a0
    void initActorFacing(Entity& e);                                  // spawn 0x4fc7c9..0x4fc806
    void faceBlockToAngles(Entity& e, bool look);                     // 0x53e237 / 0x54b1f3: base block from the entity angles
    void turnActorByDelta(Entity& e, float yawDelta);                 // 0x504aa0
    void actorLookTurn(Entity& e);                                    // 0x504be0
    bool nodesSeeEachOther(int a, int b) const;                       // 0x517e40
    int enemyPositionNode(Entity& e, Entity& target, const SentientInfo* rec); // 0x5432f0 / 0x547330
    bool faceThreat(Entity& e, bool override);                        // 0x505790
    void actorMoveFrame(Entity& e);                                   // 0x504450 / 0x504160
    // Prediction built-ins (src/game/actorpredict.cpp): the state beginprediction saves and endprediction puts back.
    struct PredictionSave {
        ActorAi ai;
        Vec3 origin{}, angles{}, velocity{};
        Value desiredAngle; // +0x124 (saved to the record at +0x13c by 0x53fa92, put back by 0x53fcc4)
        AnimState::Snapshot anim;
        bool hasAnim = false;
    };
    int predictionDepth_ = 0;                      // 0x1c6104c
    std::map<int, PredictionSave> predictionSaves_; // by entity number (the exe: scratch snapshot 0x1c7edac / 0x1c7edb0)
    void registerPredictionBuiltins();
    void postSetAnimUpdate(Entity& e); // 0x478220 after a setanim / animscripted start
    void updateActorPath(Entity& e);
    bool actorHasPath(const Entity& e) const;
    void clearActorPath(Entity& e);
    void followActorPath(Entity& e, bool run, bool wide = false);
    int stepActorPath(Entity& e, bool wide, bool run);
    bool followShrink(Entity& e, int bumped);   // 0x500d80
    void updateFollowed(Entity& e);
    void retargetFollowed(Entity& e, Entity& player); // 0x4fec50
    void scanFollowed(Entity& e);                      // 0x504630
    void standOrFollow(Entity& e, const std::string& script); // 0x504630 + 0x53ae40 / 0x53ade0            // 0x4fedc0
    void linkBumpedActor(Entity& e, int hit);  // +0x318 bookkeeping only
    bool pathMover(Entity& e, ActorSlide& pm, const SlideTraceFn& fn, const Vec3& before); // 0x500de0
    void stuckRecovery(Entity& e, ActorSlide& pm, const Vec3& before, const SlideTraceFn& fn); // 0x501f59: the no-path physics after a failed move block
    bool yieldFollowed(Entity& e, ActorSlide& pm, const SlideTraceFn& fn, const Vec3& before); // 0x501620
    bool followClear(Entity& e, const Vec3& newPos); // 0x501380
    bool nearClaimedNode(const Entity& a) const; // 0x504610
    Vec3 pathEnd(const Entity& e) const { return e.path.pts[0].pos; }
    void combatScript(Entity& e);
    std::string stopScript(Entity& e);
    bool enemyEyeTraceOk(Entity& e);
    bool muzzlePosition(Entity& e, Vec3& out);                                // 0x500b40
    bool muzzleTraceOk(Entity& e, const Vec3& muzzle, const Vec3& target);  // 0x54cf40
    bool seesEnemyRecently(Entity& e, int64_t withinMs);
    int painThink(Entity& e);
    int deathThink(Entity& e);
    int customThink(Entity& e);
    int negotiationThink(Entity& e);               // 0x54b760
    void replanFromSentient(Entity& e);            // 0x5037e0
    void moveActorKind(Entity& e, int kind, const Vec3& delta, float dt); // actor physics for the anim modes 4-6 (kinds 2-4)
    bool negotiationTrigger(Entity& e, const Vec3& o, bool grounded); // the state 9 branch of 0x503ec0
    void registerActorStateBuiltins();
    // Cover nodes and claiming (src/game/actorcover.cpp)
    bool nodeUsable(Entity& e, int node);
    void linkOverlappingNodes();                    // 0x52d990 (lazily, once)
    void claimNode(Entity& e, int node, bool takeOver = false);  // takeOver: 0x519050 (evicts a claiming owner without the 0x40 flag test)
    void releaseNode(Entity& e);
    void releaseNodeTimed(Entity& e); // 0x519200: the owner keeps the node (and its links) for 5 s
    void playerNodeClaim();           // 0x4e7910, every player frame
    void giveUpClaimedNode(Entity& e);
    void blockNodeForTeam(int node, Entity& e);
    // Friendly chains (src/game/friendlychain.cpp)
    void buildFriendlyChains();
    void setFriendlyChain(Entity& sentient, int node);
    void touchFriendlyChain(Entity& trigger, Entity& other);
    void followFriendlyChain(Entity& e);
    void updateWorkingGoal(Entity& e);                                  // 0x505f70
    bool startPathToEnemy(Entity& e);                                   // 0x503100
    bool mayMoveToPoint(Entity& e, const Vec3& point);                  // 0x53dce0
    bool actorGoal(Entity& e, Vec3& pos, float& radius, float& height); // the goal the movement code reads
    bool coverScriptAt(Entity& e, int node, bool checkEnemy, std::string& script);
    bool nodeFacesEnemy(Entity& e, int node);
    bool claimedNodeGood(Entity& e, int node);
    float coverScore(Entity& e, int node);
    std::vector<int> findCoverNodes(Entity& e, int better, int ignore, int prefer, size_t max);
    int sentientNode(Entity& e);          // 0x515040 (cached)
    int sentientNodePlanes(Entity& e, const std::vector<PathPlane>& planes); // 0x5150d0 (uncached, with planes)
    bool keepClaimedNode(Entity& e);
    bool atClaimedNode(Entity& e);
    bool inActorGoal(Entity& e, const Vec3& p);
    void updateClaimedNode(Entity& e);
    void updateClaimedNodeCore(Entity& e); // 0x4fe740
    bool nearClaimedNodeOf(const Entity& a, const Vec3& pos) const; // 0x502660
    bool pathToPoint(Entity& e, const Vec3& target, bool allowTraversal = true); // 0x503650 (third argument)
    bool pathToSentient(Entity& e, const Vec3& target);
    // AI events (src/game/actorevents.cpp): 0x535770 / 0x535860 / dispatch 0x535d70
    void actorLearns(Entity& target, Entity& about); // 0x500c50
    bool actorKnowsRecently(const Entity& target, const Entity& about, int64_t ms) const; // 0x54ddc0
    void aiEventDispatch(Entity& source, Entity& target, int type); // 0x535d70
public:
    // G_ClientEvents (0x4e75f0), the AI part: the player's pmove events since the last call (ring of 4) tell the enemy
    // actors around: run steps and landings (events 1..0x17, 0x46..0x73) as AI event 2 (radius 512), walk steps
    // (0x18..0x2e) as event 3 (radius 256), prone steps (0x2f..0x45) nothing; none while crouched (pm_flags 2).
    void playerPmEvents(int eventSeq, const int (&events)[4], bool crouched);
private:
    int playerEventSeq_ = 0;
    // Receivers of an AI event by team: the mask in EAX of 0x535770 / 0x535860, bit n = team number n (0 none, 1 axis, 2 allies,
    // 3 neutral). 0 makes the broadcast gate the source (a sentient of axis or allies) and use 1 << its enemy team.
public:
    static int aiTeamNumber(const Entity& e);
    static uint32_t aiEnemyMask(const Entity& e) { return 1u << kAiEnemyTeam[aiTeamNumber(e)]; } // table {0, 2, 1, 0, 0}
    static uint32_t aiOwnMask(const Entity& e) { return 1u << aiTeamNumber(e); }
private:
    static constexpr int kAiEnemyTeam[5] = {0, 2, 1, 0, 0};
    void painBroadcast(Entity& e); // 0x54d300
    void aiEventPoint(Entity& source, int type, const Vec3& pos, float radius2, uint32_t teamMask); // 0x535770
    void aiEventLine(Entity& source, int type, const Vec3& a, const Vec3& b, float radius2,
                     uint32_t teamMask); // 0x535860 + 0x535f20
    // Path planner (src/game/actorpath.cpp)
    void addDangerPlane(Entity& e, const Entity& source, const Vec3& a, const Vec3& b); // 0x54b3b0 (slot 0x54b370)
    void expireDangerPlanes(Entity& e);  // 0x54b4d0 (from the actor think 0x4ff030)
public:
    bool isSuppressed(const Entity& e) const; // 0x53e6a0 (issuppressed)
    static constexpr int64_t kCanSeeDefaultMs = 250; // cansee without a time argument: record age 250 ms (0x53da00)
private:
    void removeDangerPlanesFrom(int sourceNumber); // 0x54b5a0 (sentient release 0x4fe170)
    std::vector<PathPlane> dangerPlanesOf(const Entity& e) const; // 0x54b670
    bool hasFreeDangerPlane(const Entity& e) const; // 0x54b610
    bool nodeBeyondPlanes(int node, const std::vector<PathPlane>& planes) const; // 0x542710
    std::vector<std::pair<int, float>> nodesInRange(const Vec3& center, float radius, float height, size_t max,
                                                    uint32_t typeMask) const;
    int queryNode(const Vec3& pos, float radius, bool lowered, uint32_t typeMask, const std::vector<PathPlane>& planes,
                  int* first);
    bool searchNodes(int team, int start, int goal, const Vec3& goalPos, const std::vector<PathPlane>& planes,
                     std::vector<int>& chain, float capSq = -1.0f, const std::function<bool(const Vec3&)>* nodeOk = nullptr);
    bool pathToPointNear(Entity& e, const Vec3& target, float capSq);
    // 0x541da0: useGoalPos is its fifth argument (the goal point is added when it differs from the goal node), allowTraversal its
    // sixth (path flag 0x10; a negotiation pair on the chain refuses the whole path when it is false). Returns false on refusal.
    bool buildActorPath(Entity& e, const std::vector<int>& chain, const Vec3& goalPos, bool useGoalPos = true, bool allowTraversal = true);
    void dropPathGoalPoints(ActorPath& p, int n);
    void pathClearBudget(ActorPath& p, const Vec3& o);
    void pathLookReset(Entity& e, const Vec3& o, bool correct);
    void pathLookNew(Entity& e, const Vec3& o);
    void pathBackUp(ActorPath& p, const Vec3& o);
    void pathAdvance(ActorPath& p, const Vec3& o);
    void pathCorrectBudget(ActorPath& p, const Vec3& o);
    void pathLookAhead(Entity& e, const Vec3& o, bool shrink);
    void pathLookPoint(Entity& e, const Vec3& o, const Vec3& pt, bool shrink, float segLen, int index, float area);
    void pathFarDir(ActorPath& p, const Vec3& o);
    void updatePathLook(Entity& e, const Vec3& o, bool shrink, bool correct);
    bool replanActorPath(Entity& e, const Vec3& o);
    // Path following (src/game/actorfollow.cpp)
    bool aiReach(const Vec3& start, const Vec3& target, int passEnt, uint32_t mask, Vec3& out, float step);
    bool aiReachPast(Vec3 start, const Vec3& target, const std::vector<int>& ents, int passEnt, uint32_t mask,
                     Vec3& out);
    bool pathLookClear(const ActorPath& p, const Vec3& o, const Vec3& target);
    void resolveBlocker(Entity& a);
    bool holdsPosition(Entity& e);
    bool pathDetour(Entity& e, const Vec3& o, const Vec3& a, const Vec3& b, int k, const std::vector<int>& ents,
                    uint32_t mask, bool split);
    bool pathToNodeDirect(Entity& e, int node, bool withPlanes = false); // 0x503890 (param 3: the plane variant)
    bool linkBlocked(size_t node, size_t link, int team) const;
    // Grenades (src/game/grenades.cpp, src/game/actorgrenade.cpp)
    float gravity();
    float weaponFloat(const std::string& weaponName, const char* key);
    Vec3 grenadeAngles(const GrenadeState& g, int64_t atMs) const;
    Vec3 grenadePosition(const GrenadeState& g, int64_t atMs) const;
    Vec3 grenadeVelocity(const GrenadeState& g, int64_t atMs) const;
    Entity& spawnGrenade(Entity& thrower, const std::string& weaponName, const Vec3& start, const Vec3& velocity, int fuseMs);
    bool bounceGrenade(Entity& e, const TraceResult& tr, int64_t hitMs);
    int nextRand() { meleeSeed_ = meleeSeed_ * 0x343fd + 0x269ec3; return int(meleeSeed_ >> 0x11 & 0x7fff); } // rand() (0x5a56f4)
    void radiusDamage(const Vec3& origin, Entity* attacker, float inner, float outer, float radius, Entity* ignore,
                      const std::string& mod, Entity* inflictor = nullptr);
    bool canDamage(Entity& t, const Vec3& from, float radius, const Vec3* at = nullptr);
    // The linked absolute box (ent+0xc4 / +0xd0) of a brush-model entity (ent+0xa1: a "*N" model, or a vehicle or its corpse with a
    // collmap brush, set by 0x447780): origin + brush bounds, a rotated brush widened as SV_LinkEntity 0x44b2d0 does. False otherwise.
    bool brushAbsBounds(Entity& t, Vec3& absmin, Vec3& absmax);
    void mpRadiusDamage(const Vec3& origin, Entity* attacker, float inner, float outer, float radius, Entity* ignore,
                        const std::string& mod, Entity* inflictor);
    Vec3 mpRadiusCentre(Entity& t);
    float mpRadiusVisibility(Entity& t, const Vec3& from);
    bool ignorePlayerRadiusDamage_ = false; // setplayerignoreradiusdamage (0x1c61058)
    bool sparePlayerRadiusDamage_ = false;  // in effect during radiusdamage (0x1c61054)
    void explodeGrenade(Entity& e);
    void grenadeExplosionEffects(const std::string& weapon, const Vec3& at, const Vec3& dir, int surface);
    // Impact effects (cgame 0x4b9090): impact type (0 bullet_small_normal … 9 grenade_explode, 10 rocket_explode)
    // × surface type (0 default … 22 asphalt) → effect file, "" for none.
    const std::string& impactEffect(int type, int surface);
    bool effectHasDecal(const std::string& path);
    std::map<std::string, bool> effectHasDecal_;
    TraceResult missileTrace(const Vec3& from, const Vec3& to, uint32_t clip, int pass, const Vec3& trDelta); // 0x526d6b..0x526df7
    std::vector<std::array<std::string, 23>> impactEffects_;
    std::vector<std::array<std::string, 23>> globalImpactEffects_; // the table of fx/ alone, before a map overrides it
    void forgetGrenade(Entity& g);
    void runGrenade(Entity& e);
    Entity& spawnRocket(Entity& parent, const std::string& weaponName, const Vec3& start, const Vec3& dir);
    void missileExplosionEvent(const std::string& weaponName, const Vec3& at, const Vec3& dir, int surface, bool noMarks = false);
    void rocketImpact(Entity& e, const TraceResult& tr);
    void runRocket(Entity& e);
    void pruneMissiles(); // drops removed grenades / rockets from their lists after the entity pass
    void destabilizeRocket(Entity& e); // 0x526960
    // Weapon items (classname weapon_*): LaunchItem (0x521f70 → 0x521e00) gives a dropped item a gravity
    // trajectory; G_RunItem (0x523040) moves it and stops it where it lands; FinishSpawningItem (0x5225e0) drops a
    // map-placed one to the floor. `launchItem` starts the fall of a dropped item from its dropper.
    void launchItem(Entity& item, const Entity& dropper);
    void runItem(Entity& e);
    // 0x4e82b0, the think of an info_player_start 100 ms after its spawn: drops the point to the floor (docs/spec/entities.md).
    void dropPlayerStart(Entity& e);
    void scriptSpawnItem(Entity& item); // G_SpawnItem 0x522c70, runtime branch
    void predictGrenadeLanding(Entity& e);
    bool solveThrow(Entity& actor, const std::string& method, const Vec3& start, const Vec3& aim, Vec3& vel);
    bool throwArcClear(Entity& actor, const Vec3& start, const Vec3& vel, const Vec3& target);
    bool throwSolution(Entity& actor, const Vec3& from, const Vec3& armOffset, const std::string& method, const Vec3& target,
                       bool anyway, Vec3& start, Vec3& vel);
    Vec3 bounceAim(Entity& actor, const std::string& weapon, const Vec3& start, const Vec3& target); // 0x51ebe0
    float randomRange(float lo, float hi);                       // flrand 0x4d8480 on the rand() state 0x5a56f4
    float grenadeHintArc() const;                                // ai_debugGrenadeHintArc (0x1c13f58)
    bool grenadeHintLobThrow(Entity& actor, const Vec3& start, const Vec3& target, Vec3& vel);  // 0x51f050
    bool grenadeHintFromLanding(Entity& actor, const Vec3& landing, Vec3& vel);                // 0x51f320
    std::vector<Vec3> grenadeHints_;  // info_grenade_hint origins in spawn order (0x1c8f180, count 0x1c6103c), max 512
    void releaseHeldGrenade(Entity& actor);
    void registerGrenadeBuiltins();
    float grenadeDangerRadius(Entity& g);
    bool safeFromGrenade(Entity& e, Entity& g, const Vec3& pos);
    void setActorGrenade(Entity& e, Entity* g);
    void grenadePing(Entity& g);
public:
    // The missile AI fields (GrenadeState) of a grenade or a rocket, else null.
    static GrenadeState* missileAi(Entity& e) { return e.grenade ? e.grenade.get() : e.rocket ? &e.rocket->ai : nullptr; }
private:
    void rocketAiSync(Entity& e); // copies a rocket's weapon, parent, think time and trajectory into its AI fields
    bool grenadeStateStart(Entity& e);
    void grenadeStateFinish(Entity& e);
    void grenadeReact(Entity& e, bool keepPath);
    bool pathNearPoint(Entity& e, const Vec3& p, float r2);
    bool grenadePathLeadsAway(Entity& e, Entity& ge);
    int grenadeCoverNode(Entity& e, float r);
    bool pathAwayFrom(Entity& e, const Vec3& p, float dist, bool usePlanes = false);
    bool grenadeAcquire(Entity& e);
    bool grenadeGiveUp(Entity& e, bool skipAcquire);
    void grenadeHitCharacter(Entity& grenade, Entity* hit);
    int grenadeAcquireThink(Entity& e);
    int grenadeThrowBackThink(Entity& e);
    void grenadeCower(Entity& e);
    int grenadeStateThink(Entity& e);
    // Bad places (src/game/badplace.cpp)
    bool insideBadPlace(const BadPlace& b, const Vec3& p) const;
    bool inBadPlace(const Vec3& p) const;
    void markBadPlaceLinks(const BadPlace& b, int delta);
    void removeBadPlace(size_t i);
    void addBadPlace(const std::string& name, int durationMs, uint32_t teamMask, BadPlace data);
    void recheckBadPlaceActors();
    void runBadPlaces();
    bool badPlaceFlee(Entity& e);
    bool fleePathToNode(Entity& e, int node, bool withPlanes = false);
    int badPlaceThink(Entity& e);
    void registerBadPlaceBuiltins();
    void connectEntityPaths(Entity& e);
    void disconnectEntityPaths(Entity& e);
    bool pathToNode(Entity& e, int node);
    bool pathToGoal(Entity& e);
    bool pathToSideGoal(Entity& e, float side); // 0x502a5b..0x502c58 (actorpath.cpp)
    bool stopForEnemy(Entity& e, bool fighting, int node, bool hadPath);           // 0x503200
    bool enemyNearPathAhead(Entity& e, const Vec3& ep, const Vec3& look, bool hadPath); // 0x502e80
    bool claimedNodeSeesEnemyNode(Entity& e, Entity& enemy);                        // 0x502fc0
    bool aiMoveCheck(Entity& e, const Vec3& target, float step, Vec3& out);
    void registerCoverBuiltins();
    void registerProneBuiltins(); // src/game/proneworld.cpp
    void proneEnter(Entity& e, int ms);      // 0x514b30
    void proneExit(Entity& e, int ms);       // 0x514c40
    void proneRefit(Entity& e, bool fit);    // 0x5022b0
    void actorProneFrame(Entity& e);         // the prone part of the actor think 0x4ff030
    void proneCorpseStart(Entity& e, bool conversion); // 0x548980 (death start) / 0x4fdba0 (corpse) blend start
    void corpseProneFit(Entity& e, bool smooth);       // 0x4fd9e0
    void syncEntityClips(); // src/game/entityclips.cpp
    void thinkTurret(Entity& t);
    void turretFireSound(Entity& t, bool playerOwner);
    void setTurretLoop(Entity& t, const std::string& loop); // the turret's loop sound: started, changed or stopped
    void shootTurret(Entity& t, bool bullet = true); // bullet false: the fire event's effects alone (a network client)
    bool turretTag(Entity& t, const char* tag, Vec3& pos);
    bool turretAnglesTo(Entity& t, const Vec3& point, Vec3& angles);
    bool turretAimSentient(Entity& t, Entity& target, Vec3& point, Vec3& angles);
    bool turretTargetValid(Entity& t, Entity& target, float* distSq);
    bool turretEngageSentient(Entity& t, Entity& target, bool fire = true, int convergenceMs = -1);
    bool turretEngagePoint(Entity& t, Entity* target, const Vec3& point, bool fire = true);
    void turretHoldDrop(Entity& t);
    bool turretLevel(Entity& t);
    bool turretAimAndTurn(Entity& t, Entity& target, bool fire, int convergenceMs);
    bool turretAimEntityAndTurn(Entity& t, Entity& target, bool fire);
    void gunnerForgetIgnores(Entity& gunner);
    bool turretGunnerThink(Entity& t, Entity& gunner);
    bool turretManualThink(Entity& t, Entity* gunner);
    void turretUpdateState(Entity& t, bool aiming, const Vec3& point, const Vec3& angles);
    void turretIdle(Entity& t);
    bool turretTurn(Entity& t, bool tracking);
    void turretSetState(Entity& t, int state);
    void linkVehicleNodes();
    void thinkVehicle(Entity& e);
    VehicleState& vehicleState(const script::Value& self);
    int vehicleNodeIndex(const script::Value& v) const;
    const VehicleInfo* vehicleInfo(const std::string& type);
    void updateVehicleTurret(Entity& e);
    Vec3 vehicleTagPosition(Entity& e, const char* tag, bool& found, Vec3* turnedForward = nullptr, std::array<Vec3, 3>* tagAxis = nullptr);
    // The origin the exe leaves the driver at each ClientEndFrame (0x4d6ec0): eye = tag_player + tag up * 60 (view height in a
    // vehicle), origin = eye - (0, 0, 60). Falls back to the plain tag position when the tag is missing.
    Vec3 vehicleSeatOrigin(Entity& vehicle, bool& found);
    void linkPlayerToVehicle(Entity& vehicle, Entity& player);
    void unlinkPlayerFromVehicle(Entity& vehicle, Entity& player);
    void vehicleFirstThink(Entity& e, const Vec3& prevAngles);
    void alignVehicleToGround(Entity& e, Vec3& origin, Vec3& angles, float baseZ, const Vec3& prevAngles, bool settle);
    void vehiclePathMove(Entity& e, const Vec3& prevOrigin, const Vec3& prevAngles);
    void vehicleFreeMove(Entity& e, const Vec3& prevOrigin, const Vec3& prevAngles);
    void vehiclePlayerAim(Entity& e);
    void useVehicle(Entity& vehicle, Entity& user);
    bool vehicleUseBounds(Entity& e, Vec3& mins, Vec3& maxs);
    void runPlayerUse();
    // Player use of entities (src/game/playeruse.cpp).
    struct UseCandidate { Entity* e; float score; };
    std::vector<UseCandidate> scanUsables(const Vec3& eye, const Vec3& forward);
    Vec3 playerEye();
    void findPlayerUseEntity();
    std::string pickupHintText(const std::string& w);
    void pickUpWeaponItem(Entity& item);
    void usePlayerEntity(Entity& e);
    bool turretUsableByPlayer(Entity& t);
    bool turretUsableBy(Entity& t, const Vec3& userOrigin, int grenadeFuseMs, bool onGround);
    void playerUseTurret(Entity& t);
    void thinkPlayerTurret();
    void setPlayerViewClamp(const Entity& t);
    void rebindPlayerTurret(); // savegame load: ps+0x568 from the turret that holds the player
    void releasePlayerTurret(Entity& t);
    int playerViewLocked_ = 0;           // ps+0x564 while on a turret: 1 idle, 2 fired this think
    int playerUseState_ = 0;             // player entity +0x112: 1 on a turret, 2 getting off
    Entity* playerTurret_ = nullptr;     // ps+0x568
    uint32_t playerEFlags_ = 0;          // ps eFlags 0x100 / 0x200 (both: on a standing turret)
    float viewClampBase_[2] = {0, 0}, viewClampRange_[2] = {0, 0}; // ps+0xe8 / +0xec, +0xf0 / +0xf4
    int playerUseEntity_ = -1;           // ps+0x580: what the use key would use now
    bool playerDeadWeaponless_ = false;  // player_die cleared the entity's weapon (ent+2 = 0)
    DamageFeedback damageFeedback_;
    int remoteDamageEvent_ = -1; // the last damageEvent of the network client's snapshots
    bool damageFeedbackReset_ = false;
    int respawnResets_ = 0;
    int64_t hitMarkerMs_ = -1, hitMarkerKillMs_ = -1;
    std::vector<Earthquake> earthquakes_;
    std::optional<Vec3> sunlight_;          // setsunlight override (config string 9); empty after resetsunlight
    uint32_t crosshairFlags_ = 0;
    std::string crosshairName_, crosshairWeaponLine_;
    void updateCrosshairTarget();
    int damageBlood_ = 0;                // client +0x8658
    Vec3 damageFrom_{};                  // +0x865c
    bool damageFromWorld_ = false;       // +0x8668
    void damageFeedback();
    std::optional<float> playerDeadYaw_; // ps+0x10c from LookAtKiller
    HintStringTable hintStrings_;       // sethintstring configstrings 0x4cd..0x4ec (0x4f0da0)
    PlayerUseHint playerUseHint_;       // ps+0x578 / +0x57c
    PlayerUseHint remoteUseHint_;       // network client: the server's hint (mpSetRemoteUseHint)
    std::string remoteWeapon_;          // network client: the snapshot's ps weapon (lower case)
    bool remoteHintPickupPrompt_ = false; // that hint is a weapon item without a hint string: the pickup prompt is chosen per tick
    std::optional<TurretRelease> turretRelease_;
    TurretShot lastTurretShot_;
    Entity* remoteFollowTurret_ = nullptr;
    struct TurretDrawAnim { // the client's animation tree of one gun (turretDrawPose)
        std::string weapon;
        std::unique_ptr<AnimTree> tree;
        std::unique_ptr<AnimState> state;
        int64_t lastMs = 0;
    };
    std::unordered_map<int, TurretDrawAnim> turretDrawAnims_; // by entity number
    // Whether a shot of this turret is one of the shown player state's own turret (the flash's own flag, 0x4b7892).
    bool turretShownAsOwn(const Entity& t, const Entity* user) const;
    // Getting off a turret sets the user's view (0x51b3d0 -> 0x4e8940 with the entity's angles): level, the yaw it had.
    void turretReleaseView(float yaw);
    std::optional<Vec3> playerTeleport_, playerViewAngles_, playerSpawn_;
    std::optional<LinkView> playerLinkView_;
    bool playerNoInterp_ = false;
    std::vector<int> remoteResets_; // takeMpRemoteResets
    struct PlayerLink {
        int parent = -1;
        std::string tag;
        float fraction = 0.0f; // client +0x8694
        bool absolute = false; // client +0x8698
        bool haveRef = false;  // client +0x8680
        assets::Quat ref;      // client +0x8684 (kept unconjugated here)
    };
    std::optional<PlayerLink> playerLink_;
    PlayerCommand playerCmd_;
    uint32_t heldButtons_ = 0; // client +0x8634: the buttons (incl. rawButtons) of the latest command
    uint32_t edgeButtons_ = 0; // client +0x8640: bits that went down in a command since the last frame end
public:
    // Script-visible button state: the latest command's buttons | the bits that went down since the last frame end (client +0x8634 |
    // +0x8640), also while the controls are frozen.
    uint32_t scriptButtons() const { return heldButtons_ | edgeButtons_; }
private:
    uint32_t playerOldButtons_ = 0;
    uint32_t prevCmdButtons_ = 0; // buttons of the command before the latest (controls-frozen bits excluded)
    uint32_t useEdge_ = 0;        // command buttons that went down since the last server frame: a tap shorter than a frame still counts
    uint32_t pmFlags_ = 0;
    std::vector<VehicleNode> vnodes_;
    std::map<std::string, std::unique_ptr<VehicleInfo>> vehicleInfos_;
    std::unordered_map<const script::Object*, int> vnodeIndex_;

    const fs::Vfs& vfs_;
    std::map<std::string, char> keyTypes_; // radiant/*.txt map key types
    std::string mapName_;
    std::shared_ptr<MpState> mp_; // set in multiplayer mode (src/game/mpgame.cpp)
    std::shared_ptr<BotSystem> bots_; // multiplayer bots (src/game/mpbots.cpp)
    std::vector<std::pair<Vec3, int64_t>> smokeClouds_; // smoke grenades that went off: place and world time (server side, no effects needed)
    void registerBotBuiltins();
    void registerBotGoalBuiltins(); // src/game/mpbotgoals.cpp
    BotObjective mpBotObjective(const MpBot& b, Entity& self);
    std::string mpBotPickWeapon(const MpBot& b, const std::string& menu);
    Vec3 mpEntityCenter(const Entity& e) const;
    void registerKillcamBuiltins(); // setarchive, archivetime / psoffsettime storage (src/game/mpkillcam.cpp)
    void mpKillcamEndFrame();
    void mpKillcamReplayEvents();
    void mpKillcamTurretLoops(const ArchivedFrame* f);
public:
    void mpFillArchivedClient(size_t i, ArchivedClient& ac); // the record of client i for the archive or a live follow (src/game/mpkillcam.cpp)
    int64_t mpKillcamFrame() const; // the archived frame the local client's killcam shows, -1 when not in a killcam
    bool mpLocalInKillcam() const;
    bool mpKillcamSwapped() const { return killcamSwapped_; } // the archived frame is swapped in (mpKillcamApply)
    void mpArchiveEvent(ArchivedEvent ev); // a client event of the running server frame (archived with it)
    // A missile explosion of the server: logged for the network clients and archived for the killcam (not while the
    // killcam replays one). mpLiveEffectsHidden: the local client is in the killcam, live explosions are not shown.
    void mpLogExplosion(bool rocket, const std::string& weapon, const Vec3& at, const Vec3& dir, int surface);
    bool mpKillcamShellShock(ShellShockState& out) const; // the followed client's archived shock (false: no killcam)
    bool mpLiveEffectsHidden() const { return mp_ && !killcamReplay_ && mpLocalInKillcam(); }
private:
    float mpDeadYaw(const Entity& target, const Entity* inflictor, const Entity* attacker) const;
    struct KillcamSaved {
        Entity* e = nullptr;
        Value origin, angles, model, hidden, sessionstate;
        bool removed = false; // a freed entity drawn from the archive (its removed flag, restored)
        std::vector<Attachment> attachments;
        std::unique_ptr<AnimState> anim;
        std::unique_ptr<AnimState> prevAnim; // the entity's animation in the frame before the shown one (nullptr: none)
        bool swappedAnim = false;
        bool turretSwapped = false; // a turret's aim of the archived frame is in (the live pitch and yaw saved here)
        float turretPitch = 0, turretYaw = 0;
        bool turretFiring = false;
        std::string weaponModel;
        int client = -1;
        float leanf = 0.0f; // the entity's lean and stance (Entity::leanf), replaced by the archived frame's
        int leanStance = 0;
    };
    std::vector<KillcamSaved> killcamSaved_;
    struct AntilagSaved {
        Entity* e;
        Value origin;
        float lean;
        int stance;
    };
    std::vector<AntilagSaved> antilagSaved_; // rewound client entities, their live origins and leans
    void antilagRelink();
    bool killcamSwapped_ = false;
    std::map<int, std::pair<std::string, int>> killcamLoops_; // turret entity number -> the replayed fire loop (alias, sound handle)
    // The voices a killcam's replay started (script sounds, shots, explosions of the replayed frames): stopped when it ends.
    // Every sound start inside a KillcamVoiceScope is noted (startSound, notedPlay): the replay's own entry points. A network client
    // notes only while its killcam shows (the killcam-start marker came, the end marker not yet).
    std::vector<int> killcamVoices_;
    int killcamScope_ = 0;
    struct KillcamVoiceScope {
        World& w;
        explicit KillcamVoiceScope(World& x) : w(x) { ++w.killcamScope_; }
        ~KillcamVoiceScope() { --w.killcamScope_; }
    };
    bool killcamNoting() const { return killcamScope_ > 0 && (!mpRemote_ || fxRemoteDelayMs_ >= 0); }
    int notedPlay(const std::string& alias, const Vec3* origin, float* duration, int owner) {
        const int h = playSound(alias, origin, duration, owner);
        if (h > 0 && killcamNoting()) killcamVoices_.push_back(h);
        return h;
    }
    void killcamStopVoices();
    bool killcamReplay_ = false; // the killcam replays an archived explosion (not logged or archived again)
    // The effects of the killcam (docs/spec/mp-hud.md "Effects in the killcam"; src/game/killcamfx.cpp): at its start and end the
    // running effects are replaced by those of the archive as they stood then.
    bool fxReset_ = false, fxQuiet_ = false; // fxQuiet_: an effect seeded from the past plays no sound
    void mpKillcamFxResync(bool entering, int64_t beforeMs, int64_t refTimeMs);
    void mpPastExplosion(bool rocket, const std::string& weapon, const Vec3& at, const Vec3& dir, int surface, int ageMs, bool marks);
    int64_t fxEntryLiveMs_ = 0;       // the live time the killcam was entered at: what happened after it was never played live
    struct RemoteLoop { std::string path; Vec3 at{}; int delayMs = 0; int64_t nextMs = 0; bool seen = false; };
    std::map<int, RemoteLoop> remoteLoopFx_;
    int64_t fxRemoteDelayMs_ = -1;    // a network client's killcam: how far back it is shown (-1 none)
    bool fxRemoteExiting_ = false;    // ... and the client's seed after the killcam
public:
    // The time the killcam shows (the front end hides the marks made after it, MarkSystem::syncKillcam), -1 outside it.
    int64_t mpKillcamShownMs(int64_t nowMs) const;
private:
    void registerChatBuiltins(); // sayAll / sayTeam / pingPlayer (src/game/mpchat.cpp)
    void mpBotsFrame();
    bool mpNavStart();
    void mpNavFinish();
    void mpBotFrame(MpBot& b); // one bot's controller step (src/game/mpbots.cpp)
    bool mpBotUnwedge(MpBot& b, Entity& e, const std::array<float, 2>& moveDir);
    void mpBotMeasureStall(MpBot& b, bool wantsWalk, float step, const std::array<float, 2>& dir);
    bool mpBotGiveWay(MpBot& b, Entity& self, std::array<float, 2>& moveDir); // out of a team mate's way (src/game/mpbots.cpp)
    void mpBotMeasure(MpBot& b, Entity& self, bool fighting);
    void mpBotRefreshItems(); // src/game/mpbotitems.cpp
    BotItemWant mpBotItemWant(Entity& self, const std::string& weapon);
    bool mpBotItemDetour(MpBot& b, Entity& self, const Vec3& eye, bool busy, bool unarmed, BotObjective& obj);
    bool mpBotItemUse(MpBot& b, Entity& self, std::string& weaponName);
    void mpBotIgnoreItems(MpBot& b, const Vec3& at, int ms);
    void mpBotDetourStuck(MpBot& b); // a detour the bot makes no way to: given up
    bool mpBotCoverDetour(MpBot& b, Entity& self, bool enemyVisible, float enemyDist, bool emptyClip, bool reloading, BotObjective& obj);
    void mpBotCommand(MpBot& b);
    const BotWeaponInfo& mpBotWeaponInfo(const std::string& weapon); // src/game/mpbotaim.cpp
    Entity* mpBotSense(MpBot& b, Entity& self, const Vec3& eye, const std::string& weaponName); // src/game/mpbotsense.cpp
    BotView mpBotView(const MpBot& b, const std::string& weaponName, float& fov43);
    void mpBotAlert(MpBot& b, int entity, const Vec3& believed, int delayMs, BotCue kind);
    bool mpBotFleeGrenade(MpBot& b, std::array<float, 2>& moveDir);
    void mpBotBuildTurrets(); // src/game/mpbotturret.cpp
    bool mpBotTurretDetour(MpBot& b, Entity& self, const Vec3& eye, bool engage, bool unarmed, BotObjective& obj);
    void mpBotTurretFrame(MpBot& b, Entity& self, Entity* enemy, const Vec3& eye);
    void mpBotTurretDamaged(MpBot& b, const Vec3& from);
    void mpBotTurnView(MpBot& b, float wantYaw, float wantPitch, bool tracking);
    void mpBotAimAt(MpBot& b, Entity& enemy, const Vec3& eye, float& wantYaw, float& wantPitch, const BotAimNoiseIn& noiseIn);
    void mpBotAimNoise(MpBot& b, const BotAimNoiseIn& noiseIn, float scale);
    void mpBotFireShot(MpBot& b, Entity& self, const Vec3& eye, const std::string& weapon, bool lastShot);
    void mpBotKickStep(MpBot& b, const std::string& weapon, bool hasWeapon);
    // Combat helpers (src/game/mpbotcombat.cpp)
    void mpBotOnDamage(Entity& target, Entity* attacker, const std::string& mod, bool died);
    bool mpBotGrenade(MpBot& b, Entity& self, const Vec3& eye, bool smoke, const Vec3& target);
    std::string mpBotGrenadeWeapon(Entity& self, bool smoke);
    void mpBotThrowPending(MpBot& b, Entity& self, const Vec3& eye, int cookedFuseMs);
    // Battle chatter (docs/spec/mp-bots.md "Battle chatter", src/game/mpbotchatter.cpp)
    void mpBotChatterFrame();
    void mpBotChatterRequest(MpBot& b, BotLine line, int delayMs, int lifeMs, int sector = -1, bool fromGame = true);
    int mpBotChatterTeam(const MpBot& b) const;
    void mpBotChatterGrenade(MpBot& b, const Entity& grenade, int reactMs);
    void mpBotChatterReload(MpBot& b);
    void mpBotChatterSpotted(MpBot& b, const Entity& enemy, const Vec3& at);
    void mpBotChatterDeath(Entity& victim, Entity* attacker);
    void mpBotChatterReset();
    void mpBotChatterEmit(const Entity& speaker, const std::string& alias);
    void registerMpBuiltins();
    std::vector<std::string> mpDuplicateBuiltins_;
    void registerMpGametypeBuiltins(); // src/game/mpgametypes.cpp
    void mpClientTriggers();
    void mpClientDamageFeedback();
    void mpClientUseSearch(size_t client); // the use search of a non-local client (src/game/mpgametypes.cpp)
    void registerMpDropBuiltins();                      // src/game/mpdrop.cpp
    void mpClientItems(Entity& client, int pressedOn); // weapon item touch / use of a non-local client
    void setTurretViewClamp(const TurretState& ts, const Vec3& base); // playeruse.cpp
    bool mpClientTurret(size_t client, bool usePressed);   // turret use / think of a non-local client (mpturret.cpp); true: the press was taken
    void mpClientTurretRelease(size_t client);             // gets a non-local client off its turret (disconnect)
    size_t mpDroppedSlot();
    float mpDropCvar(const std::string& name, float def) const;
    std::vector<ObjectPtr> mpDropped_;                  // the dropped-weapon slots (0x864e0d8)
    bool remotePickup_ = false;                         // mpClientItems: no pickup sound at the listener
    void mpFastRestart();
    int mpConnectSlot(int slot, const std::string& name, const script::Value& pers);
    int mpClientOf(const Entity& e) const;
    void mpFrame();
    void mpHudFrame();
    void mpVoteFrame();                 // the vote count of this frame (src/game/mpvoteworld.cpp)
    void mpVoteApply(const struct VoteOut& out);
    void registerMpVoteBuiltins();
    void registerMpHudBuiltins();
    void registerSpectateBuiltins(); // allowSpectateTeam (src/game/mpspectate.cpp)
    void mpSpectateFrame();
    void mpStopFollowersOf(int target);
    bool mpFollowTargetValid(int client, int target) const;
    uint32_t mpClientButtons(int client) const;
    // Third-person players (src/game/mpplayers.cpp, docs/spec/mp-players.md).
    void mpPlayersFrame();
    const PlayerAnimScript* mpAnimScript();
    PaContext mpAnimContext(int client);
    void mpAnimWeapon(PaContext& ctx, const std::string& weapon);
    // Plays one command of an item on the entity's multiplayer tree; returns its duration in ms.
    int mpPlayCommand(Entity& e, const PaItem& item, bool restart, bool forced = false);
    int mpPlayPaCommand(Entity& e, const PaCommand& cmd, bool restart, bool forced = false);
    void mpTurretPose(Entity& e, Entity& turret, int top);
    bool turretTagWeapon(Entity& t, std::array<float, 3>& pos, float& yaw);
public:
    // Where a client on a turret is put (server: on the ground; else the drawn place) and faces, from its posed turret
    // animation node `top` (docs/spec/mp-players.md "The gunner's place"); false when nothing is posed.
    bool mpTurretPlace(Entity& e, Entity& turret, int top, bool server, float viewHeight, Vec3& origin, Vec3& angles);
    // The posed turret node of a client (its legs' turret animation while it is on a turret), 0 when none.
    int mpTurretPoseNode(int client) const;
private:
    // The death event: chooses the body's death animation; its duration in ms, -1 when none (lnxded 0x80d96ee).
    int mpDeathAnim(Entity& e);
    // The move-type node of a climb or mantle move type for the recorded view state `v` of a client (0 for any other).
    int mpServerOnlyLegsNode(int client, const MpViewState& v);
public:
    // The move speed of a multiplayer tree node's animation (docs/spec/mp-players.md "Animation numbers on the wire"):
    // its delta translation from start to end over its length in seconds; 0 for a blend node or an animation without one.
    float mpAnimMoveSpeed(int node);
    // The map turret a client uses (docs/spec/mp-players.md "On a turret"): the server's turret use, or for a network
    // client's puppet the turret its entity state names; nullptr when none.
    Entity* mpTurretOf(int client);
    // Whether a client entity is drawn in third person (a multiplayer client other than the local one, playing).
    bool mpPlayerDrawn(const Entity& e) const;
    // What a client's entity state carries in legsAnim (docs/spec/mp-players.md "Ladder and mantle move types", "Jumps and
    // landings"): the multiplayer tree node of the climb or mantle animation the server plays on its legs, or of a jump or
    // landing animation with the toggle bit 0x200 from its event until a move type is chosen again; 0 otherwise.
    // With `archived` the climb or mantle node of that recorded view state (no jump: the killcam sends
    // ArchivedClient::legsWire).
    int mpLegsAnimWire(int client, const MpViewState* archived = nullptr);
    // Debug / tests: the bullet's locational trace (default priority map) from `start` to `end` ignoring `pass`; the entity
    // hit (-1 for none) and the hit location name.
    std::pair<int, std::string> debugBulletLocation(const Vec3& start, const Vec3& end, const Entity* pass);
    // The weapon world model a drawn client holds at tag_weapon_right ("" none).
    std::string mpPlayerWeaponModel(const Entity& e) const;
    // The pose of a playing client's body with its lean on it (src/game/playerlean.cpp); other entities and an upright body get the
    // pose back unchanged.
    assets::XPose leanedPose(const Entity& e, const assets::XModelParts& parts, const assets::XPose& pose) const;
    // The animation input of a client, filled by whoever moves it (bots, the network server); nullptr if out of range.
    MpPlayerInput* mpPlayerInput(int client);
private:
    void mpPlayerDamage(Entity& target, Entity* inflictor, Entity* attacker, int amount, int dflags, const std::string& mod,
                        const std::string& weapon, const Vec3& point, const Vec3& dir, const std::string& location);
    void mpPlayerDie(Entity& target, Entity* inflictor, Entity* attacker, int amount, const std::string& mod, const std::string& weapon,
                     const Vec3& dir, const std::string& location);
    std::shared_ptr<const ScriptNames> scriptNames_;
    std::vector<uint8_t> bspData_;
    std::unique_ptr<assets::D3dBsp> bsp_;
    AnimLibrary animLib_;
    uint64_t instanceId_ = 0; // see instanceId()
    script::VM vm_;
    std::vector<std::unique_ptr<Entity>> entities_;
    std::unordered_map<const script::Object*, Entity*> byObject_;
    std::vector<PathNode> nodes_;
    bool nodeLinksDone_ = false;
    // The node kd-tree (built once by 0x52de40): `nodeTreeOrder_` is the node array as the build permutes it, the tree
    // nodes are {axis (-1 = leaf), split, left, right} or, for a leaf, {-1, -, count, first}.
    struct NodeTreeEnt { int axis; float split; int a, b; };
    mutable std::vector<int> nodeTreeOrder_;
    mutable std::vector<NodeTreeEnt> nodeTree_;
    mutable size_t nodeTreeFor_ = ~size_t(0);
    int buildNodeTree(int first, int count) const;
    FriendlyChains chains_;
    std::vector<ObjectPtr> vehicleNodes_;
    Entity* player_ = nullptr;
    Vec3 playerLastPos_{};                    // sentient +0x10: the player's origin at the last frame (0x4e8194)
    bool playerMoved_ = false;                // client byte +0x86b6: the player moved 0.1 units or more (xy) since the last frame (0x4e81e5)
    int64_t timeMs_ = 0;
    float fogSightSq_ = 3.4028235e38f;    // 0x1c61038: ((far - near) * 0.828 + near)² of linear fog, else FLT_MAX (0x4e96e0)
    float cullDist_ = 0;                  // setculldist (configstring 8): renderer far-plane distance, docs/spec/render-hints.md
    std::string northYaw_ = "0";
    bool drawCompassFriendlies_ = true; // level init (VA 0x4d9c83 in the patch 1.3 SP executable) sets the flag to 1; the builtin only toggles it
    CompassPings compassPings_;
    // The compass slots' quick-message ping times by client (0x4db175..0x4db189: re-armed by compassFriendlies).
    mutable std::map<int, int64_t> compassChatPingEnd_;
    int crosshairTarget_ = -1; // ps+0x8678 as an entity number (updateCrosshairTarget)
    std::vector<FxSightBlocker> fxSightBlockers_;
    int nextEntityNumber_ = 0;
    int32_t nextFx_ = 0;
    std::vector<std::string> fxNames_;   // loadfx index → effect path
    struct LoopedFx { int id; float delayS; Vec3 origin; int64_t nextMs; };
    std::vector<LoopedFx> loopedFx_;
    std::map<std::string, int> missing_;
    std::set<std::string> stubbed_;
    std::vector<std::pair<Vec3, Vec3>> submodels_;
    std::unique_ptr<CollisionWorld> collision_;
    std::map<std::string, std::optional<assets::XModelParts>> skeletons_;
    std::map<std::string, std::vector<assets::XBoneBox>> boneBoxes_; // xmodel bone hit boxes, filled by skeleton()
    std::map<std::string, std::pair<Vec3, Vec3>> modelBounds_;
    std::map<std::string, std::vector<assets::XCollSurf>> collSurfs_; // xmodel collision surfaces, filled by skeleton()
    ObjectPtr worldEntityObj_; // the world entity (g_entities[2046] = 0x1c13b08), the attacker of damage without one
    uint32_t entityContents(const Entity& e) const;          // gentity +0xc0 (setcontents 0x4efd70; spawn values 0x4fc74f / 0x4e90e2 / 0x533440 / 0x533480 / 0x5334d0)
    static bool isScriptMover(const Entity& e);              // eType 5 (0x5332b0): script_model, script_brushmodel, script_origin
    void vehicleTouchDamage(Entity& vehicle, Entity& other); // 0x512d40 (src/game/vehicles.cpp)
    float hitLocationMultiplier(const Entity* attacker, const std::string& location, const Entity* inflictor = nullptr); // 0x528100 (combat.cpp)
    std::vector<float> locDmgTable_;
    bool locDmgTableLoaded_ = false;
    Value attackerValue(Entity* attacker); // 0x5280b8 / 0x5280c9: a null attacker becomes the world entity (combat.cpp)
    std::map<std::string, std::string> collmapByModel_; // vehicle model → collmap brush model (src/game/entityclips.cpp)        // xmodel mins / maxs, filled by skeleton()
    std::mt19937 rng_{12345};
    std::shared_ptr<std::mt19937> scriptRng_; // randomint / randomfloat (registerCoreBuiltins)
    int perceptionTick_ = 0;
    PathGraph paths_;
    struct NodeSearch { int id = 0; int next = -1, prev = -1; int parent = -1; float g = 0, h = 0; bool queued = false; };
    Vec3 playerPrev_{};                                       // player origin last frame (its velocity)
    bool havePlayerPrev_ = false;
    std::vector<NodeSearch> search_;                          // per-node A* state (+0x5c … +0x70)
    int searchId_ = 0;                                        // 0x1c61044
    std::vector<std::vector<std::array<uint8_t, 4>>> linkBlock_; // per link and team: bad places blocking it (+8)
    std::vector<std::vector<uint8_t>> linkOff_;                  // per link: disconnectpaths count (link +6; disabled links leave the enabled range, 0x519560)
    std::map<int, std::vector<std::pair<int, int>>> pathRecs_;   // per entity number: links it disabled (records 0x1c8da40)
    std::array<BadPlace, 32> badPlaces_{};
    std::vector<Entity*> grenades_;
    std::vector<Entity*> rockets_;
    // save queue (src/game/savestate.cpp)
    struct PendingSave { std::string name, description, image; int type = 0, flags = 0, saveId = 0; };
    std::vector<PendingSave> pendingSaves_;  // 0x825538, at most 3
    bool autosaveThisFrame_ = false;         // 0x8259e0
    int saveCounter_ = 0;                    // 0x1b15ac4
    bool saveRecentlyLoaded_ = false;        // 0x1b15ac0
    bool saveFailed_ = false;
    bool commitRequested_ = false;           // 0x1b15ac1
    std::optional<std::pair<int, SaveFile>> uncommitted_; // savegamenocommit result waiting for commitsave
    std::vector<SaveFile> saveFiles_;
    void registerSaveBuiltins();
    void processSaves();
    std::map<std::string, std::optional<std::map<std::string, std::string>>> weapons_;
};

// Text of one iprintln / iprintlnbold argument (src/game/campaign.cpp): a player entity gives its name + "^7".
std::string messageArgText(const script::Value& v);

} // namespace iw2::game
