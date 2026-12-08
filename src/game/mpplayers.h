// Third-person multiplayer players (docs/spec/mp-players.md): the per-client input the animation driver reads and the
// driver's state. Whoever moves a client (the bot controller, later the network server) fills MpPlayerInput every frame
// it moves the client; World::mpPlayersFrame (src/game/mpplayers.cpp) turns it into animations.
#pragma once

#include "game/playeranimscript.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>

namespace iw2::game {

class AnimLibrary;
class AnimTree;
class AnimState;

// Whether a puppet walks instead of running (docs/spec/mp-players.md "Aiming and the walk of a puppet"): the aim flag of its
// entity state outside prone, or a lean.
inline bool mpRemoteSlow(bool aiming, int viewHeight, float lean) { return (aiming && viewHeight > 11) || lean != 0; }

struct MpPlayerInput {
    bool valid = false;   // filled this life (else the driver derives the movement from the entity velocity)
    PaMovement move;      // stance, speed, command moves, slow flag
    bool ads = false;     // aiming down the sights
    int onGround = -1;    // a network client's movement: 1 on the ground, 0 in the air, -1 unknown (isOnGround)
    // A puppet of a network client's world: the entity's legsAnim, the animation the server plays on the legs that the
    // client cannot derive (a climb, a mantle, a jump, a landing: multiplayer tree node | toggle bit 0x200, 0 none;
    // docs/spec/mp-players.md "Ladder and mantle move types").
    int serverLegsNode = 0;
    // The legs event of the movement (PlayerState::animEvent, docs/spec/mp-players.md "Jumps and landings"): 3 jump,
    // 4 jumpbk, 5 land (0 none) and whether it is forced, kept until the driver plays it; animEventSeq the movement's
    // event count last taken (World::mpSetViewState).
    // A puppet of a network client's world on a map turret (docs/spec/mp-players.md "On a turret"): the turret's position
    // in the map's entity list (0 none) and the attack held, from the entity state.
    int remoteTurretMapIndex = 0;
    bool remoteFiring = false;
    int legsEvent = 0;
    bool legsEventForced = false;
    int animEventSeq = 0;
    // One-frame events, cleared by the driver after it plays them.
    bool fired = false;
    bool reloaded = false;
    // The offhand grenade (docs/spec/mp-players.md "Grenade throws"): `offhand` from the prepare event (0xa5) to the throw, the
    // weapon the conditions read meanwhile; `thrown` the grenade of a throw event (0xa6) of this frame.
    std::string offhand, thrown;
    bool shocked = false; // the shellshock method on a living client (the script event "shellshock", 0x81163c2..0x81163fc)
};

// The offhand events in a client's animation input: the prepare event holds the grenade, the throw event throws it.
inline void mpNoteOffhandEvent(MpPlayerInput& in, int event, const std::string& weapon) {
    if (event == 0xa5) in.offhand = weapon;
    else if (event == 0xa6) in.thrown = weapon.empty() ? in.offhand : weapon, in.offhand.clear();
}

struct MpPlayerAnim {
    const PaItem* legsItem = nullptr; // the move-type item playing on the legs
    std::string moveType;
    int legsNode = 0;                 // the multiplayer tree node playing on the legs (0 none)
    int torsoNode = 0;
    bool legsTurretAnim = false;      // the legs command carries `turretanim` (posed from the turret, MP 0x4dbe60)                // the multiplayer tree node of the last torso command (0 none)
    // A jump or landing animation on the legs since its event, until a move type is chosen again (sent in legsAnim with
    // the toggle bit legsToggle, docs/spec/mp-players.md "Jumps and landings"); 0 none.
    int eventLegsNode = 0;
    int legsToggle = 0;
    // A puppet: the server's legs animation it plays as it is (legsAnim with the toggle bit), 0 none.
    int serverLegsPlayed = 0;
    // The rate rule's last sample (docs/spec/mp-players.md "Animation rate from the movement").
    bool rateSampled = false;
    int64_t rateSampleMs = 0;
    std::array<float, 3> rateSampleOrigin{};
    int64_t legsHeldUntilMs = 0;      // an event's "both" / "legs" command holds the legs until then
    int64_t torsoHeldUntilMs = 0;     // a torso command holds the torso until then
    bool torsoActive = false;
    // Blend times (docs/spec/mp-players.md "Blend times"): the stance groups of the legs' animation, the end of the stance
    // change it started, and the blend time the legs' animation was taken with (ms).
    unsigned legsStance = 0;
    int64_t stanceBlendUntilMs = 0;
    int legsBlendMs = 0;
    // The grenade throw animation the last throw event started: its end, the end of its swing (the first three fifths, which
    // the bots wait for, docs/spec/mp-bots.md "After a throw") and whether the legs play it (a "both" throw).
    int64_t throwUntilMs = 0;
    int64_t throwSwingUntilMs = 0;
    bool throwOnLegs = false;
    std::string weaponModel;          // world model drawn at tag_weapon_right ("" none)
    std::string deathAnim;            // chosen at the death, played by the body
    // The script conditions the footsteps step stored for this client (lnxded: movetype, condition 3, written at 0x80d958f
    // only when an item of that move type matched; strafing by the same step). The death event matches against these, not
    // against a move type recomputed after the fatal hit (docs/spec/mp-players.md "Events"). Empty: none stored yet.
    std::string condMoveType;
    std::string condStrafing;
};

// The blend time in ms of an animation the legs or the torso take (docs/spec/mp-players.md "Blend times", MP 0x4f9850):
// `lerpMs` the animation's own `blendtime` (-1 none); `hasNew` false when the part ends with no animation (the torso's
// end, base 200); the floors 120 / 250 / 170 by the new and the old animation's move speed when the animation has no blend
// time of its own, and the time left of a stance change.
int paBlendMs(int lerpMs, bool hasNew, bool newMoves, bool oldMoves, int stanceLeftMs);
// The weights of the tree's `torso` and `legs` nodes (docs/spec/mp-players.md "The animation tree"): a torso animation
// playing puts `torso` at 1 and `legs` at 0.01, so the upper body follows the torso animation over any legs animation;
// none puts `torso` at 0 (its subtree cleared) and `legs` at 1.
void paTorsoWeights(AnimState& anim, bool torsoPlays, float blendS);
// Ends the torso's animation (its hold ran out): the torso falls back to the legs' animation over the blend time of a
// part that ends.
void paEndTorso(AnimState& anim, AnimLibrary& lib, MpPlayerAnim& st, int64_t nowMs);
// Plays one command of the player animation script on `anim` (a "multiplayer" tree state): each part on its node with its
// blend time (paBlendMs; the command's blendMs when a caller set one), a "both" part ending the torso, a torso part holding
// it for the command's duration (or the animation's length) and taking the upper body (paTorsoWeights). `st` (null when
// the caller keeps no state) records the nodes and holds; `nowMs` is the caller's clock.
// The torso's hold (docs/spec/mp-players.md "Events"): while it has more than 49 ms left and the call is not `forced`, a
// torso part is not played and a "both" part leaves the torso's animation alone. `restart` is an event's command: the
// animation starts again, and a "both" part that ends the torso holds it for the duration.
// Returns the command's duration in ms. Shared by World::mpPlayPaCommand and the player shadow body (playershadowbody.h).
int playPaCommand(AnimState& anim, AnimLibrary& lib, MpPlayerAnim* st, const PaCommand& cmd, bool restart, int64_t nowMs, bool forced = false);
// What a hold lasts beyond the command's duration (docs/spec/mp-players.md "Events": the timers are set to the duration plus
// 50 ms, and a part is free again with 49 ms or less left).
constexpr int kPaHoldPadMs = 50;
// Whether the move type's step waits with an item: all its parts are torso parts and the torso's hold has more than 49 ms
// left (the step tries again on every frame).
bool paTorsoWaits(const PaItem& item, const MpPlayerAnim& st, int64_t nowMs);
// Whether an event's item may play now: an unforced one is refused while the legs or the torso it plays on are held for more
// than 49 ms (docs/spec/mp-players.md "Events").
bool paEventAllowed(const PaItem& item, const MpPlayerAnim& st, int64_t nowMs, bool forced);

// Shared multiplayer animation data (loaded on first use).
// The move speed of an animation tree node (units per second): its delta translation from start to end over its length; 0 for
// a blend node or an animation without one (docs/spec/mp-players.md "Animation rate from the movement").
float animNodeMoveSpeed(AnimLibrary& lib, const AnimTree* tree, int node);

struct MpAnimData {
    bool loaded = false;
    std::unique_ptr<PlayerAnimScript> script; // nullptr when mp/playeranim.script is missing or bad
    uint32_t seed = 0x2545f491u;             // random choice among an item's commands
    std::map<int, float> moveSpeed;          // tree node -> move speed (units per second, 0 none), on first use
};

} // namespace iw2::game
