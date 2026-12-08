// iw2view client: console and cvar glue: menu environment cvars, execText, the server console, the profile file.
#include "client_state.h"

namespace iw2view {

std::string logText(ClientState& ctx, const std::string& msg) {
    auto& loc = ctx.items.loc;
    const auto& logCodePage = ctx.console.logCodePage;
    return util::codePageToUtf8(game::localizeTextMessage(msg, [&](const std::string& k) { return loc.find(k); }), logCodePage);
}

const assets::Font* font(ClientState& ctx, const std::string& name) {
    auto& language = ctx.opt.language;
    auto& vfs = ctx.session.vfs;
    auto& fonts = ctx.console.fonts;
    auto [it, inserted] = fonts.try_emplace(name);
    if (inserted) {
        try {
            // Languages with their own code page have fonts under fonts/<language>/.
            auto d = vfs.read("fonts/" + language + "/" + name);
            if (!d) d = vfs.read("fonts/" + name);
            if (d) it->second = assets::parseFont(*d);
        } catch (const std::exception& e) {
            std::cerr << "warning: font " << name << ": " << e.what() << "\n";
        }
    }
    return it->second ? &*it->second : nullptr;
}

void loadMapAliases(ClientState& ctx, const std::string& map) {
    auto& vfs = ctx.session.vfs;
    auto& materialAliases = ctx.console.materialAliases;
    materialAliases.clear();
    const auto csv = vfs.read("maps/" + map + ".csv");
    if (!csv) { std::cout << "WARNING: Could not find 'maps/" << map << ".csv'.\n"; return; }
    std::istringstream in(std::string(csv->begin(), csv->end()));
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        const size_t comma = line.find(',');
        if (comma == std::string::npos || comma == 0) continue;
        std::string key = "$" + line.substr(0, comma);
        for (auto& ch : key) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        materialAliases[key] = line.substr(comma + 1);
    }
}

int materialTexture(ClientState& ctx, const std::string& name) {
    auto& vfs = ctx.session.vfs;
    auto& dev = ctx.setup.dev;
    auto& scene = ctx.setup.scene;
    auto& materialAliases = ctx.console.materialAliases;
    Uploader up(dev);
    if (!name.empty() && name[0] == '$') {
        std::string key = name;
        for (auto& ch : key) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if (const auto a = materialAliases.find(key); a != materialAliases.end())
            return sceneMaterial(scene, dev, up, vfs, a->second).texture;
    }
    return sceneMaterial(scene, dev, up, vfs, name).texture;
}

void setInvalidCmd(ClientState& ctx, int state, int64_t nowMs) {
    auto& invalidCmd = ctx.console.invalidCmd;
    invalidCmd.set(state, nowMs);
} // 0x4ba860: restarts only when the state changes

// MP obituary (0x4e03f0, docs/spec/mp-hud.md): a game-message row with the kill icon between the team-coloured names, and
// the local client's centre print. startNs / atMs: when the event arrived (front-end clock / world time).
void pushObituary(ClientState& ctx, const game::MpObituary& ev, uint64_t startNs, int64_t atMs) {
    auto& world = ctx.setup.world;
    auto& screenMessages = ctx.setup.screenMessages;
    auto& mpCenterText = ctx.setup.mpCenterText;
    auto& mpCenterStartMs = ctx.setup.mpCenterStartMs;
    auto& menuEnv = ctx.console.menuEnv;
    const game::ObituaryLine l = world->mpObituaryLine(ev);
    auto ob = std::make_shared<ScreenMessage::Obit>();
    ob->attacker = l.attacker;
    ob->victim = l.victim;
    ob->icon = l.icon;
    ob->iconW = l.iconW;
    ob->iconH = l.iconH;
    ob->flip = l.flip;
    const auto ac = game::mpTeamColor(l.attackerTeam, menuEnv.getCvar("g_TeamColor_Axis"), menuEnv.getCvar("g_TeamColor_Allies"));
    const auto vc = game::mpTeamColor(l.victimTeam, menuEnv.getCvar("g_TeamColor_Axis"), menuEnv.getCvar("g_TeamColor_Allies"));
    for (int k = 0; k < 3; ++k) ob->attackerRgb[k] = ac[size_t(k)], ob->victimRgb[k] = vc[size_t(k)];
    screenMessages.push_back({"", startNs + game::kGameMessageNs, false, startNs, startNs + game::kGameMessageNs, ob});
    if (!l.centerText.empty()) {
        mpCenterText = l.centerText;
        mpCenterStartMs = atMs;
    }
}

std::string lowerAscii(ClientState&, std::string t) {
    for (auto& ch : t) ch = char(std::tolower(static_cast<unsigned char>(ch))); return t;
}

// The console command fast_restart and the end-of-match rotation without a map restart the running MP level in place when the
// original would: this process runs the server (not a network client), the gametype is the one running (a changed g_gametype
// spawns the server anew, 0x808be3e) and no level load is waiting. True when the restart was queued for the end of the next
// server frame (docs/spec/mp.md "Fast restart"); false means the map loads again.
bool restartInPlace(ClientState& ctx) {
    auto& netClient = ctx.opt.netClient;
    auto& world = ctx.setup.world;
    auto& pendingLevel = ctx.console.pendingLevel;
    auto& menuEnv = ctx.console.menuEnv;
    if (!world || netClient || pendingLevel || !world->multiplayer()) return false;
    const std::string wanted = menuEnv.getCvar("g_gametype");
    if (wanted.empty() || lowerAscii(ctx, wanted) != lowerAscii(ctx, world->mpState().gametype)) return false;
    return world->mpQueueFastRestart();
}

// A client command line (callvote, vote, ...): a network client sends it to the server, the player of a server in this
// process hands it to the game (docs/spec/mp-vote.md "Client commands"; the client commands MP 0x4c1d84 / 0x4c1dd3).
void sendClientCommand(ClientState& ctx, const std::string& line) {
    auto& netClient = ctx.opt.netClient;
    auto& world = ctx.setup.world;
    if (netClient) netClient->addReliableCommand(line);
    else if (world && world->multiplayer()) world->mpClientCommand(world->mpLocalClient(), line);
}

// The text of a command line behind its first word, as typed (quotes kept).
std::string afterFirstWord(ClientState&, const std::string& line) {
    size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos) return std::string();
    i = line.find_first_of(" \t", i);
    if (i == std::string::npos) return std::string();
    i = line.find_first_not_of(" \t", i);
    return i == std::string::npos ? std::string() : line.substr(i, line.find_last_not_of(" \t\r\n") - i + 1);
}

void serverConsoleText(ClientState& ctx, const std::string& text) {
    auto& netClient = ctx.opt.netClient;
    auto& vfs = ctx.session.vfs;
    auto& uiCvars = ctx.setup.uiCvars;
    auto& mpMenuBots = ctx.setup.mpMenuBots;
    auto& currentMap = ctx.setup.currentMap;
    auto& world = ctx.setup.world;
    auto& listenGame = ctx.setup.listenGame;
    auto& listenServer = ctx.setup.listenServer;
    auto& pendingLevel = ctx.console.pendingLevel;
    auto& menuEnv = ctx.console.menuEnv;
    auto& execText = ctx.console.execText;
    auto& consoleRotate = ctx.console.consoleRotate;
    auto& listenBotTarget = ctx.console.listenBotTarget;
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find(';', start);
        if (end == std::string::npos) end = text.size();
        const auto tok = net::tokenize(text.substr(start, end - start));
        start = end + 1;
        if (tok.empty() || !world || !world->multiplayer() || netClient) continue;
        const std::string c = lowerAscii(ctx, tok[0]), a1 = tok.size() > 1 ? tok[1] : std::string();
        if (c == "g_gametype" && !a1.empty()) menuEnv.setCvar("g_gametype", a1);
        else if (c == "fast_restart") execText("fast_restart");
        else if (c == "map_restart") { if (!currentMap.empty()) pendingLevel = std::make_pair(currentMap, false); } // loads the map again (docs/spec/mp.md "map_restart")
        else if (c == "map_rotate") consoleRotate = true;
        else if (c == "map" && !a1.empty()) {
            if (vfs.exists("maps/mp/" + a1 + ".d3dbsp")) pendingLevel = std::make_pair("mp/" + a1, false);
            else std::cout << "Can't find map maps/mp/" << a1 << ".d3dbsp\n";
        } else if ((c == "clientkick" || c == "tempbanclient") && !a1.empty()) {
            // The player of this process cannot be kicked (MP 0x4521b3): everybody is told. A network client is dropped
            // with the kick reason, a bot leaves.
            const int n = std::atoi(a1.c_str());
            if (n == world->mpLocalClient()) world->mpServerPrint(-1, "EXE_CANNOTKICKHOSTPLAYER");
            else {
                bool dropped = false;
                if (listenGame && listenServer)
                    for (const auto& [slot, cn] : listenGame->slots())
                        if (cn == n) { listenServer->dropClient(slot, "EXE_PLAYERKICKED"); dropped = true; break; }
                if (!dropped && world->mpIsBot(n)) world->mpKickBot(n);
            }
        } else if (c == "iw2_bots" && !a1.empty()) { // openiw2 (docs/spec/mp-vote.md "More vote types")
            const int n = std::clamp(std::atoi(a1.c_str()), 0, game::kMaxBots);
            mpMenuBots = std::make_pair(n, mpMenuBots ? mpMenuBots->second : world->mpBotSkillNow()); // the following maps start with it
            listenBotTarget = n;
        } else if (c == "iw2_botskill" && !a1.empty()) {
            const int n = std::clamp(std::atoi(a1.c_str()), 0, 3);
            mpMenuBots = std::make_pair(mpMenuBots ? mpMenuBots->first : world->mpBotCount(), n);
            world->mpApplyBotSkill(n);
        } else if (c == "iw2_weapons" && !a1.empty()) {
            std::string list;
            for (size_t k = 1; k < tok.size(); ++k) list += (k > 1 ? "," : "") + tok[k];
            const std::string err = world->mpApplyWeaponList(list);
            if (!err.empty()) std::cout << "iw2_weapons: " << err << "\n";
            else
                for (const char* k : {"iw2_weaponclasses", "scr_allow_fraggrenades", "scr_allow_smokegrenades"}) uiCvars[k] = world->cvars[k]; // for the following maps
        }
    }
}

void saveProfileCfg(ClientState& ctx) {
    auto& input = ctx.setup.input;
    auto& uiCvars = ctx.setup.uiCvars;
    auto& profileCfg = ctx.setup.profileCfg;
    auto& profileDirty = ctx.setup.profileDirty;
    if (!profileDirty) return;
    profileDirty = false;
    std::error_code ec;
    std::filesystem::create_directories(profileCfg.parent_path(), ec);
    game::ProfileKeys::save(input, profileCfg.parent_path(), ui::formatConfig(uiCvars)); // config.cfg: cvars + the key table
    log::Event("cfg") << "profile config written, " << input.bindings().size() << " binds";
}

void profileCountChanged(ClientState& ctx) {
    auto& uiCvars = ctx.setup.uiCvars;
    auto& profiles = *ctx.setup.profiles;
    uiCvars["ui_playerProfileCount"] = std::to_string(profiles.count());
}

void selectProfileRow(ClientState& ctx, int row) {  // Menu_SetFeederSelection(0x18, row); an empty list clears the selection
    auto& uiCvars = ctx.setup.uiCvars;
    auto& profiles = *ctx.setup.profiles;
    auto& frontPtr = ctx.console.frontPtr;
    if (row < 0 || row >= profiles.count()) { uiCvars["ui_playerProfileSelected"] = ""; return; }
    if (frontPtr) frontPtr->setFeederSelection(0x18, row);
    else uiCvars["ui_playerProfileSelected"] = profiles.name(row);
}

std::string saveLoc(ClientState& ctx, const std::string& k) {
    auto& loc = ctx.items.loc;
    const std::string* t = loc.find(k); return t ? *t : k;
}

void setupConsole(ClientState& ctx) {
    auto& args = ctx.opt.args;
    auto& language = ctx.opt.language;
    auto& extraCvars = ctx.opt.extraCvars;
    auto& app = ctx.opt.app;
    auto& homeDir = ctx.opt.homeDir;
    auto& homeChosen = ctx.opt.homeChosen;
    auto& netClient = ctx.opt.netClient;
    auto& vfs = ctx.session.vfs;
    auto& mixer = *ctx.setup.mixer;
    auto& input = ctx.setup.input;
    auto& profileKeys = ctx.setup.profileKeys;
    auto& uiCvars = ctx.setup.uiCvars;
    auto& profileName = ctx.setup.profileName;
    auto& profileDirty = ctx.setup.profileDirty;
    auto& currentMap = ctx.setup.currentMap;
    auto& world = ctx.setup.world;
    auto& screenFade = ctx.setup.screenFade;
    auto& presentModeDirty = ctx.setup.presentModeDirty;
    // Log lines of server texts: localized as the message window shows them, in UTF-8 (the strings are code-page text).
    [[maybe_unused]] const auto& logCodePage = ctx.console.logCodePage = util::codePageForLanguage(language);
    [[maybe_unused]] auto& fonts = ctx.console.fonts;
    // Level material aliases: at the start of a map load (0x40ce90, also 0x4c4030 / 0x4c6356) the client reads maps/<map>.csv
    // (0x4d0770, "^3WARNING: Could not find '%s'." when missing); each row "key,material" registers the material under the
    // lower-cased name "$key" (0x4d0700: format "$%s", refexport +0x... alias). The menus use them as "$levelBriefing",
    // "$victoryBackdrop" (briefing, pregame, victoryscreen).
    [[maybe_unused]] auto& materialAliases = ctx.console.materialAliases;
    // The death screen's quote item comes from the HUD menus (ui/hud.txt → ui/hud.menu, menu "deadscreen").
    [[maybe_unused]] auto& hudMenus = ctx.console.hudMenus.emplace(vfs);
    hudMenus.loadList("ui/hud.txt");
    // The MP HUD's own menus (ui_mp/hud.txt): the low-health overlay is only defined there.
    [[maybe_unused]] auto& hudMenusMp = ctx.console.hudMenusMp.emplace(vfs);
    [[maybe_unused]] auto& hudMenusMpLoaded = ctx.console.hudMenusMpLoaded = false;
    [[maybe_unused]] auto& deadQuoteItem = ctx.console.deadQuoteItem = nullptr;
    if (const ui::Menu* m = hudMenus.find("deadscreen"))
        for (const auto& it : m->items)
            if (it->name == "quote") deadQuoteItem = it.get();
    // The mantle hint item (menu "MantleHint", ownerdraw CG_MANTLE_HINT 80) and whether pmove offers a mantle
    // (ps mantle flags & 8).
    [[maybe_unused]] auto& mantleHintItem = ctx.console.mantleHintItem = nullptr;
    if (const ui::Menu* m = hudMenus.find("MantleHint"))
        for (const auto& it : m->items)
            if (it->name == "chRect") mantleHintItem = it.get();
    [[maybe_unused]] auto& invalidCmdItem = ctx.console.invalidCmdItem = nullptr; // menu "InvalidCmdHint" (ownerdraw 110)
    if (const ui::Menu* m = hudMenus.find("InvalidCmdHint"))
        for (const auto& it : m->items)
            if (it->name == "chRect") invalidCmdItem = it.get();
    [[maybe_unused]] auto& invalidCmd = ctx.console.invalidCmd; // 0xf79694 / 0xf79698: 1 no ammo, 2 no frag grenade, 3 no smoke grenade, 4 stand blocked, 5 crouch blocked
    // Objectives screen (menu "objectiveinfo", ui/objective_info.menu): ownerdraw 97 CG_MISSION_OBJECTIVE_LIST (item
    // "objectivecheckbox") and 96 CG_MISSION_OBJECTIVE_HEADER (item "objectiveheader"). The menu rect (-2, -2) is added to the
    // item rects (LEFT / TOP aligned).
    [[maybe_unused]] auto& objListItem = ctx.console.objListItem = nullptr;
    [[maybe_unused]] auto& objHeaderItem = ctx.console.objHeaderItem = nullptr;
    [[maybe_unused]] auto& objMenuX = ctx.console.objMenuX = 0;
    [[maybe_unused]] auto& objMenuY = ctx.console.objMenuY = 0;
    if (const ui::Menu* m = hudMenus.find("objectiveinfo")) {
        objMenuX = m->rect.x, objMenuY = m->rect.y;
        for (const auto& it : m->items) {
            if (it->name == "objectivecheckbox") objListItem = it.get();
            if (it->name == "objectiveheader") objHeaderItem = it.get();
        }
    }
    [[maybe_unused]] auto& holdBreathItem = ctx.console.holdBreathItem = nullptr; // menu "HoldBreathHint" (ownerdraw 71)
    if (const ui::Menu* m = hudMenus.find("HoldBreathHint"))
        for (const auto& it : m->items)
            if (it->name == "chRect") holdBreathItem = it.get();
    // Script menus (openmenu, docs/spec/ui.md): loaded from "ui/scriptmenus/<name>.menu" on the first "popupopen" (0x4c3ad0).
    [[maybe_unused]] auto& scriptMenus = ctx.console.scriptMenus.emplace(vfs);
    [[maybe_unused]] auto& menuMx = ctx.console.menuMx = 320.0f;
    [[maybe_unused]] auto& menuMy = ctx.console.menuMy = 240.0f; // cursor in the 640x480 virtual screen
    // Client-side cvars of the menus (persist across levels; the running world's cvars take precedence while it exists).
    [[maybe_unused]] auto& pendingShotPng = ctx.console.pendingShotPng; // debug token shot:<file.png> of IW2_MENU_KEYS (docs/debug-flags.md)
    [[maybe_unused]] auto& pendingDisconnect = ctx.console.pendingDisconnect = false; // "disconnect" (player_profile_ingame_warning "yes"): leave the level, back to the front end
    [[maybe_unused]] auto& pendingLevel = ctx.console.pendingLevel; // map to load (from "map X" or a level change), failed flag
    // The pending load comes from a persistent changelevel (0x1c60ff0): game[] and the player's weapons survive it (0x4d9d3c ->
    // 0x46e1c0 frees the game object 0x9bef30 otherwise; 0x4d9dd1 -> 0x4e6c20 writes the client into a memory save).
    [[maybe_unused]] auto& pendingPersistent = ctx.console.pendingPersistent = false;
    [[maybe_unused]] auto& deferredExec = ctx.console.deferredExec; // console text after a `wait`, run on the next frame
    [[maybe_unused]] auto& mpLoadText = ctx.console.mpLoadText; // the MP load screen's two lines while "connect" is up
    [[maybe_unused]] auto& loadScreenPhase = ctx.console.loadScreenPhase = 0; // 1: the briefing load screen is up for one frame before the synchronous load (UI_SetActiveMenu(13))
    [[maybe_unused]] auto& pendingLoad = ctx.console.pendingLoad;                   // savegame to load ("loadgame X", loadgame_continue)
    // The save reload after a death (loadgame_continue from the dead screen): no briefing frame and no pregame prompt, the
    // level resumes at once. The exe opens the load screen only once a load has lasted 100 ms of real time (the progress
    // callback 0x4a2fcf / 0x4b91d0 first stores the start time and then calls 0x4022b0 at most every 100 ms) and opens
    // pregame at the end only when a menu is open (0x449a2c tests the menu count 0x10fed5c), so a quick reload shows neither.
    // openiw2 loads synchronously, so the 100 ms condition is never met and the screen is not shown here.
    [[maybe_unused]] auto& quickReload = ctx.console.quickReload = false;
    // loadgame_continue (death / mission failure): when the named save cannot be loaded (missing file, old format, damaged) the level
    // restarts instead of staying in the dead world with the death screen up (docs/spec/campaign.md "Death screen").
    [[maybe_unused]] auto& continueRestart = ctx.console.continueRestart = false;
    // Script menu environment (src/ui/menurun.h): the menu's commands act on the game cvars and send responses back.
    [[maybe_unused]] auto& menuEnv = ctx.console.menuEnv;
    // Multiplayer front end (openiw2 extension, docs/spec/mp-ui.md): the original game starts a separate multiplayer executable
    // from the SP menu (uiScript startMultiplayer); iw2view swaps its menu set to ui_mp/menus.txt instead and runs the
    // create-server screen in the same process. The switch waits for the next frame (the running menu script owns the items).
    [[maybe_unused]] auto& mpFrontEnd = ctx.console.mpFrontEnd = false;
    [[maybe_unused]] auto& pendingFrontEnd = ctx.console.pendingFrontEnd; // true: to multiplayer, false: back to single player
    [[maybe_unused]] auto& mpSetup = ctx.console.mpSetup;
    menuEnv.getCvar = [&](const std::string& n) {
        if (n == "sv_running") return std::string(world ? "1" : "0"); // dvar registered at 0x42df10 (default 0, flags 0x1040); the writers are not traced
        if (n == "cl_ingame") return std::string(world ? "1" : "0");  // MP menus: connected to a running game. TODO(spec): exe cvar
        if (world) {
            if (const std::string* v = world->mpLocalCvar(n)) return *v; // setClientCvar of the local client (docs/spec/mp.md)
            const auto it = world->cvars.find(n);
            if (it != world->cvars.end()) return it->second;
        }
        const auto u = uiCvars.find(n);
        if (u != uiCvars.end()) return u->second;
        if (mpFrontEnd || (world && world->multiplayer())) // the MP executable's registered defaults (docs/spec/mp-ui.md)
            if (std::string d = ui::mpRegisteredDefault(n); !d.empty()) return d;
        return ui::registeredDefault(n);
    };
    menuEnv.setCvar = [&](const std::string& n, const std::string& v) {
        const auto store = [&](const std::string& name, const std::string& value) {
            if (ui::isArchivedCvar(name) && uiCvars[name] != value) profileDirty = true;
            uiCvars[name] = value;
            if (world) world->cvars[name] = value;
        };
        store(n, v);
        // The Enhanced graphics presets (docs/render-enhanced.md "Presets"): a picked preset fills the options, an option changed
        // by hand makes the preset custom.
        if (n.rfind("r_enh", 0) == 0)
            for (const auto& [wk, wv] : game::enhPresetAfterSet(n, [&](const char* c) { return menuEnv.getCvar(c); })) store(wk, wv);
        // Switching the Cheats option in a running single-player mission takes effect at once (sv_cheats follows it; a --cvar sv_cheats stays).
        if (world && !world->multiplayer() && !mpFrontEnd && !netClient && n == "iw2_cheats")
            world->cvars["sv_cheats"] = ui::cheatKeysAllowed(std::atoi(v.c_str()) != 0, cheatsOn(extraCvars), false) ? "1" : "0";
    };
    menuEnv.ingameActive = [&] {
        return ui::ingameCloseActive(world && world->multiplayer(), world != nullptr, std::atoi(menuEnv.getCvar("cl_paused").c_str()) != 0);
    };
    menuEnv.multiplayer = [&] { return world && world->multiplayer(); };
    [[maybe_unused]] auto& netRestartCommand = ctx.console.netRestartCommand = 0; // a network client's server command 'B' / 'n': the server restarted its level in place
    menuEnv.scriptMenuResponse = [&](const std::string& menu, const std::string& response) {
        // "cmd mr <menu index> <response>" (0x4c8e20); the index is the menu's precache slot.
        if (!world) return;
        if (world->multiplayer()) { // MP: "cmd mr <serverId> <index> <response>" -> the client's menuresponse (docs/spec/mp.md)
            if (netClient) { // network game: to the server (docs/spec/net.md section 10)
                // The index is the server's precache slot, read from its menu configstrings: the client's own world
                // precaches its menus with its own cvars, so its order can differ from the server's.
                for (int i = 0; i < 32; ++i) {
                    const auto cs = netClient->configstrings.find(netgame::kMenuConfigstrings + i);
                    if (cs != netClient->configstrings.end() && lowerAscii(ctx, cs->second) == lowerAscii(ctx, menu)) {
                        netClient->addReliableCommand("mr " + std::to_string(netClient->serverId) + " " + std::to_string(i) + " " + response);
                        break;
                    }
                }
                return;
            }
            world->mpMenuResponse(world->mpLocalClient(), menu, response);
            return;
        }
        const auto& names = world->menuNames();
        for (size_t i = 0; i < names.size(); ++i)
            if (names[i] == menu) world->menuResponse(int(i), response);
    };
    menuEnv.play = [&](const std::string& alias) {
        float duration = 0;
        mixer.play(alias, std::nullopt, &duration); // interface sounds are 2D
    };
    // Console text run by menu "exec" (src/ui/frontend_exec.h): set, vstr, map, difficulty*, ';' separated.
    [[maybe_unused]] auto& connectText = ctx.console.connectText; // set below, with the join code
    [[maybe_unused]] auto& cfgExecDepth = ctx.console.cfgExecDepth = 0; // the cfg files execText runs inside: their binds are summed up in one event line
    [[maybe_unused]] auto& execText = ctx.console.execText;
    execText = [&](const std::string& text) {
        size_t start = 0;
        while (start <= text.size()) {
            size_t end = text.find(';', start);
            if (end == std::string::npos) end = text.size();
            const std::string segment = text.substr(start, end - start);
            start = end + 1;
            // Console tokenizing (docs/spec/net.md section 5): quotes group and are dropped, "//" ends the command, so
            // `set m_pitch "0.022"` from default.cfg stores 0.022, not the quoted text.
            const auto tok = net::tokenize(segment);
            std::string c = tok.size() > 0 ? tok[0] : "", a1 = tok.size() > 1 ? tok[1] : "", a2;
            for (size_t k = 2; k < tok.size(); ++k) a2 += (k > 2 ? " " : "") + tok[k];
            for (auto& ch : c) ch = char(std::tolower(static_cast<unsigned char>(ch)));
            // Key bindings (default.cfg run by the controls "reset defaults" menu: unbindall, then bind lines) go to the key table.
            if (c == "bind" || c == "unbind" || c == "unbindall") {
                const size_t bindsBefore = input.bindings().size();
                input.loadConfig(segment), profileDirty = true; // saved like a dvar (MP 0x40b0c8)
                if (cfgExecDepth == 0 && (c != "bind" || bindsBefore != input.bindings().size())) // event lines (docs/logging.md): an unbind, a new key
                    log::Event("cfg") << c << (a1.empty() ? "" : " " + a1) << ": binds " << bindsBefore << " -> " << input.bindings().size();
            }
            else if (c == "vstr") execText(menuEnv.getCvar(a1));
            // Chat in a network game: "say" / "say_team" go to the server as client commands (docs/spec/net.md section 10).
            else if (c == "cmd" && netClient) netClient->addReliableCommand(a1 + (a2.empty() ? "" : " " + a2)); // forwarded to the server (MP console command "cmd")
            else if (c == "cmd") sendClientCommand(ctx, afterFirstWord(ctx, segment)); // the player of a server in this process (callvote, vote)
            else if (c == "callvote" || c == "vote") sendClientCommand(ctx, c + " " + afterFirstWord(ctx, segment)); // client commands (docs/spec/mp-vote.md)
            else if ((c == "say" || c == "say_team") && netClient) netClient->addReliableCommand(c + " " + a1 + (a2.empty() ? "" : " " + a2));
            // "setfromdvar dst src" (console command, ui/options_graphics.cfg) copies the value of src (registered default if unset).
            // TODO(spec): [command not located] exe address of the command and its behaviour for an unknown src.
            else if (c == "setfromdvar") menuEnv.setCvar(a1, menuEnv.getCvar(a2));
            // "exec <file>" runs a shipped cfg (menu onOpen of options_graphics: ui/options_graphics.cfg), one command per line.
            else if (c == "exec" && !a1.empty()) {
                const size_t bindsBefore = input.bindings().size();
                const auto cfg = vfs.read(a1);
                if (cfg) {
                    std::string t(cfg->begin(), cfg->end());
                    for (auto& ch : t) if (ch == '\r' || ch == '\n') ch = ';';
                    ++cfgExecDepth;
                    execText(t);
                    --cfgExecDepth;
                    // The controls reset (ui/options_control_defaults.menu runs default.cfg or default_mp.cfg by ui_multiplayer):
                    // the keys become the one table's defaults, single-player keys plus the multiplayer-only ones (openiw2).
                    std::string f = a1;
                    for (auto& ch : f) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                    if (f == game::ProfileKeys::kSpDefaults || f == game::ProfileKeys::kMpDefaults) profileKeys.setDefaults(input), profileDirty = true;
                }
                log::Event("cfg") << "exec " << a1 << (cfg ? "" : " (not found)") << ": binds " << bindsBefore << " -> " << input.bindings().size(); // docs/logging.md
            }
            // "fade <r> <g> <b> <a> <seconds>" (cgame console command, table 0x56e4d0 -> 0x4a4d60): needs all 5 arguments; only the alpha is
            // kept: the screen fade (the scr_fade state 0xf79a50..5c drawn by 0x4bda70) goes to atoi(a) / 255 from the current alpha over
            // atoi(seconds) * 1000 ms from cg.time, at once when that is 0 (0x4a4ea7). r, g, b are parsed and dropped.
            else if (c == "fade") {
                std::istringstream fa(a1 + " " + a2);
                std::vector<std::string> t;
                for (std::string x; fa >> x;) t.push_back(x);
                if (t.size() >= 5) {
                    const int64_t now = cgNowMs(ctx);
                    screenFade.command(float(std::atoi(t[3].c_str())) * 0.003921568859368563f, int(now), std::atoi(t[4].c_str()) * 1000, now);
                }
            }
            else if (c == "set" || c == "seta" || c == "sets") menuEnv.setCvar(a1, a2);
            // In the multiplayer front end (openiw2 extension, docs/spec/mp-ui.md) "map X" / "devmap X" start the listen server
            // on mp/X, the iw2view multiplayer mode.
            else if ((c == "map" || c == "devmap") && mpFrontEnd && a1.rfind("mp/", 0) != 0)
                pendingLevel = std::make_pair("mp/" + a1, false), pendingPersistent = false;
            else if (c == "map" || c == "spmap" || c == "devmap" || c == "spdevmap") pendingLevel = std::make_pair(a1, false), pendingPersistent = false;
            // nextlevel (console 0x446fa0 / menu command 0x4c8e10 -> 0x4d9f00): `spmap <stored map>` (`spdevmap` with sv_cheats) or,
            // without a stored map, `disconnect`.
            else if (c == "nextlevel") {
                if (world && !world->storedNextMap().empty())
                    pendingLevel = std::make_pair(world->storedNextMap(), false), pendingPersistent = world->storedPersistent();
                else pendingDisconnect = world != nullptr;
            }
            // "openmenu <name>" (console command registered with closemenu, string 0x581368).
            else if (c == "openmenu") menuEnv.open(a1);
            else if (c == "wait") { // the command buffer's wait: the rest of the text runs on the next frame (after a disconnect)
                deferredExec = start <= text.size() ? text.substr(start) : std::string();
                return;
            }
            // Exe commands 0x446860..0x4468c0 (difficultyEasy/Medium/Hard/Fu) call 0x432570 with 0/1/2/3 and then re-apply the skill.
            else if (c == "difficultyeasy") menuEnv.setCvar("g_gameskill", "0");
            else if (c == "difficultymedium") menuEnv.setCvar("g_gameskill", "1");
            else if (c == "difficultyhard") menuEnv.setCvar("g_gameskill", "2");
            else if (c == "difficultyfu") menuEnv.setCvar("g_gameskill", "3");
            else if (c == "disconnect") pendingDisconnect = world != nullptr;
            else if (c == "connect" && !a1.empty()) connectText(a1); // docs/spec/mp-ui.md "Addresses and name lookup"
            else if (c == "quit") std::exit(0);
            // openiw2 (docs/logging.md): Open log folder, the trace dump.
            else if (c == ui::kOpenLogsCommand) {
                const std::filesystem::path d = log::captureActive() ? log::logPath().parent_path() : log::defaultLogDir();
                std::error_code ec;
                std::filesystem::create_directories(d, ec);
                std::string url = "file://";
                for (char ch : d.string()) url += ch == ' ' ? std::string("%20") : std::string(1, ch);
                if (d.empty() || !SDL_OpenURL(url.c_str())) std::cerr << "iw2_openlogs: cannot open the log folder: " << SDL_GetError() << "\n";
            }
            else if (updateCommand(c)) {}
            else if (c == "dumptrace") {
                if (log::dumpTrace("command").empty()) std::cout << "dumptrace: the trace recorder is empty\n";
            }
            // "closemenu name" (console command registered at 0x4c3a80, string 0x58135c) closes that menu; used by difficulty.menu's ui_selected_map.
            else if (c == "closemenu") menuEnv.close(a1);
            // fast_restart (0x451f40 -> 0x451ca0, the routine the server console's 0x808be3e shares): needs a server running in
            // this process. Of the same gametype it restarts the running level in place at the end of the next server frame,
            // the clients stay; otherwise the map loads again (docs/spec/mp.md "Fast restart"). A network client has no server.
            else if (c == "fast_restart") {
                if (netClient || !world) std::cout << "Server is not running.\n";
                else if (!restartInPlace(ctx) && !currentMap.empty()) pendingLevel = std::make_pair(currentMap, false);
            }
            // vid_restart (0x40cd10) / snd_restart (0x40ce30) while a level runs: queue the save internal/<cmd> (type 0, flags 4);
            // once written, "disconnect;<cmd>;loadgame internal/<cmd>" runs (0x44a050). Without a level: the restart itself, which
            // openiw2 does not implement (TODO: renderer / mixer re-init), so it only logs.
            else if (c == "vid_restart" || c == "snd_restart") {
                if (world && !pendingDisconnect) world->queueSave("internal/" + c, "", "", 0, 4);
                else if (c == "vid_restart") presentModeDirty = true; // the renderer part openiw2 restarts: the present mode
                else std::cout << c << ": no subsystem restart in openiw2\n";
            }
            // "loadgame <name>" (exe "You must specify a savegame to load", "Can't find savegame %s") and loadgame_continue
            // (0x447190: the save named by sv_lastSaveGame) load save/<name>.svg (docs/spec/savegame.md section 5).
            else if (c == "loadgame") {
                if (a1.empty()) std::cout << "You must specify a savegame to load\n";
                else pendingLoad = a1;
            } else if (c == "loadgame_continue") {
                const std::string last = menuEnv.getCvar("sv_lastSaveGame");
                if (!last.empty()) pendingLoad = last, continueRestart = !currentMap.empty();
                else if (!currentMap.empty()) pendingLevel = std::make_pair(currentMap, true); // no save yet: restart the level
            }
        }
    };
    [[maybe_unused]] auto& menuLoopHandle = ctx.console.menuLoopHandle = 0;
    menuEnv.startLoop = [&](const std::string& alias) {
        if (menuLoopHandle) mixer.stop(menuLoopHandle);
        float d = 0;
        menuLoopHandle = mixer.play(alias, std::nullopt, &d);
        std::cout << "menu loop " << alias << (menuLoopHandle ? " started\n" : " not started\n");
    };
    menuEnv.stopLoop = [&] { if (menuLoopHandle) mixer.stop(menuLoopHandle); menuLoopHandle = 0; };
    menuEnv.exec = execText;
    // Server console text of a server in this process: the command of a passed vote (docs/spec/mp-vote.md "What the commands
    // do"), which the dedicated server runs on its console (src/net/svconsole.cpp). It runs between two frames of the world.
    [[maybe_unused]] auto& consoleRotate = ctx.console.consoleRotate = false;       // map_rotate: the rotation step below runs once
    [[maybe_unused]] auto& listenBotTarget = ctx.console.listenBotTarget = -1;         // iw2_bots: the bot number to reach, one bot per server frame (-1: reached)
    [[maybe_unused]] auto& listenBotStepMs = ctx.console.listenBotStepMs = -1;
    // uiScript dispatcher (0x4c5b9b..): "Quit" (string 0x580e60) runs the console command "quit" (0x41b0a0 with 0x571858).
    // TODO(spec): [remaining names not walked in 0x4c5b9b] the uiScripts loadControls, loadMissionDifficultyOffset and the profile scripts not handled below (Loadgame and the player-profile scripts are implemented).
    [[maybe_unused]] auto& lastServerRefresh = ctx.console.lastServerRefresh;
    [[maybe_unused]] auto& frontPtr = ctx.console.frontPtr = nullptr; // set once frontStack exists (the scripts select list rows through it)
    uiCvars["com_playerProfile"] = profileName;
    [[maybe_unused]] auto& saveRows = ctx.console.saveRows;
    [[maybe_unused]] auto& saveRowsAt = ctx.console.saveRowsAt = 0;
    [[maybe_unused]] auto& saveDetail = ctx.console.saveDetail;   // UI state +0x41e: detail text of the selected savegame (drawn by textsavegame items)
    [[maybe_unused]] auto& saveSelName = ctx.console.saveSelName;  // UI state +0x31e: entry +0 of the selected savegame (ownerdraw UI_SAVEGAMENAME 262)
    [[maybe_unused]] auto& saveSel = ctx.console.saveSel = -1;         // selected row (ownerdraw UI_SAVEGAME_SHOT 258 reads its image name, entry +8)
    // Savegame directory (docs/debug-flags.md): the app's preference folder whenever the binary runs from the application bundle
    // (Finder or Terminal start), so both see the same saves; a development build keeps its own <main>/save. IW2_SAVE_DIR
    // overrides both. A chosen home (--home, IW2_HOME, the temporary one of a shot) keeps its saves in <home>/save.
    [[maybe_unused]] auto& savePref = ctx.console.savePref = homeChosen ? homeDir : app ? app->pref : std::filesystem::path();
    [[maybe_unused]] auto& binBase = ctx.console.binBase = SDL_GetBasePath();
    if (!homeChosen && !app && binBase && ui::runsInAppBundle(binBase)) {
        if (char* pref = SDL_GetPrefPath("OpenIW2", "OpenIW2")) {
            savePref = pref;
            SDL_free(pref);
        }
    }
    [[maybe_unused]] const auto& saveDir = ctx.console.saveDir = ui::saveDirectory(std::getenv("IW2_SAVE_DIR"), savePref, args[0]);
    // Join a server: from the join list, a favorite, "connect" and +connect (name lookup first, docs/spec/mp-ui.md).
    [[maybe_unused]] auto& pendingConnect = ctx.console.pendingConnect;
}

} // namespace iw2view
