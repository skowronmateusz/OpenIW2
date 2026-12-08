// The multiplayer player animation script (mp/playeranim.script) and the move type of a client
// (docs/spec/mp-players.md). Implemented from the spec.
#pragma once

#include <array>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace iw2::game {

enum class PaBody { Legs, Torso, Both };

// The stance groups of an animation (docs/spec/mp-players.md "Blend times"): a crouched or a prone move type's block plays
// it on the legs.
constexpr unsigned kPaStanceCrouch = 1u, kPaStanceProne = 2u;

struct PaPart {
    PaBody body = PaBody::Both;
    std::string anim; // lower case
    // Of the animation, the same in every part that names it (filled at the end of the parse): its `blendtime` in ms (the
    // last one in the file for it; -1 none) and its stance groups.
    int blendMs = -1;
    unsigned stance = 0;
};

// One command line: its body parts and modifiers (-1 when absent).
struct PaCommand {
    std::vector<PaPart> parts;
    int durationMs = -1;
    int blendMs = -1; // not from the file: a caller's blend time for the whole command (-1: the rule of paBlendMs)
    bool turretAnim = false;
    std::string sound;
};

struct PaCondition {
    std::string type;                // lower case
    std::vector<std::string> values; // lower case; empty for a flag
};

struct PaItem {
    std::vector<PaCondition> conds; // empty: default
    std::vector<PaCommand> commands;
    int line = 0;
};

// The client's values for the conditions.
struct PaContext {
    std::string playerAnimType = "none";
    std::string weaponClass;
    std::string moveType = "idle";
    std::string weaponPosition = "hip"; // hip / ads
    std::string strafing = "not";       // not / left / right
    bool mounted = false;
    bool firing = false;
    bool holdMoveType = false; // not a condition: the footsteps step chooses nothing this frame (a climb just after a jump)
};

class PlayerAnimScript {
public:
    // Parses the script text; false with a message (and line) on a syntax error.
    bool parse(std::string_view text, std::string* error = nullptr);

    // The first item of the COMBAT state's block for `moveType` that holds, or nullptr.
    const PaItem* animation(const std::string& moveType, const PaContext& ctx) const;
    // The first item of the event's block that holds, or nullptr.
    const PaItem* event(const std::string& name, const PaContext& ctx) const;

    bool holds(const PaItem& item, const PaContext& ctx) const;
    // The first command of the named events' blocks (in that order, every item) that plays `anim` on the legs, or nullptr:
    // the blend and body of an animation a network client gets from the server (docs/spec/mp-players.md "Jumps and
    // landings").
    const PaCommand* legsCommand(const std::string& anim, const std::vector<std::string>& events) const;
    // An animation named in the climbup or climbdown block (lnxded 0x80d7d5a..0x80d7dd8; the ladder flag also needs a
    // non-zero move speed, docs/spec/mp-players.md "Animation numbers on the wire").
    bool ladderAnimation(const std::string& anim) const;
    size_t animationCount() const { return anims_.size(); }
    size_t eventCount() const { return events_.size(); }

private:
    bool valueMatches(const std::string& type, const std::string& value, const std::string& current) const;
    // condition type -> defined name -> values
    std::map<std::string, std::map<std::string, std::vector<std::string>>> defines_;
    std::map<std::string, std::vector<PaItem>> anims_;  // COMBAT state, by move type
    std::map<std::string, std::vector<PaItem>> events_; // by event name
};

// The movement a move type is chosen from (docs/spec/mp-players.md, "Move type from the movement").
struct PaMovement {
    int viewHeightTarget = 60; // 11 prone, 40 crouched
    float xySpeed = 0;
    float forwardMove = 0; // the command's forward / right moves (sign only)
    float rightMove = 0;
    bool slow = false;     // aiming slowdown or leaning: walk instead of run
    // The damage timer (ps+0x90, its start ps+0x94 and the hit's yaw ps+0x98; docs/spec/mp-players.md): the first
    // player_dmgtimer_stumbleTime ms of a hit replace the move type.
    int damageTimerMs = 0, damageDurationMs = 0, stumbleTimeMs = 500;
    float flinchYaw = 0;
    // Ladder and mantle (docs/spec/mp-players.md "Ladder and mantle move types"): climb 1 up (or on the spot) / -1 down on
    // a ladder in the air; mantleAnim the mantle animation index 1..10 of the mantle's phase (0 not mantling).
    int climb = 0;
    int mantleAnim = 0;
};

std::string paMoveType(const PaMovement& m, float moveThreshold = 10.0f);
// The move type of a mantle animation index (1..10: mantle_up_57 .. mantle_up_21, mantle_over_high / mid / low), "" else.
std::string paMantleMoveType(int mantleAnim);
// A climb or mantle move type: the ones the network client cannot tell from the entity state (it gets their animation).
bool paServerOnlyMoveType(const std::string& moveType);
// The rate of a body part's animation from the body's speed (MP 0x4f9de5..0x4f9f80, docs/spec/mp-players.md "Animation rate
// from the movement"): `scale` is the measured speed over the animation's move speed, `ladder` an animation of the
// climbup / climbdown blocks.
float paMoveRate(float scale, float moveSpeed, bool ladder);
// The strafing condition (MP 0x5187df..0x5188a5, docs/spec/mp-players.md): `left` / `right` when the command moves only
// sideways, else `not`.
std::string paStrafing(const PaMovement& m);
// The forward / right signs (-1, 0, 1) of a movement given by its forward and right components, in eight directions like
// a player's movement keys: a component counts when it is at least tan(22.5 deg) of the larger one (docs/spec/mp-players.md
// "Movement direction of bots and puppets").
std::array<float, 2> paMoveSigns(float forward, float right);
// The same from a horizontal velocity and the body's yaw in degrees (a network client's puppet).
std::array<float, 2> paMoveSignsFromVelocity(float vx, float vy, float yawDeg);

} // namespace iw2::game
