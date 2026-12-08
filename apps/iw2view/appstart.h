// The app start of iw2view (appstart.cpp): the game-folder picker and its checks, the key names, the dedicated console and the
// session log header lines.
#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

#include "fs/vfs.h"
#include "netgame/dedicated.h"

namespace iw2view {

// The engine's key names (as default.cfg binds them) for SDL scancodes; both shift, ctrl and alt keys count as one.
std::string keyName(SDL_Scancode sc);

// The result of the app start.
struct AppStart { std::string mainDir, language; std::filesystem::path pref; uint32_t width = 0, height = 0; };
std::filesystem::path commandLineBase(const std::string& mainDir);
bool appStartup(AppStart& out);
int runDedicatedConsole(iw2::fs::Vfs& vfs, iw2::netgame::DedicatedSettings settings);
void startClientLog(int argc, char** argv);
void logDisplay(SDL_Window* window, const std::string& language);
void logProfileCvars(const char* what, const std::map<std::string, std::string>& cvars, size_t binds);

} // namespace iw2view
