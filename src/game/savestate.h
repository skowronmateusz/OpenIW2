// openiw2 savegame files (docs/spec/savegame.md sections 2 and 5): the original 0x4d8-byte header (so the save list shows our saves)
// followed by a zlib-deflated openiw2 body (magic "OIW2SAVE"), which holds the VM and World state (World::saveState).
#pragma once

#include "game/pmove.h"
#include "script/stateio.h"
#include "ui/savegame.h"

#include <cstdint>
#include <string>
#include <vector>

namespace iw2::game {

class World;

constexpr char kStateMagic[8] = {'O', 'I', 'W', '2', 'S', 'A', 'V', 'E'};
constexpr uint32_t kStateVersion = 20; // 20: the sound end notify request's alias, start time and flag; 19: entity shadow hint bits and a running fog blend; 18: the front end's movement state (velocity, stance, view, pm state); 17: a freed entity is written as its identity only; 16: the developer_script mode of each script file and the code size of each thread frame (the pc belongs to that layout); the actor alive flag, traverse animscript key and traverse mode; 15: the vehicle body box of the first think; 14: the rockets' missile AI fields; 13: the precacheshellshock names; 12: the synced notetrack source (anim state +0); 11: the threads' filing order; 10: the actor delayed death (+0xb4); 9: the sentient enemy event time (+0x20); 8: the touch records; 7: the corpse table; 2: movie-pending flag (0x1c60fe4) after the level change; 3: vehicle setswitchnode replacement;
                                      // 4: setturretanim node / flag and the AI gunner pose fields of turrets (version 3 still loads)
                                      // 5: the collmap brush of a vehicle (VehicleState::collmap)
                                      // 6: the AI fog sight limit and the renderer fog record (World::clientFog)

// The body formats the loader reads: every format since 1 except 2 (dropped when format 3 was introduced). Formats 13 and 14 were
// once missing from the accepted list although the reader handles them, so such saves were refused.
constexpr bool saveFormatLoadable(uint32_t ver) { return ver >= 1 && ver <= kStateVersion && ver != 2; }

// The movement state block of format 18 (docs/spec/savegame.md "Client movement state"). Time stamps are kept as ages (clock minus
// stamp), so a state applied to a client whose clock restarted on a load keeps its timers.
SavedClientMove captureClientMove(const PlayerState& ps, float pitch, float yaw);
// Puts a saved state into a fresh PlayerState (the origin is not part of it: it comes from the player entity).
void applyClientMove(const SavedClientMove& m, PlayerState& ps);
void writeClientMove(script::StateWriter& w, const SavedClientMove& m);
SavedClientMove readClientMove(script::StateReader& r);

struct SaveRequest {
    std::string name;                // save name without "save/" and ".svg" (header +0x460)
    std::string description;         // header +0x360 (the list's title)
    std::string image = "$default";  // header +0x320
    int32_t saveId = 0;              // header +0x00c
    bool manual = false;             // header +0x4a8: save type 0
    uint32_t formatVersion = kStateVersion; // body format; 18 (the previous one) is accepted for tests of older saves
};

// Builds a whole .svg file of the world's current state (between frames only).
std::vector<uint8_t> buildSaveFile(World& world, const SaveRequest& req);

struct LoadedSave {
    ui::SaveInfo info;
    std::string name;                // header +0x460
    std::vector<uint8_t> body;       // inflated openiw2 stream
};
// Checks the header like G_LoadGame (0x4d5270: size, version 0x99, size limits) and inflates the body. Returns an error text
// ("" = ok); a file whose body is not an openiw2 stream (an original CoD2 save) gives "not an openiw2 save".
std::string parseSaveFile(const std::vector<uint8_t>& file, LoadedSave& out);
// Reads and checks a save file from disk (loadgame / loadgame_continue): "" = ok, else the message ("Can't find savegame <name>" for a
// missing or empty file, or parseSaveFile's). loadgame_continue restarts the level when this fails (docs/spec/campaign.md).
std::string readSaveFile(const std::string& path, const std::string& name, LoadedSave& out);
// A failed load is a drop error in the original (G_LoadGame 0x4d5270 -> 0x4e07f0 -> 0x42c7f0 kind 1): the error frame 0x42c4f0
// prints it once in this banner (string 0x576190), fills com_errorMessage / com_errorTitle (0x42c3b0, MENU_ERROR) and the
// main menu shows error_popmenu (docs/spec/savegame.md section 5).
inline std::string loadErrorBanner(const std::string& err) {
    return "********************\nERROR: " + err + "\n********************\n";
}
// Restores the state into a world freshly constructed for out.info.mapName with prepareStart() already run.
void restoreSave(World& world, const LoadedSave& save);

} // namespace iw2::game
