// The types of iw2view's client state (client_state.h).
#pragma once
#include "view_common.h"
#include "gfx_types.h"
#include "scene.h"
#include "renderer.h"

namespace iw2view {
using namespace iw2;
using game::ScreenMessage;

// A level's game world. game[] survives only a persistent level change (changelevel / missionsuccess with persistent set:
// G_ShutdownGame 0x4d9d3c -> 0x46e1c0 -> 0x4689e0 frees the game object 0x9bef30 otherwise, and G_InitGame 0x4da481 creates
// a new one); then its fields are copied into the new world before its script starts (maps/_loadout.gsc "gaveweapons").
struct Subtitle { std::string key; uint64_t startNs; float soundSec; }; // shown for max(soundSec, cg_subtitleMinTime)

struct HudFade { int64_t compass = 0, ammo = 0, weaponChange = 0, flashStart = 0, stance = 0, offhand = 0, stanceChange = 0, health = 0, objectives = 0, healthTrailTimer = 0, healthPulse = 0, lastHudMs = 0; float healthTrail = 0; uint32_t stanceState = 0; std::string weapon; float pitch = 0, yaw = 0; uint32_t buttons = 0; bool objectivesHeld = false; };

// MP scoreboard state (docs/spec/mp-scoreboard.md): scroll line, the team block drawn first on equal scores (0x5ddad0,
// initially allies), the release time for the 100 ms fade, the last "b" command of a network server and the time of
// the last "score" request (sent at most every 2000 ms while shown, 0x4dabf0).
struct MpScoreboardState { int scroll = 0, firstTeam = 2; bool shown = false, moreBelow = false; int rows = 0; int64_t hiddenAt = -1000000; std::string netScores; game::MpScoreRequest request; };

struct ChatField { bool open = false, team = false; std::string text; };

// The view weapon's muzzle flash (0x4b6c37): a shot sets the fire flag (+0x142, 0x4b7800); the next view model update
// plays viewFlashEffect (0xf48e44) bolted to the view model's tag_flash (0x4b6660, edx = 1).
struct ViewFlash { bool pending = false, valid = false; game::FVec pos{}; game::FxAxes axes{}; bool brassPending = false, brassValid = false; game::FVec brassPos{}; game::FxAxes brassAxes{}; };

// The turret of a followed client (killcam, follow view) in this rendered frame: aimed by the shown view's angles
// like the own one (docs/spec/mp-spectate.md "The view of a turret user"), so the gun and the camera turn as one.
struct FollowTurretPose {
    int entity = -1;
    float pitch = 0, yaw = 0;
    uint64_t frame = 0; // the rendered frame it belongs to
};

// Tag orientations of the drawn (interpolated) entity poses of the current rendered frame. The effect attachment
// 0x48abb0 reads the cgame entity (0xf7eb80 + n · 0x184: origin +0x148 and angles +0x154 of the frame's interpolated
// pose, 0x4a25c0) and the client skeleton (0x4acea0), not the server state; gatherItems fills this for the tags that
// bolted world effects use, and their bolts prefer it over World::entityTagOrientation (server pose).
struct DrawnTag { int64_t stamp = -1; game::FxTag tag; };

struct SaveRow { std::string name; ui::SaveSortKey key; ui::SaveInfo info; };

// One source for the first-person weapon poser (docs/spec/mp-hud.md "The recorded view state"): the client's own
// weapon (pweapon with its motion, aim-blend, bob and recoil state) or the killcam's followed weapon (the recorded view
// state with the killcam rig's own motion, aim-blend, bob and recoil state). Both are posed by poseViewWeapon.
struct ViewWeaponSource {
    std::function<std::string(const char*)> field; // the view weapon's file fields (the offhand's during a throw)
    std::string handsName, gunName;               // xmodel paths
    std::string animName;                          // the action animation ("" bind pose)
    float animFrame = 0;                           // its frame (looping already applied)
    float adsFrac = 0;
    float aimUp = 0, aimDown = 0;                  // the aim layers' weights (game::AimBlend)
    game::V3 move{}, rot{};                        // the placement offsets: motion, plus gun bob and gun kick in rot
    std::shared_ptr<ViewFlash> flash;              // the muzzle flash and brass tags and their pending plays
    int skinKey = -1;                              // the skinned-model cache key (-1 the own weapon, -2 the killcam's)
};

// r_enhPlayerShadow (our own design, docs/render-enhanced.md "Player shadow"): the player's shadow-only body. game::PlayerShadowBody
// (src/game/playershadowbody.h) poses it from the player's state with the multiplayer anim tree and mp/playeranim.script, in
// render time; it is placed at the eye's ground point and handed to the renderer's shadowOnlyItems: the sun cascades and
// the ray tracing see it, no view pass draws it.
struct ShadowBodyInput {
    Vec3 ground{};        // the origin under the eye
    float yaw = 0, pitch = 0;
    float vx = 0, vy = 0; // the horizontal velocity
    int viewHeightTarget = 60;
    int64_t renderMs = 0; // the client render clock of this frame (cgNowMs)
    bool excluded = false; // dead, spectating or in the killcam
};

struct ShadowBodyState {
    bool scriptLoaded = false;
    std::unique_ptr<game::PlayerAnimScript> script;
    std::map<std::string, std::string> mpAnimType; // weapon -> the multiplayer weapon file's playerAnimType
    uint64_t squadInstance = 0;                    // single player: the level instance the squad's uniform was looked up for
    std::optional<game::PlayerBodyModels> squadModels;
    // What belongs to a level instance goes (the pose state points into its animation data); the script and the weapon
    // files' types are the game files' and stay.
    void dropLevel() { squadInstance = 0, squadModels.reset(); } // the body itself goes with the level caches
};

// Killcam (docs/spec/mp-hud.md "Killcam", "The recorded view state"): the local killcam reads the followed client's
// recorded view state from the archived frame, the network killcam from the followed player state the server sent;
// both feed the killcam rig, the killcam's own copy of the first-person state the own view keeps (movement and sway
// offsets, aim cross-fade, gun bob, recoil springs, muzzle flash), stepped once per rendered frame, and the shared
// poser draws the killer's weapon from it. The camera takes the recorded eye and angles plus the rig's view kick,
// view bob and the aim zoom, as the own view does.
struct KillcamRig {
    bool active = false;
    game::World::MpKillcamView view;      // this frame's killcam view (the HUD, scope overlay and crosshair read it)
    game::ViewWeaponMotion motion;
    game::RecoilKick recoil;
    game::AimBlend aim;
    game::V3 gunBob{}, rawGunBob{}, rawGunBobPrev{};
    std::array<float, 2> bobAngles{0, 0};
    std::shared_ptr<ViewFlash> flash = std::make_shared<ViewFlash>();
    std::string weapon, viewWeapon, animKey; // the record last seen: a change restarts the animation clock
    int animMsSeen = -1;                      // the record's animation time last seen
    float animMs = 0;                         // the animation clock (advanced by the frame time between records)
    int fireCount = -1;                       // the followed client's shots already kicked and flashed
    int64_t lastTicks = -1;                   // SDL ticks of the last step
};

// Damage direction icons (cgame 0x4ba2a0 → 8 slots at 0xf79704: start, duration, yaw).
struct DamageIcon { int64_t start = -1000000; int duration = 0; float yaw = 0; };

// The screenshotJpeg / screenshot commands (docs/spec/controls.md, Screenshots): set by a key event, taken after the
// frame was drawn, so the file holds the frame as displayed (scene and HUD, at the window size).
enum class Shot { None, Jpeg, Png };

struct VictoryVol { game::ShockRecord rec; uint64_t startNs = 0; int ms = 1; };

// Milliseconds on the network clock.
inline int64_t netNowMs() { return int64_t(SDL_GetTicksNS() / 1000000ull); }

// The cheat commands need sv_cheats (--cvar sv_cheats=1).
inline bool cheatsOn(const std::vector<std::pair<std::string, std::string>>& extraCvars) {
    bool on = false;
    for (const auto& [k, v] : extraCvars) if (k == "sv_cheats") on = std::atoi(v.c_str()) != 0;
    return on;
}

} // namespace iw2view
