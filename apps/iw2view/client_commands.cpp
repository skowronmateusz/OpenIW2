// iw2view client: server command handling: chat, menu and console commands.
#include "client_state.h"

namespace iw2view {

// End of a level load (0x449340: the first cgame frame 0x402ac0 starts the sounds the level script queued, then cl_paused
// is decided, client state 4): the pause state reaches the mixer before the held voices are released, so a pregame
// keeps them where they started; the next frame then counts from here (0x449340 resets the Com_Frame clock 0x74a92c).
void endLoad(ClientState& ctx) {
    auto& mixer = *ctx.setup.mixer;
    auto& firstFramePending = ctx.setup.firstFramePending;
    auto& traceFramesAfterLoad = ctx.setup.traceFramesAfterLoad;
    auto& world = ctx.setup.world;
    auto& menuEnv = ctx.console.menuEnv;
    mixer.setPaused(menuEnv.getCvar("cl_paused") == "1");
    mixer.setLoading(false);
    traceFramesAfterLoad = 0;
    firstFramePending = true;
    trace(ctx, menuEnv.getCvar("cl_paused") == "1" ? "load ended (pregame, paused)" : "load ended (running)", world ? world->timeMs() : 0); // [server time]
}

void prepareVoteMenus(ClientState& ctx) {
    auto& netClient = ctx.opt.netClient;
    auto& vfs = ctx.session.vfs;
    auto& world = ctx.setup.world;
    auto& menuEnv = ctx.console.menuEnv;
    auto& mpSetup = ctx.console.mpSetup;
    auto& voteMapRow = ctx.commands.voteMapRow;
    std::string gt, map;
    if (netClient) {
        const auto cs = netClient->configstrings.find(0);
        if (cs != netClient->configstrings.end()) gt = net::infoValueForKey(cs->second, "g_gametype"), map = net::infoValueForKey(cs->second, "mapname");
    } else if (world && world->multiplayer()) {
        gt = world->mpState().gametype;
        map = menuEnv.getCvar("mapname");
    }
    voteMapRow = mpSetup.prepareVoteLists(vfs, gt, map, menuEnv.getCvar, menuEnv.setCvar);
    const bool server = world && world->multiplayer() && !netClient;
    ui::voteext::initCvars(menuEnv.getCvar, menuEnv.setCvar, server ? world->mpBotCount() : -1, server ? world->mpBotSkillNow() : -1);
}

// Server commands popupopen <index> [1] / popupclose (0x4a7094): the menu file is "ui/scriptmenus/<name>.menu" (0x4c3ad0).
// The "1" (openmenunomouse) variant would keep the cursor hidden; here the cursor is always shown. No shipped script calls
// openmenunomouse (every .gsc of the game files was searched), so that path is unreachable and left as is.
// Chat server commands (switch 0x4d1bb8): `h` unless cg_teamChatsOnly, `i` always; localized (0x4ab700), cut and cleaned
// (0x4d1550), added to the chat lines (0x4d0e10, cg_chatHeight / cg_chatTime) and printed to the console.
int cvarInt(ClientState& ctx, const char* n, int def) {
    auto& menuEnv = ctx.console.menuEnv;
    const std::string v = menuEnv.getCvar(n); return v.empty() ? def : std::atoi(v.c_str());
}

void chatCommand(ClientState& ctx, const std::string& name, const std::string& arg) {
    auto& chatBuffer = ctx.setup.chatBuffer;
    auto& chatHistory = ctx.setup.chatHistory;
    auto& loc = ctx.items.loc;
    if (name == "h" && cvarInt(ctx, "cg_teamChatsOnly", 0) != 0) return;
    const std::string text = game::mpChatReceived(game::localizeTextMessage(arg, [&](const std::string& k) { return loc.find(k); }));
    chatBuffer.add(text, cgNowMs(ctx), cvarInt(ctx, "cg_chatHeight", 8), cvarInt(ctx, "cg_chatTime", 12000));
    chatHistory.add(text);
    std::cout << "[chat] " << game::mpCleanString(text) << "\n";
}

void menuCommand(ClientState& ctx, const std::string& name, const std::string& arg) {
    auto& netClient = ctx.opt.netClient;
    auto& world = ctx.setup.world;
    auto& scriptMenus = *ctx.console.scriptMenus;
    auto& menuMx = ctx.console.menuMx;
    auto& menuMy = ctx.console.menuMy;
    auto& frontStack = *ctx.frontend.frontStack;
    if (name == "popupclose") {
        if (const ui::Menu* t = frontStack.top()) {
            if (netClient) log::Event("menu") << "server close " << t->name;
            frontStack.close(t->name);
        }
        return;
    }
    const int idx = std::atoi(arg.c_str());
    if (!world || idx < 0) return;
    std::string menuName;
    if (netClient) { // network game: the server's precache slot, from its menu configstrings (net.md section 10)
        const auto cs = netClient->configstrings.find(netgame::kMenuConfigstrings + idx);
        if (cs != netClient->configstrings.end()) menuName = cs->second;
    } else if (size_t(idx) < world->menuNames().size()) menuName = world->menuNames()[size_t(idx)];
    if (menuName.empty()) return;
    if (world->multiplayer() && ui::menuIsHidden(menuName)) return; // a hidden entry (src/ui/menuhide.h): the server's request is ignored
    if (world->multiplayer() && lowerAscii(ctx, menuName) == "callvote") prepareVoteMenus(ctx); // docs/spec/mp-vote.md "Menus"
    // The MP client loads them from "ui_mp/scriptmenus/" (0x5326d0).
    if (!scriptMenus.find(menuName)) scriptMenus.loadFile(std::string(world->multiplayer() ? "ui_mp" : "ui") + "/scriptmenus/" + menuName + ".menu");
    menuMx = 320.0f, menuMy = 240.0f;
    if (!frontStack.open(menuName)) std::cerr << "warning: script menu " << menuName << " not found\n";
    else if (netClient) log::Event("menu") << "server open " << menuName;
}

// MP togglemenu (client 0x4107b0, also ESC in a running level): every menu is closed (0x53adc0), then the script main
// menu the server named with setClientCvar g_scriptMainMenu (the client keeps it in its own buffer, 0x4d1b3e) opens;
// when it is not a loaded menu, "main". It does not look at the open menus first. The MP game is not paused by it.
void mpToggleMenu(ClientState& ctx) {
    auto& scriptMenus = *ctx.console.scriptMenus;
    auto& menuMx = ctx.console.menuMx;
    auto& menuMy = ctx.console.menuMy;
    auto& menuEnv = ctx.console.menuEnv;
    auto& frontStack = *ctx.frontend.frontStack;
    frontStack.closeAll();
    menuMx = 320.0f, menuMy = 240.0f;
    // menuEnv.getCvar: the local server's setClientCvar, or on a network client the "v" server command (menuEnv.setCvar).
    const std::string sm = menuEnv.getCvar("g_scriptMainMenu");
    if (!sm.empty() && !scriptMenus.find(sm)) scriptMenus.loadFile("ui_mp/scriptmenus/" + sm + ".menu");
    frontStack.open(ui::toggleMenuTarget(sm, !sm.empty() && scriptMenus.find(sm)));
}

// Bound console commands of the MP bindings (togglemenu, openscriptmenu <menu> <response>).
void runConsoleCommands(ClientState& ctx) {
    auto& netClient = ctx.opt.netClient;
    auto& input = ctx.setup.input;
    auto& world = ctx.setup.world;
    auto& chatHistory = ctx.setup.chatHistory;
    auto& chatField = ctx.setup.chatField;
    auto& scriptMenus = *ctx.console.scriptMenus;
    auto& menuEnv = ctx.console.menuEnv;
    auto& execText = ctx.console.execText;
    auto& frontStack = *ctx.frontend.frontStack;
    for (const std::string& line : input.takeConsoleCommands()) {
        std::istringstream in(line);
        std::string c, menu, response;
        in >> c >> menu >> response;
        for (auto& ch : c) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if (c == "dumptrace") { execText(c); continue; } // openiw2, docs/logging.md: in any game
        if (!world || !world->multiplayer()) continue;
        if (c == "togglemenu") mpToggleMenu(ctx);
        else if (c == "vote" || c == "callvote") sendClientCommand(ctx, line); // F1 / F2 by default (docs/spec/mp-vote.md "Client")
        // chatmodepublic / chatmodeteam (0x4039d0 / 0x403a20): clear the field, set its kind, toggle the message catcher.
        else if (c == "chatmodepublic" || c == "chatmodeteam") {
            chatField.team = c == "chatmodeteam";
            chatField.text.clear();
            chatField.open = !chatField.open;
            chatHistory.resetScroll();
        }
        // mp_QuickMessage (0x4c1680): the UI menu "quickmessage" (ui_mp/wm_quickmessage.menu, listed in ui_mp/ingame.txt), only
        // with the local player's pm_flags 0x800000 (playing or dead and not following, 0x501068). The port loads the menu
        // and its three script menus on first use.
        else if (c == "mp_quickmessage") {
            // A network client has no script state: the gate reads the server's player state (snapshot), a local
            // server the session state of its own client.
            bool allowed = false;
            if (netClient) {
                if (const net::ClientSnapshot* qs = netClient->latest()) {
                    const netgame::PsFields qf = netgame::readPs(qs->ps);
                    allowed = game::mpQuickMessageAllowedPs(qf.pmFlags, qf.pmType);
                }
            } else {
                allowed = game::mpQuickMessageAllowedSession(world->mpSessionState(world->mpLocalClient()));
            }
            if (allowed && frontStack.empty()) {
                if (!scriptMenus.find("quickmessage")) scriptMenus.loadFile("ui_mp/wm_quickmessage.menu");
                for (const char* m : {"quickcommands", "quickstatements", "quickresponses"})
                    if (!scriptMenus.find(m)) scriptMenus.loadFile(std::string("ui_mp/scriptmenus/") + m + ".menu");
                frontStack.open("quickmessage");
            }
        }
        else if (c == "openscriptmenu") {
            if (response.empty()) std::cout << "USAGE: openscriptmenu <parent menu name> <script menu response>\n";
            // A network client: the pair goes to the server as "mr" like a menu's own response (the local world
            // does not run the gametype); the menu is matched case-insensitively among the server's precached menus.
            else if (netClient) menuEnv.scriptMenuResponse(menu, response);
            else world->mpOpenScriptMenu(menu, response);
        }
    }
}

void setupCommands(ClientState& ctx) {
    auto& shot = ctx.opt.shot;
    auto& netClient = ctx.opt.netClient;
    auto& world = ctx.setup.world;
    auto& scriptMenus = *ctx.console.scriptMenus;
    auto& menuEnv = ctx.console.menuEnv;
    auto& mpFrontEnd = ctx.console.mpFrontEnd;
    auto& frontStack = *ctx.frontend.frontStack;
    { // the UI loads ui/menus.txt at start regardless of a level (the in-level ESC opens "main" as the pause menu)
        scriptMenus.loadList("ui/menus.txt");
        scriptMenus.loadList("ui/ingame.txt"); // pregame, victoryscreen (exe 0x581314 list)
        for (const auto& e : scriptMenus.errors()) std::cerr << "menu: " << e << "\n";
        for (const auto& e : scriptMenus.warnings()) if (e.rfind("menu file not found: ", 0) == 0) std::cerr << "WARNING: " << e << "\n";
        ui::addOpenIw2Options(scriptMenus, mpFrontEnd || netClient || (world && world->multiplayer())); // the OpenIW2 options page
        if (!(mpFrontEnd || netClient || (world && world->multiplayer()))) ui::addMultiplayerSwitchWarning(scriptMenus);
    }
    // A level started from the command line ends its load the same way (0x449a2c): "pregame" unless ui_autoContinue (not for --shot).
    // Not in MP: the MP game has no pause and opens its own script menus.
    if (world && !world->multiplayer() && shot.empty() && std::atoi(menuEnv.getCvar("ui_autoContinue").c_str()) == 0) {
        menuEnv.setCvar("cl_paused", "1");
        frontStack.open("pregame");
    }
    endLoad(ctx);
    // The vote menus' lists when `callvote` opens (docs/spec/mp-vote.md "Menus", an openiw2 deviation: the original fills the
    // map lists only from the create-server screen): the server's gametype and map pick the gametype row and the selected
    // map; openiw2's own vote menus start at the server's bot number and skill when this process runs the server.
    [[maybe_unused]] auto& voteMapRow = ctx.commands.voteMapRow = 0;
    // A vote menu's list starts on the row its cvar names (the running map, the first player).
    {
        const auto baseOpen = menuEnv.open;
        menuEnv.open = [&, baseOpen](const std::string& n) {
            baseOpen(n);
            const std::string l = lowerAscii(ctx, n);
            if (l == "changemap" || l == "changegametype") frontStack.setFeederSelection(ui::MpServerSetup::kFeederAllMaps, voteMapRow);
            else if (l == "kickplayer") frontStack.setFeederSelection(ui::kFeederPlayerList, 0);
        };
    }
    [[maybe_unused]] auto& mantleHint = ctx.commands.mantleHint = false;
    [[maybe_unused]] auto& hudAimSpread = ctx.commands.hudAimSpread = 255.0f;
    [[maybe_unused]] auto& hudViewHeight = ctx.commands.hudViewHeight = 60.0f; // ps+0x5b0 and the view height for the crosshair
    [[maybe_unused]] auto& aimSpreadBeforeCmd = ctx.commands.aimSpreadBeforeCmd = 255.0f;
    [[maybe_unused]] auto& netKick = ctx.commands.netKick; // the last command's view kick
    [[maybe_unused]] auto& drawnGunAim = ctx.commands.drawnGunAim;     // the pose stored by the last drawn frame (cgame 0x4b6d40), for the next command
    [[maybe_unused]] auto& gunAimDelay = ctx.commands.gunAimDelay; // the staleness of that pose for a shot (docs/spec/weapons.md)
    [[maybe_unused]] auto& damageIcons = ctx.commands.damageIcons;
    [[maybe_unused]] auto& lastDamageEvent = ctx.commands.lastDamageEvent = 0;
}

} // namespace iw2view
