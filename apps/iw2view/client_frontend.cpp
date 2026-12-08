// iw2view client: the front end: UI scripts, feeders, owner draw, the front-end transitions.
#include "client_state.h"

namespace iw2view {

bool mpMenus(ClientState& ctx) {
    auto& world = ctx.setup.world;
    auto& mpFrontEnd = ctx.console.mpFrontEnd;
    return mpFrontEnd || (world && world->multiplayer());
}

// Savegame list (FEEDER_SAVEGAMES 0x10): save/*.svg whose header is listable, newest first (0x4c44a0).
// The level name / time / health / difficulty columns come from the decoded header (ui::saveHeaderInfo, ui::saveSortKey).
void refreshSaves(ClientState& ctx) {
    auto& menuEnv = ctx.console.menuEnv;
    auto& saveRows = ctx.console.saveRows;
    auto& saveRowsAt = ctx.console.saveRowsAt;
    const auto& saveDir = ctx.console.saveDir;
    if (saveRowsAt && SDL_GetTicksNS() - saveRowsAt < 1000000000ull) return;
    saveRowsAt = SDL_GetTicksNS() | 1;
    saveRows.clear();
    std::error_code ec;
    // save/*.svg and, with ui_savegameListAutosave set, save/autosave/*.svg listed as "autosave/<name>" (entry +0 is "%s/%s"
    // of directory and name for a sub directory, 0x4c44a0). TODO(spec): [walk not read] the exe's directory walk and the toggle's exact test.
    std::vector<std::pair<std::filesystem::path, std::string>> files;
    for (const auto& de : std::filesystem::directory_iterator(saveDir, ec)) files.emplace_back(de.path(), "");
    if (menuEnv.getCvar("ui_savegameListAutosave") != "" && menuEnv.getCvar("ui_savegameListAutosave") != "0")
        for (const auto& de : std::filesystem::directory_iterator(saveDir / "autosave", ec)) files.emplace_back(de.path(), "autosave/");
    for (const auto& [path, prefix] : files) {
        if (path.extension() != ".svg") continue;
        const std::filesystem::directory_entry de(path);
        std::ifstream f(de.path(), std::ios::binary);
        std::vector<uint8_t> hdr(ui::kSaveHeaderSize);
        f.read(reinterpret_cast<char*>(hdr.data()), std::streamsize(hdr.size()));
        if (size_t(f.gcount()) != hdr.size() || !ui::saveHeaderListable(hdr)) continue;
        SaveRow r;
        r.name = prefix + de.path().stem().string();
        if (!ui::saveSortKey(hdr, r.key) || !ui::saveHeaderInfo(hdr, r.info)) continue;
        size_t at = saveRows.size();
        for (size_t i = 0; i < saveRows.size(); ++i)
            if (ui::saveListBefore(r.key, saveRows[i].key)) { at = i; break; }
        saveRows.insert(saveRows.begin() + std::ptrdiff_t(at), r);
        if (saveRows.size() >= ui::kSaveListMax) break;
    }
}

net::BrowserFilter readBrowserFilter(ClientState& ctx) {
    auto& menuEnv = ctx.console.menuEnv;
    auto& mpSetup = ctx.console.mpSetup;
    net::BrowserFilter f;
    const auto i = [&](const char* k) { return std::atoi(menuEnv.getCvar(k).c_str()); };
    f.showFull = i("ui_browserShowFull"), f.showEmpty = i("ui_browserShowEmpty"), f.showPassword = i("ui_browserShowPassword");
    f.showNoPassword = i("ui_browserShowNoPassword"), f.showPure = i("ui_browserShowPure"), f.showDedicated = i("ui_browserShowDedicated");
    f.mod = i("ui_browserMod"), f.friendlyFire = i("ui_browserFriendlyfire"), f.killcam = i("ui_browserKillcam"), f.punkBuster = i("ui_browserShowPunkBuster");
    const int g = i("ui_joinGametype");
    if (g > 0 && size_t(g - 1) < mpSetup.gametypes().size()) f.gametype = mpSetup.gametypes()[size_t(g - 1)].name;
    return f;
}

iw2::ui::MpLoadScreenText browserText(ClientState& ctx, const std::string& gt, const std::string& map) {
    auto& vfs = ctx.session.vfs;
    auto& browserTextCache = ctx.frontend.browserTextCache;
    const std::string k = gt + "/" + map;
    auto it = browserTextCache.find(k);
    if (it == browserTextCache.end()) it = browserTextCache.emplace(k, ui::mpLoadScreenText(vfs, gt, map)).first;
    return it->second;
}

// Multiplayer / single player menu set (openiw2 extension, docs/spec/mp-ui.md), applied outside of any running menu script.
void applyFrontEnd(ClientState& ctx) {
    auto& vfs = ctx.session.vfs;
    auto& scriptMenus = *ctx.console.scriptMenus;
    auto& menuEnv = ctx.console.menuEnv;
    auto& mpFrontEnd = ctx.console.mpFrontEnd;
    auto& pendingFrontEnd = ctx.console.pendingFrontEnd;
    auto& mpSetup = ctx.console.mpSetup;
    auto& frontStack = *ctx.frontend.frontStack;
    if (!pendingFrontEnd) return;
    mpFrontEnd = *pendingFrontEnd;
    pendingFrontEnd.reset();
    frontStack.reset();
    scriptMenus.clear();
    if (mpFrontEnd) {
        scriptMenus.loadList("ui_mp/menus.txt"); // the MP UI's menu list (MP exe 0x538109)
        scriptMenus.parseSource(ui::mpext::menuSource(), "openiw2/createserver_ext.menu");
        for (const auto& e : mpSetup.loadGametypes(vfs)) std::cout << e << "\n";
    } else {
        scriptMenus.loadList("ui/menus.txt");
        scriptMenus.loadList("ui/ingame.txt");
    }
    ui::addOpenIw2Options(scriptMenus, mpFrontEnd); // the OpenIW2 options page (no cheats row in the multiplayer menus)
    if (!mpFrontEnd) ui::addMultiplayerSwitchWarning(scriptMenus); // multi_popmenu: the game in progress ends
    for (const auto& e : scriptMenus.errors()) std::cerr << "menu: " << e << "\n";
    for (const auto& e : scriptMenus.warnings()) if (e.rfind("menu file not found: ", 0) == 0) std::cerr << "WARNING: " << e << "\n";
    menuEnv.setCvar("ui_multiplayer", mpFrontEnd ? "1" : "0");
    frontStack.open("main");
}

// The error dialog of a network disconnect (docs/spec/net.md section 14, 0x4320d0): com_errorTitle /
// com_errorMessage, then error_popmenu over the MP main menu, once no level is up.
void showNetError(ClientState& ctx) {
    auto& netError = ctx.opt.netError;
    auto& world = ctx.setup.world;
    auto& loc = ctx.items.loc;
    auto& pendingLevel = ctx.console.pendingLevel;
    auto& menuEnv = ctx.console.menuEnv;
    auto& mpFrontEnd = ctx.console.mpFrontEnd;
    auto& pendingFrontEnd = ctx.console.pendingFrontEnd;
    auto& frontStack = *ctx.frontend.frontStack;
    if (!netError || world || pendingLevel) return;
    const auto find = [&](const std::string& k) { return loc.find(k); };
    menuEnv.setCvar("com_errorTitle", game::localizeTextMessage("\x14" + netError->titleKey, find));
    menuEnv.setCvar("com_errorMessage", game::localizeTextMessage(netError->message, find));
    std::cout << "error dialog: " << menuEnv.getCvar("com_errorTitle") << ": " << menuEnv.getCvar("com_errorMessage") << "\n";
    const bool toMp = netError->multiplayer;
    netError.reset();
    if (!mpFrontEnd && toMp) pendingFrontEnd = true;
    applyFrontEnd(ctx);
    frontStack.errorKeepsScreen(false);
    frontStack.closeAll();
    frontStack.open("main");
    frontStack.open("error_popmenu");
}

// Extra debug tokens shared by IW2_MENU_KEYS / IW2_SHOT_KEYS (docs/debug-flags.md): text:abc, bs, del, home, end, ins, pgup, pgdn,
// tab, wheelup, wheeldown, dbl:X/Y, ms:N (advance the UI clock), uiscript:name.
bool menuExtraToken(ClientState& ctx, const std::string& k) {
    auto& menuMx = ctx.console.menuMx;
    auto& menuMy = ctx.console.menuMy;
    auto& menuEnv = ctx.console.menuEnv;
    auto& frontStack = *ctx.frontend.frontStack;
    using K = ui::MenuStack::Key;
    static const std::map<std::string, K> keys = {{"bs", K::Backspace}, {"del", K::Delete}, {"home", K::Home}, {"end", K::End}, {"ins", K::Insert},
        {"pgup", K::PageUp}, {"pgdn", K::PageDown}, {"tab", K::Tab}, {"wheelup", K::WheelUp}, {"wheeldown", K::WheelDown}};
    if (const auto it = keys.find(k); it != keys.end()) { frontStack.key(it->second); return true; }
    if (k.rfind("text:", 0) == 0) { frontStack.textInput(k.substr(5)); return true; }
    if (k.rfind("dbl:", 0) == 0) {
        const size_t sl = k.find('/');
        menuMx = float(std::atof(k.substr(4, sl - 4).c_str())), menuMy = float(std::atof(k.substr(sl + 1).c_str()));
        frontStack.mouseMove(menuMx, menuMy);
        for (int i = 0; i < 2; ++i) { frontStack.tick(int(SDL_GetTicks())); frontStack.click(menuMx, menuMy); frontStack.release(); }
        return true;
    }
    if (k.rfind("uiscript:", 0) == 0) { std::string n = k.substr(9); for (auto& ch : n) ch = char(std::tolower(static_cast<unsigned char>(ch))); menuEnv.uiScript(n, ui::Command{}); return true; }
    return false;
}

void setupFrontEnd(ClientState& ctx) {
    auto& netClient = ctx.opt.netClient;
    auto& lanBrowser = ctx.opt.lanBrowser;
    auto& vfs = ctx.session.vfs;
    auto& input = ctx.setup.input;
    auto& profileKeys = ctx.setup.profileKeys;
    auto& uiCvars = ctx.setup.uiCvars;
    const auto& playersDir = ctx.setup.playersDir;
    auto& profileName = ctx.setup.profileName;
    auto& profileCfg = ctx.setup.profileCfg;
    auto& profiles = *ctx.setup.profiles;
    auto& mpMenuBots = ctx.setup.mpMenuBots;
    auto& dedicatedStart = ctx.setup.dedicatedStart;
    auto& world = ctx.setup.world;
    auto& listenWanted = ctx.setup.listenWanted;
    auto& loc = ctx.items.loc;
    const auto& logCodePage = ctx.console.logCodePage;
    auto& scriptMenus = *ctx.console.scriptMenus;
    auto& pendingDisconnect = ctx.console.pendingDisconnect;
    auto& menuEnv = ctx.console.menuEnv;
    auto& pendingFrontEnd = ctx.console.pendingFrontEnd;
    auto& mpSetup = ctx.console.mpSetup;
    auto& connectText = ctx.console.connectText;
    auto& execText = ctx.console.execText;
    auto& lastServerRefresh = ctx.console.lastServerRefresh;
    auto& frontPtr = ctx.console.frontPtr;
    auto& saveRows = ctx.console.saveRows;
    auto& saveRowsAt = ctx.console.saveRowsAt;
    auto& saveDetail = ctx.console.saveDetail;
    auto& saveSelName = ctx.console.saveSelName;
    auto& saveSel = ctx.console.saveSel;
    const auto& saveDir = ctx.console.saveDir;
    auto& favorites = ctx.join.favorites;
    [[maybe_unused]] auto& votePlayers = ctx.frontend.votePlayers; // FEEDER_PLAYER_LIST of the kick menu (docs/spec/mp-vote.md "Menus")
    menuEnv.uiScript = [&](const std::string& name, const ui::Command& cmd) {
        (void)cmd;
        // The vote menus' scripts (docs/spec/mp-vote.md "Menus"; MP 0x535364..0x535437, 0x535b87..0x535c1b): each runs a
        // callvote line. The iw2Vote* ones belong to openiw2's own vote menus.
        if (name == "votemap" || name == "votetypemap" || name == "votegame" || name == "votekick" || name == "votetempban" || name.rfind("iw2vote", 0) == 0) {
            std::string line;
            if (name == "votemap") line = mpSetup.voteMapCommand(menuEnv.getCvar);
            else if (name == "votetypemap") line = mpSetup.voteTypeMapCommand(menuEnv.getCvar);
            else if (name == "votegame") line = mpSetup.voteGameCommand(menuEnv.getCvar);
            else if (name == "votekick" || name == "votetempban") line = votePlayers.kickCommand(name == "votetempban");
            else if (name == "iw2votebots") line = ui::voteext::botsCommand(menuEnv.getCvar);
            else if (name == "iw2votebotskill") line = ui::voteext::botSkillCommand(menuEnv.getCvar);
            else if (name == "iw2voteweapon") line = ui::voteext::weaponCommand(menuEnv.getCvar);
            else if (name == "iw2votebotsminus5") ui::voteext::stepBots(-5, menuEnv.getCvar, menuEnv.setCvar);
            else if (name == "iw2votebotsplus5") ui::voteext::stepBots(5, menuEnv.getCvar, menuEnv.setCvar);
            if (!line.empty()) sendClientCommand(ctx, line);
            return;
        }
        if (name == "quit") execText("quit");
        else if (name == "startmultiplayer") { // SP ui/main.menu (multi_popmenu): see mpFrontEnd
            // openiw2 behavior (docs/spec/mp-ui.md "From the single-player menu"): a running single-player game ends
            // first; the popup warned of it
            // (ui::addMultiplayerSwitchWarning). The disconnect runs before the menu set changes, in the same frame.
            if (ui::spGameEndsOnMultiplayer(world != nullptr, world && world->multiplayer(), netClient != nullptr)) {
                std::cout << "multiplayer: the single player game ends\n";
                log::Event("ui") << "switch to multiplayer: the single player game ends";
                pendingDisconnect = true;
            }
            pendingFrontEnd = true;
        }
        else if (name == "startsingleplayer") pendingFrontEnd = false; // MP ui_mp/single_player.menu
        // loadArenas (MP exe 0x5352ce): arenas, gametype from g_gametype, the map filter, row 0 of FEEDER_ALLMAPS. The
        // extension panel opens with it (createserver's onOpen runs loadArenas).
        // Join-server list (ui_mp/joinserver.menu; uiScript dispatch MP 0x53588c): RefreshServers broadcasts getinfo
        // (docs/spec/net.md section 12), JoinServer connects to the selected row and loads its map as a network client.
        else if (name == "refreshservers" || name == "refreshfilter" || name == "updatefilter") {
            // UpdateFilter (the join screen's onOpen) refreshes the local source; openiw2 also asks the favorites, which have no
            // stored answers here (docs/spec/mp-ui.md "Join server").
            const int source = std::atoi(menuEnv.getCvar("ui_netSource").c_str());
            if (name != "updatefilter" || source == net::kSourceLocal || source == net::kSourceFavorites) refreshBrowser(ctx);
            else lanBrowser.select(-1);
        }
        else if (name == "joinserver") {
            const net::LanServer* row = lanBrowser.rowServer(lanBrowser.selected >= 0 ? lanBrowser.selected : 0);
            if (!row) return;
            if (row->favorite && row->address.ip == 0) connectText(row->addressText); // its name was not looked up yet
            else joinAddress(ctx, row->address);
        }
        else if (name == "serversort") {
            if (cmd.size() > 2) lanBrowser.sortBy(std::atoi(cmd[2].c_str()));
        }
        else if (name == "closejoin" || name == "stoprefresh") {} // the refresh is over within its timeout (kRefreshMs)
        else if (name == "serverstatus") lanBrowser.queryStatus(netNowMs());
        else if (name == "addfavorite" || name == "createfavorite") {
            const bool create = name == "createfavorite";
            const int source = std::atoi(menuEnv.getCvar("ui_netSource").c_str());
            if (create != (source == net::kSourceFavorites)) return; // the dispatcher's source test (MP 0x534d60)
            std::string nm, ad;
            if (create) nm = menuEnv.getCvar("ui_favoriteName"), ad = menuEnv.getCvar("ui_favoriteAddress");
            else if (const net::LanServer* r = lanBrowser.rowServer(lanBrowser.selected >= 0 ? lanBrowser.selected : 0)) nm = r->hostname(), ad = r->address.toString();
            menuEnv.setCvar("ui_favorite_message", net::favoriteMessage(favorites, nm.substr(0, 31), ad.substr(0, 31), net::kDefaultPort));
            saveFavorites(ctx);
            if (create) refreshBrowser(ctx);
        }
        else if (name == "deletefavorite") {
            if (std::atoi(menuEnv.getCvar("ui_netSource").c_str()) != net::kSourceFavorites) return;
            if (const net::LanServer* r = lanBrowser.rowServer(lanBrowser.selected)) {
                const std::string ad = r->addressText;
                favorites.remove(ad);
                saveFavorites(ctx);
                refreshBrowser(ctx);
            }
        }
        else if (name == "clearerror") menuEnv.setCvar("com_errorMessage", ""); // error_popmenu onClose (docs/spec/net.md section 14)
        else if (name == "loadarenas") {
            const auto get = menuEnv.getCvar;
            const auto set = menuEnv.setCvar;
            const int mapRow = mpSetup.loadArenas(vfs, get, set); // the row of the map chosen earlier, else 0
            if (frontPtr) frontPtr->setFeederSelection(ui::MpServerSetup::kFeederAllMaps, mapRow);
            ui::mpext::initDefaults(get, set);
            menuEnv.open("iw2_createserver_extbutton");
        }
        // StartServer (MP exe 0x534d93): cvars and "wait ; wait ; map <map>"; the extension adds the weapon classes and bots.
        else if (name == "startserver") {
            // The weapon panel's list must leave every nation a weapon to choose (a player without one cannot join): refused
            // with a message instead of starting a server nobody can join (docs/spec/mp-ui.md "Weapon classes").
            {
                game::MpWeaponSelection sel;
                const std::string list = ui::mpext::weaponList(menuEnv.getCvar);
                if (!game::mpParseWeaponList(list, sel).empty()) {
                    const bool noClass = [&] {
                        for (const auto& c : ui::mpext::weaponClasses())
                            if (std::string(c.id) != "grenades" && list.find(c.id) != std::string::npos) return false;
                        return true;
                    }();
                    const auto find = [&](const std::string& k) { return loc.find(k); };
                    menuEnv.setCvar("com_errorTitle", game::localizeTextMessage("\x14MENU_ERROR", find));
                    const std::string* msg = loc.find(noClass ? "IW2_ERR_NO_WEAPON" : "IW2_ERR_NATION_WEAPON");
                    menuEnv.setCvar("com_errorMessage", msg ? *msg : list);
                    std::cout << "start server refused: weapon classes '" << list << "'\n";
                    if (frontPtr) frontPtr->errorKeepsScreen(true);
                    menuEnv.open("error_popmenu");
                    return;
                }
            }
            const std::string cmd = mpSetup.startServer(menuEnv.getCvar, menuEnv.setCvar);
            if (cmd.empty()) return;
            // A server started from the menu takes LAN clients, as the original's listen server does (docs/spec/net.md section 11);
            // IW2_LISTEN=0 turns the listen server off.
            listenWanted = ui::menuStartListens(std::getenv("IW2_LISTEN"));
            ui::mpext::applyWeaponClasses(menuEnv.getCvar, menuEnv.setCvar);
            // The dedicated choice (dvar "dedicated" 1 LAN / 2 internet; MP 0x434dc0 -> CL_Shutdown 0x4116d0): no local game;
            // the window closes and the process becomes the server (docs/spec/mp-ui.md "Dedicated start").
            if (netgame::menuStartIsDedicated(menuEnv.getCvar("dedicated"))) {
                auto menuCvars = uiCvars;
                for (const char* k : {"sv_hostname", "sv_maxclients", "g_password", "g_gametype"}) menuCvars[k] = menuEnv.getCvar(k);
                const char* lp = std::getenv("IW2_LISTEN_PORT");
                const std::string np = menuEnv.getCvar("net_port");
                dedicatedStart = netgame::dedicatedFromMenu(menuCvars, cmd, ui::mpext::botCount(menuEnv.getCvar),
                                                            ui::mpext::botSkill(menuEnv.getCvar),
                                                            lp ? std::atoi(lp) : !np.empty() ? std::atoi(np.c_str()) : 28960);
                std::cout << "dedicated server: " << dedicatedStart->gametype << ", " << dedicatedStart->map << "  bots "
                          << dedicatedStart->bots << " skill " << dedicatedStart->botSkill << "\n";
                return; // the main loop ends at its next turn
            }
            mpMenuBots = std::make_pair(ui::mpext::botCount(menuEnv.getCvar), ui::mpext::botSkill(menuEnv.getCvar));
            std::cout << "start server: " << menuEnv.getCvar("g_gametype") << ", " << cmd.substr(cmd.rfind(' ') + 1) << "  bots "
                      << mpMenuBots->first << " skill " << mpMenuBots->second << "\n";
            execText(cmd);
        }
        // "playerstart" (0x4c5ab3 -> 0x4c54c0): cl_paused 0, console "fade 0 0 0 0 3" (0x581044), close every menu.
        else if (name == "playerstart") { menuEnv.setCvar("cl_paused", "0"); execText("fade 0 0 0 0 3"); if (frontPtr) frontPtr->closeAll(); }
        // "Loadgame" uiScript: "loadgame %s" of ui_savegame (0x580f98 / 0x580fa8).
        else if (name == "loadgame") { const std::string sv = menuEnv.getCvar("ui_savegame"); if (!sv.empty()) execText("loadgame " + sv); }
        // "DelSavegame": deletes save/<ui_savegame>.svg ("Deleted savegame: %s.svg" / "Unable to delete savegame: %s.svg", 0x5812d0 / 0x5812a0).
        else if (name == "delsavegame") {
            const std::string sv = menuEnv.getCvar("ui_savegame");
            std::error_code ec;
            if (!sv.empty() && std::filesystem::remove(saveDir / (sv + ".svg"), ec)) std::cout << "Deleted savegame: " << sv << ".svg\n";
            else std::cout << "Unable to delete savegame: " << sv << ".svg\n";
            saveRowsAt = 0;
        }
        // Profile scripts (exe 0x4c4b80 addPlayerProfiles, 0x4c5a06 sortPlayerProfiles, 0x4c4a70 selectActive, 0x4c4d20 create,
        // 0x4c4e50 delete); details in src/ui/profilelist.h.
        else if (name == "addplayerprofiles") { profiles.refresh(); profileCountChanged(ctx); selectProfileRow(ctx, 0); }
        else if (name == "sortplayerprofiles") { profiles.toggleSort(); selectProfileRow(ctx, 0); }
        else if (name == "selectactiveplayerprofile") selectProfileRow(ctx, std::max(0, profiles.rowOf(menuEnv.getCvar("com_playerProfile"))));
        else if (name == "createplayerprofile") {
            const std::string nm = menuEnv.getCvar("ui_playerProfileNameNew");
            int row = 0;
            if (nm.empty()) return;
            const auto r = profiles.create(nm, row);
            uiCvars["ui_playerProfileNameNew"] = "";
            if (r == ui::ProfileList::Create::TooMany) menuEnv.open("profile_create_too_many_popmenu");
            else if (r == ui::ProfileList::Create::Exists) menuEnv.open("profile_exists_popmenu");
            else if (r == ui::ProfileList::Create::Failed) menuEnv.open("profile_create_fail_popmenu");
            else if (r == ui::ProfileList::Create::Ok) { profileCountChanged(ctx); selectProfileRow(ctx, row); }
        } else if (name == "deleteplayerprofile") {
            const std::string sel = menuEnv.getCvar("ui_playerProfileSelected");
            int row = 0;
            if (!profiles.remove(sel, row)) menuEnv.open("profile_delete_fail_popmenu");
            profileCountChanged(ctx);
            if (!profiles.exists(sel) && menuEnv.getCvar("com_playerProfile") == sel) uiCvars["com_playerProfile"] = "";
            selectProfileRow(ctx, row);
        } else if (name == "loadplayerprofile") {
            // loadPlayerProfile (0x4c4f10 -> 0x4274a0, docs/spec/savegame.md section 4): nothing for an empty selection, the
            // active profile (case-insensitive) or a profile that does not exist; else players/active.txt, `disconnect`, dvar
            // reset, the profile's config.cfg, and snd_restart only when a dvar's current value differs from its latched one.
            // openiw2 has no latched dvars, so that condition never holds and no snd_restart is issued (no vid_restart either).
            const std::string sel = menuEnv.getCvar("ui_playerProfileSelected");
            if (sel.empty() || !profiles.exists(sel)) return;
            if (strcasecmp(sel.c_str(), profileName.c_str()) == 0) return;
            if (world) pendingDisconnect = true; // console "disconnect" (0x42750e)
            saveProfileCfg(ctx);
            profileName = sel;
            profileCfg = playersDir / profileName / "config.cfg";
            std::error_code ec;
            std::filesystem::create_directories(playersDir, ec);
            if (std::ofstream af(playersDir / "active.txt"); af) af << profileName << "\n";
            std::map<std::string, std::string> fresh;
            if (std::ifstream cf(profileCfg); cf) {
                const std::string cfgText(std::istreambuf_iterator<char>(cf), {});
                fresh = ui::parseConfig(cfgText);
            }
            // The key table from the shipped defaults, then the new profile's config.cfg (SP 0x42e170, MP 0x4343a0).
            profileKeys.load(input, playersDir / profileName);
            for (const char* keep : {"ui_playerProfileCount", "ui_playerProfileSelected", "ui_playerProfileNameNew", "ui_playerProfileAlreadyChosen"})
                fresh[keep] = uiCvars[keep];
            fresh["com_playerProfile"] = profileName;
            uiCvars = fresh;
            game::enhMapResolve(uiCvars);
            logProfileCvars("profile switched", uiCvars, input.bindings().size());
            upgradeKeyBindings(ctx);
            loadFavorites(ctx);
        }
    };
    [[maybe_unused]] auto& browserTextCache = ctx.frontend.browserTextCache;
    menuEnv.feederCount = [&](int feeder) {
        if (feeder == 0x18) return profiles.count();
        if (feeder == net::LanBrowser::kFeederServers) { lanBrowser.setFilter(readBrowserFilter(ctx)); lanBrowser.poll(netNowMs()); return lanBrowser.rowCount(); }
        if (feeder == net::LanBrowser::kFeederServerStatus) { lanBrowser.poll(netNowMs()); return lanBrowser.statusCount(); }
        if (feeder == ui::MpServerSetup::kFeederAllMaps && mpMenus(ctx)) return mpSetup.mapCount();
        if (feeder == ui::kFeederPlayerList && world && world->multiplayer()) // the kick menu's player list (MP 0x5374fe)
            return votePlayers.count(netNowMs(), [&] {
                // The names by client number: a network client reads the client states of its newest snapshot (every
                // connected client, itself included; MP 0x415910), a server in this process its own client table.
                std::vector<std::string> names;
                if (netClient) {
                    if (const net::ClientSnapshot* snap = netClient->latest())
                        for (const auto& [num, cs] : snap->clients) names.push_back(netgame::clientStateName(cs));
                } else {
                    for (const auto& cl : world->mpState().clients) names.push_back(cl.state == game::MpClientState::Free ? std::string() : cl.name);
                }
                return names;
            });
        if (feeder == 0x10) { refreshSaves(ctx); return int(saveRows.size()); }
        return 0;
    };
    menuEnv.feederText = [&](int feeder, int row, int col) {
        if (feeder == 0x18 && col == 0) return profiles.name(row);
        if (feeder == net::LanBrowser::kFeederServers) {
            if (col == 3) { // the map's long name (MP 0x537640 -> 0x532cd0); the gametype column is the raw name, not localized
                const net::LanServer* s = lanBrowser.rowServer(row);
                if (!s || s->info.empty()) return std::string();
                return browserText(ctx, s->gametype(), s->map()).map;
            }
            return lanBrowser.column(row, col);
        }
        if (feeder == net::LanBrowser::kFeederServerStatus) return lanBrowser.statusColumn(row, col);
        if (feeder == ui::MpServerSetup::kFeederAllMaps && mpMenus(ctx)) return mpSetup.mapText(row); // 0x537550: long name
        if (feeder == ui::kFeederPlayerList) return votePlayers.text(row); // MP 0x5378db: the name in any column
        // exe 0x4c5f60: column 0 = entry +4 (the file name), column 1 = entry +0x14 (the date text)
        if (feeder == 0x10 && row >= 0 && size_t(row) < saveRows.size() && col <= 1) {
            if (col == 0) return saveRows[size_t(row)].name;
            return ui::saveDateText(saveRows[size_t(row)].info, [&](const std::string& k) { return saveLoc(ctx, k); });
        }
        return std::string();
    };
    menuEnv.feederSelect = [&](int feeder, int row) {
        if (feeder == 0x18) uiCvars["ui_playerProfileSelected"] = profiles.name(row); // 0x4c6050
        if (feeder == net::LanBrowser::kFeederServers) lanBrowser.select(row);
        if (feeder == ui::MpServerSetup::kFeederAllMaps && mpMenus(ctx)) mpSetup.selectMap(row, menuEnv.setCvar); // 0x537b00
        if (feeder == ui::kFeederPlayerList) votePlayers.select(row); // MP 0x537c3d
        // 0x4c6050 for feeder 0x10: dvar ui_savegame = file name; the name and the detail text go to the UI state (0x59b724 +0x31e / +0x41e).
        if (feeder == 0x10 && row >= 0 && size_t(row) < saveRows.size()) {
            uiCvars["ui_savegame"] = saveRows[size_t(row)].name;
            saveSelName = saveRows[size_t(row)].name;
            saveSel = row;
            saveDetail = ui::saveDetailText(saveRows[size_t(row)].info, [&](const std::string& k) { return saveLoc(ctx, k); });
        }
    };
    // savegameshow / savegamehide: the save named by sv_lastSaveGame is loadable (0x4e06e0: a whole 0x4d8-byte header with
    // version 0x99). TODO(spec): [caller not read] that menurun's show/hide rule matches the exe's caller of 0x4e06e0 exactly.
    menuEnv.savegameExists = [&] {
        const std::string last = menuEnv.getCvar("sv_lastSaveGame");
        if (last.empty()) return false;
        std::ifstream f(saveDir / (last + ".svg"), std::ios::binary);
        std::vector<uint8_t> hdr(ui::kSaveHeaderSize);
        f.read(reinterpret_cast<char*>(hdr.data()), std::streamsize(hdr.size()));
        return size_t(f.gcount()) == hdr.size() && ui::saveHeaderLoadable(hdr);
    };
    menuEnv.restartAvailable = [&] { return bool(world); };
    // UI_NETGAMETYPE (245): the key handler (MP exe 0x533b70) cycles the gametype and refilters the maps; the text is the
    // gametype's display name.
    // The MP menus are in use: the multiplayer front end, or a multiplayer game started without it (its script menus).
    // The gametype row of the vote menu `changegametype` is an ownerdraw item without a type, like the two of the server browser.
    menuEnv.ownerDrawKeyed = [&](int od) {
        return mpMenus(ctx) && (od == ui::kOwnerDrawNetSource || od == ui::kOwnerDrawJoinGametype || od == ui::MpServerSetup::kOwnerDrawNetGametype);
    };
    menuEnv.ownerDrawFlagShown = [&](int flag) { return ui::mpOwnerDrawFlagShown(flag, std::atoi(menuEnv.getCvar("ui_netSource").c_str())); };
    menuEnv.ownerDrawKey = [&](int od, int step) {
        if (!mpMenus(ctx)) return false;
        if (od == ui::kOwnerDrawNetSource) { // MP 0x533cb0: 0..2 wrapping; a refresh unless the new source is internet
            const int v = ui::mpCycleNetSource(std::atoi(menuEnv.getCvar("ui_netSource").c_str()), step);
            menuEnv.setCvar("ui_netSource", std::to_string(v));
            if (v != net::kSourceInternet) refreshBrowser(ctx);
            else { lanBrowser.setSource(v); lanBrowser.refresh(netNowMs()); }
            return true;
        }
        if (od == ui::kOwnerDrawJoinGametype) { // "All" and the gametypes, wrapping
            const int n = int(mpSetup.gametypes().size()) + 1;
            const int v = (std::atoi(menuEnv.getCvar("ui_joinGametype").c_str()) + step + n) % n;
            menuEnv.setCvar("ui_joinGametype", std::to_string(v));
            return true;
        }
        if (od != ui::MpServerSetup::kOwnerDrawNetGametype) return false;
        const int row = mpSetup.cycleGametype(step, menuEnv.getCvar, menuEnv.setCvar);
        if (row >= 0 && frontPtr) frontPtr->setFeederSelection(ui::MpServerSetup::kFeederAllMaps, row);
        return true;
    };
    menuEnv.ownerDrawText = [&](int od) {
        if (!mpMenus(ctx)) return std::string();
        if (od == ui::MpServerSetup::kOwnerDrawNetGametype) return mpSetup.gametypeLabel(menuEnv.getCvar);
        if (od == ui::kOwnerDrawNetSource) return ui::mpNetSourceLabel(std::atoi(menuEnv.getCvar("ui_netSource").c_str()));
        if (od == ui::kOwnerDrawJoinGametype) {
            const int g = std::atoi(menuEnv.getCvar("ui_joinGametype").c_str());
            return g > 0 && size_t(g - 1) < mpSetup.gametypes().size() ? mpSetup.gametypes()[size_t(g - 1)].display : std::string("EXE_ALL");
        }
        if (od == ui::kOwnerDrawServerRefreshDate) {
            const std::time_t t = lastServerRefresh[std::atoi(menuEnv.getCvar("ui_netSource").c_str()) & 3];
            if (!t) return std::string();
            char buf[32];
            std::strftime(buf, sizeof buf, "%d-%m-%Y %H:%M", std::localtime(&t));
            std::string fmt = saveLoc(ctx, "EXE_REFRESHTIME");
            if (const size_t p = fmt.find("&&1"); p != std::string::npos) fmt.replace(p, 3, buf);
            return fmt;
        }
        return std::string();
    };
    ui::initUiCvars(menuEnv); // ui_mousePitch from m_pitch (0x4c30db)
    [[maybe_unused]] auto& frontStack = ctx.frontend.frontStack.emplace(scriptMenus, menuEnv); // installs open/close/focus/show hooks into menuEnv
    frontStack.setTextCodePage(logCodePage); // typed characters become bytes of the language's code page
    frontPtr = &frontStack;
}

} // namespace iw2view
