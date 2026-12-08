// A part of iw2view's main() (frame loop: disconnect, load, level change and the debug hooks), included by main.cpp inside the function at this point.
// It is not a unit of its own: the code is lambdas over the locals of main(), so it only compiles in that scope.
// Split off from main.cpp to keep every source file small.
            if (pendingDisconnect) { // CL_Disconnect: the level ends, UI_SetActiveMenu(MAIN) shows the main menu with sv_running 0
                // CL_Disconnect 0x40cd10 (patch 1.3 MP executable): tells the server, shuts cgame down (0x4b2490) and stops every sound
                // (0x44f940, no keep flags: the music and ambient streams too), clears the client state and the connection. The player's
                // own `disconnect`, a server drop and an error all end here; resetClientState is that clearing, shared with the level load.
                pendingDisconnect = false;
                const bool leftMultiplayer = netClient || listenServer || (world && world->multiplayer());
                if (netClient) { // CL_Disconnect: tell the server (no-op after a drop) and forget the connection
                    netClient->disconnect();
                    netClient.reset();
                }
                if (listenServer) { // the host leaves: its listen server ends (docs/spec/net.md section 14)
                    listenServer->shutdown("EXE_SERVERQUIT");
                    listenServer.reset();
                    listenGame.reset();
                    listenWorldGeneration = -1;
                }
                mpMenuBots.reset(); // the bots belonged to that server; the next StartServer sets its own
                pendingLevel.reset();
                pendingPersistent = false;
                loadScreenPhase = 0;
                if (world && world->multiplayer()) ui::carryWorldCvars(world->cvars, uiCvars); // one dvar store (docs/spec/mp-ui.md)
                endWorldFx(); // before the world goes: a bolted effect must not read it
                world.reset();
                renderer.forgetSceneItems();
                releaseScene(dev, scene);
                scene = emptyScene(dev);
                currentMap.clear();
                resetClientState("disconnect");
                if (netgame::mpMenuAfterDisconnect(mpFrontEnd, leftMultiplayer)) pendingFrontEnd = true;
                frontStack.closeAll();
                frontStack.open("main");
            }
            applyFrontEnd();
            pumpConnect();
            pumpJoin();
            showNetError();
            updateFrame(!!app, menuEnv.getCvar("iw2_checkUpdates"), !world && !pendingLevel);
            // The extension menus belong to createserver: they close with it, and the panel gives way to the original settings column.
            if (mpFrontEnd) {
                bool cs = false, ext = false, settings = false;
                for (const ui::Menu* m : frontStack.menus()) {
                    cs = cs || m->name == "createserver";
                    ext = ext || m->name == "iw2_createserver_ext";
                    settings = settings || m->name == "createserver_serversettings" || m->name.rfind("settings_", 0) == 0;
                }
                if (ext && (!cs || settings)) frontStack.close("iw2_createserver_ext");
                if (!cs) frontStack.close("iw2_createserver_extbutton");
            }
            if (!deferredExec.empty()) execText(std::exchange(deferredExec, std::string()));
            std::optional<game::LoadedSave> loadedSave;
            if (pendingLoad) {
                const std::filesystem::path path = saveDir / (*pendingLoad + ".svg");
                game::LoadedSave ls;
                const std::string err = game::readSaveFile(path.string(), *pendingLoad, ls);
                if (err.empty()) {
                    loadedSave = std::move(ls);
                    pendingLevel = std::make_pair(loadedSave->info.mapName, false);
                } else {
                    std::cout << path.string() << ": " << err << "\n";
                    if (std::exchange(continueRestart, false) && !currentMap.empty()) { // loadgame_continue found no usable save: restart
                        std::cout << "loadgame_continue: no usable save, restarting " << currentMap << "\n";
                        pendingLevel = std::make_pair(currentMap, true);
                    } else { // the original's drop error: banner once, leave the level, error_popmenu over the main menu
                        std::cout << game::loadErrorBanner(err);
                        netError = netgame::dropErrorDialog(err);
                        if (world) pendingDisconnect = true;
                    }
                    quickReload = false;
                }
                continueRestart = false;
                pendingLoad.reset();
            }
            static std::optional<game::LoadedSave> heldSave; // a savegame load waiting for the load-screen frame
            static script::ObjectPtr heldGame;               // game[] of a persistent change (0x9bef30 survives, 0x4d9d3c)
            static std::optional<game::World::CarriedPlayer> heldPlayer;
            bool loadNow = pendingLevel && loadScreenPhase == 1; // the load-screen frame was drawn last pass
            if (pendingLevel && loadScreenPhase == 0) {
                // Leaving the level (G_ShutdownGame 0x4d9ce0): a cinematic() recorded by the script plays first (0x4d9f90); game[] and the
                // player's weapons are kept only for a persistent change. Then the client starts the map load (0x40ce90: maps/<map>.csv
                // aliases, client state 5) and the cgame load progress opens the load screen (0x4a300d / 0x4b9215 -> 0x4022b0("briefing")
                // -> UI_SetActiveMenu(13) 0x4c6730: close every menu, open "briefing"; the "loadbar" name it also opens is no menu).
                // openiw2 loads synchronously, so the load screen is drawn for one frame before the load.
                if (world) {
                    const std::string movie = world->takeCinematic();
                    if (!movie.empty()) playScripted(movie);
                }
                heldGame = world && pendingPersistent && !loadedSave ? world->vm().game() : script::ObjectPtr();
                heldPlayer.reset();
                if (world && pendingPersistent && !loadedSave) heldPlayer = world->carriedPlayerState();
                heldSave = std::move(loadedSave);
                loadedSave.reset();
                if (world && world->multiplayer()) ui::carryWorldCvars(world->cvars, uiCvars); // one dvar store (docs/spec/mp-ui.md)
                endWorldFx(); // before the world goes: a bolted effect must not read it
                world.reset();
                renderer.forgetSceneItems();
                releaseScene(dev, scene);
                scene = emptyScene(dev);
                // The map load shuts cgame down and stops every sound like a disconnect does (0x4b2490, 0x44f940); the SP load starts
                // with the stop-all (0x449340 -> 0x40c9c0 -> 0x444730 flags 0; the cgame init 0x4a5cc7 repeats it): the previous level's
                // music, ambient track, loops and queued voices end here, no fade. The pause flags go back to the defaults (0x40cc80)
                // and the volume slots 1..4 are cleared (the previous level's victory-screen volume must not carry over). Voices the
                // new level's script starts come later.
                resetClientState("level change");
                loadMapAliases(pendingLevel->first);
                frontStack.closeAll();
                // MP (a map under mp/): the MP UI has no briefing menu; its load screen is the "connect" menu (ui_mp/connect.menu,
                // drawn by the connect screen 0x5390c0 -> 0x4d3390 -> 0x5332c0 once the map name is known) with the gametype and
                // the map's long name over it (docs/spec/mp-ui.md "Load screen"). TODO: an MP map started outside the MP front end
                // (command line) has the SP menu set, whose "connect" is the SP one; it gets no load screen.
                mpLoadText.reset();
                if (!quickReload && pendingLevel->first.rfind("mp/", 0) == 0) {
                    if (mpFrontEnd) frontStack.open("connect");
                    std::string gt = netClient ? net::infoValueForKey(netClient->configstrings[0], "g_gametype")
                                     : std::getenv("IW2_MP_GAMETYPE") ? std::string(std::getenv("IW2_MP_GAMETYPE"))
                                                                      : menuEnv.getCvar("g_gametype");
                    if (gt.empty()) gt = "dm";
                    mpLoadText = ui::mpLoadScreenText(vfs, gt, pendingLevel->first.substr(3));
                } else if (!quickReload) frontStack.open("briefing");
                loadScreenPhase = 1;
                if (quickReload) loadNow = true; // no load screen: load in the same pass
            }
            if (loadNow) {
                    loadScreenPhase = 0;
                    const bool wasQuick = std::exchange(quickReload, false);
                    loadedSave = std::move(heldSave);
                    heldSave.reset();
                    // Level change or restart: rebuild the world and the scene for the next map.
                    currentMap = pendingLevel->first;
                    std::cout << (pendingLevel->second ? "mission failed, restarting " : loadedSave ? "loading save " + loadedSave->name + ": " : "changing level to ") << currentMap
                              << (pendingPersistent ? " (persistent)" : "") << "\n";
                    const script::ObjectPtr carried = std::exchange(heldGame, script::ObjectPtr());
                    renderer.forgetSceneItems();
                releaseScene(dev, scene);
                    // The level's sound aliases are loaded before its script runs (set_ambient checks them in main()).
                    aliases.clear();
                    if (currentMap.rfind("mp/", 0) == 0) aliases.loadLevel(vfs, currentMap.substr(3), "all_mp"); // MP: the bare map name, mode tag all_mp
                    else aliases.loadLevel(vfs, currentMap); // level rows + the pause menu's interface sounds
                    try {
                        world = makeWorld(currentMap, loadedSave ? nullptr : carried, loadedSave ? &*loadedSave : nullptr,
                                          loadedSave ? std::nullopt : std::exchange(heldPlayer, std::nullopt));
                    } catch (const std::exception& e) {
                        if (!loadedSave) throw;
                        std::cout << "loadgame failed: " << e.what() << "; restarting " << currentMap << "\n";
                        world = makeWorld(currentMap, nullptr);
                    }
                    gRebakeWanted = enhancedSettings().enabled && enhancedSettings().rebake;
                    gRebakeAsync = true;
                    scene = loadScene(dev, vfs, currentMap, false);
                    if (world && world->player()) { // log: the weapons the level gave (or a persistent change carried)
                        std::cout << "player weapons:";
                        for (const auto& wn : world->inventory(*world->player()).owned) std::cout << " " << wn;
                        std::cout << "\n";
                    }
                    frontStack.closeAll(); // leaving the front end / pause menu
                    // Load finished (0x449a2c, client state 4): with ui_autoContinue (bool, default 0, flags 0x1000, 0x4c32c4) or a
                    // timedemo (0x4c5530) the game starts at once (0x4c54c0); otherwise cl_paused 1, every menu closed and "pregame"
                    // ("click to start the mission") opened; its click runs uiScript playerstart.
                    // MP maps never wait (ui::loadWaitsForClick): a map rotation would otherwise stop the listen server.
                    if (ui::loadWaitsForClick(currentMap, std::atoi(menuEnv.getCvar("ui_autoContinue").c_str()) != 0, wasQuick)) {
                        menuEnv.setCvar("cl_paused", "1");
                        frontStack.open("pregame");
                    } else menuEnv.setCvar("cl_paused", "0");
                    endLoad();
                    last = SDL_GetTicksNS(); // 0x449340 ends with the Com_Frame clock set to the end of the load: the load time is no frame time
                    cam = scene.start;
                    ps = game::PlayerState{};
                    ps.origin = {cam.pos.x, cam.pos.y, cam.pos.z - ps.viewHeight};
                    bool restoredMove = false;
                    if (loadedSave && world->player()) { // a loaded save puts the player where the save has him
                        const auto o = world->player()->obj->get("origin"), an = world->player()->obj->get("angles");
                        if (o.isVector()) ps.origin = o.asVector();
                        if (an.isVector()) cam.yaw = an.asVector()[1];
                        // Format 18 and later carry the movement state (velocity, stance, view height, pm flags and times, view
                        // angles), as the original's saved client record does (docs/spec/savegame.md "Client movement state").
                        if (world->clientMove.present) {
                            game::applyClientMove(world->clientMove, ps);
                            cam.pitch = world->clientMove.pitch;
                            cam.yaw = world->clientMove.yaw;
                            restoredMove = true;
                        }
                    }
                    if (!restoredMove) game::markSpawned(ps); // a load is no ClientSpawn: the restored state keeps its own pm flags and time
                    // The rest of cgame's new-level reset (0x4ba570; the fades, weapon, springs, caches and clock) was done by resetClientState
                    // when the old level went; the new level starts with a fresh client.
                pendingLevel.reset();
                pendingPersistent = false;
            }
            if (const char* lim = std::getenv("IW2_EXIT_AFTER")) // debug: leave after N seconds (keeps test runs from lingering)
                if (SDL_GetTicksNS() > uint64_t(std::atof(lim) * 1e9)) running = false;
            if (const char* keys = std::getenv("IW2_MENU_KEYS")) { // debug: scripted menu keys (up,down,enter,esc), one per 2 s
                static std::string rest = keys;
                static uint64_t nextKey = SDL_GetTicksNS() + 3000000000ull;
                if (!rest.empty() && SDL_GetTicksNS() >= nextKey) {
                    const size_t comma = rest.find(',');
                    const std::string k = rest.substr(0, comma);
                    rest = comma == std::string::npos ? std::string() : rest.substr(comma + 1);
                    using K = ui::MenuStack::Key;
                    std::cout << "menu key " << k << "\n";
                    if (menuExtraToken(k)) {
                    } else if (k == "pause" && world && frontStack.empty()) {
                        menuEnv.setCvar("cl_paused", "1");
                        frontStack.open("main");
                    } else if (k.rfind("set:", 0) == 0) { // set:name=value
                        const size_t eq = k.find('=');
                        menuEnv.setCvar(k.substr(4, eq - 4), k.substr(eq + 1));
                    } else if (k.rfind("call:", 0) == 0 && world) { // call:file.gsc:function: a thread on level (headless test of script flows)
                        const size_t cl = k.rfind(':');
                        world->vm().start(k.substr(5, cl - 5), k.substr(cl + 1), {}, script::Value(world->vm().level()));
                    } else if (k.rfind("exec:", 0) == 0) { // exec:console text, e.g. exec:map moscow
                        execText(k.substr(5));
                    } else if (k.rfind("key:", 0) == 0) { // key:<name> presses and releases a key of the key table (key:F1 runs its binding)
                        input.key(k.substr(4), true);
                        input.key(k.substr(4), false);
                    } else if (k.rfind("open:", 0) == 0) {
                        frontStack.open(k.substr(5));
                    } else if (k.rfind("click:", 0) == 0) { // click:X/Y in virtual pixels (left press and release)
                        const size_t sl = k.find('/');
                        menuMx = float(std::atof(k.substr(6, sl - 6).c_str())), menuMy = float(std::atof(k.substr(sl + 1).c_str()));
                        frontStack.mouseMove(menuMx, menuMy);
                        frontStack.click(menuMx, menuMy);
                        frontStack.release();
                    } else if (k.rfind("mpdamage:", 0) == 0 && world && world->multiplayer()) { // mpdamage:victim:attacker:amount (MP damage path)
                        int v = -1, a = -1, n = 0;
                        if (std::sscanf(k.c_str() + 9, "%d:%d:%d", &v, &a, &n) == 3) world->mpDebugDamage(v, a, n, "MOD_RIFLE_BULLET");
                    } else if (k == "spectatefollow" && world && world->multiplayer()) { // the local client joins the spectators and follows the next player
                        world->mpMenuResponse(world->mpLocalClient(), world->vm().game()->get("menu_team").toString(), "spectator");
                        world->frame();
                        const bool ok = world->mpFollowCycle(world->mpLocalClient(), 1);
                        std::cout << "spectatefollow: " << (ok ? world->mpFollowing(world->mpLocalClient()) : -1) << "\n";
                    } else if (k == "togglemenu" && world && world->multiplayer()) { // the ESC binding of default_mp.cfg
                        mpToggleMenu();
                    } else if (k.rfind("botgun:", 0) == 0 && world && world->multiplayer()) { // botgun:<turret>:<stance>: the first bot gets on that gun
                        int ti = 0, st = 0, fight = 0;
                        std::sscanf(k.c_str() + 7, "%d:%d:%d", &ti, &st, &fight);
                        const int bc = world->mpDebugBotMount(ti, st, fight != 0);
                        const auto& bts = world->mpBotTurrets();
                        if (bc >= 0 && size_t(ti) < bts.size())
                            std::cout << "botgun: client " << bc << " to turret " << ti << " at " << bts[size_t(ti)].origin[0] << " " << bts[size_t(ti)].origin[1] << " "
                                      << bts[size_t(ti)].origin[2] << " use " << bts[size_t(ti)].usePos[0] << " " << bts[size_t(ti)].usePos[1] << " " << bts[size_t(ti)].usePos[2] << "\n";
                    } else if (k.rfind("shot:", 0) == 0) { // shot:<file.png>: writes the next presented frame
                        pendingShotPng = k.substr(5);
                    } else if (k.rfind("turn:", 0) == 0) { // turn:<deg> turns the view yaw by deg (scripted walks in live play)
                        cam.yaw += float(std::atof(k.c_str() + 5));
                    } else if (k.rfind("yaw:", 0) == 0) { // yaw:<deg> sets the view yaw (absolute, e.g. to face a placed player)
                        cam.yaw = float(std::atof(k.c_str() + 4));
                    } else if (k.rfind("setpos:", 0) == 0) { // setpos:X/Y/Z puts the local player there, at rest (scripted soaks, single player)
                        float x = 0, y = 0, z = 0;
                        if (std::sscanf(k.c_str() + 7, "%f/%f/%f", &x, &y, &z) == 3) ps.origin = {x, y, z}, ps.velocity = {0, 0, 0};
                    } else if (k.rfind("pitch:", 0) == 0) { // pitch:<deg> sets the view pitch (positive looks down)
                        cam.pitch = std::clamp(float(std::atof(k.c_str() + 6)), -89.0f, 89.0f);
                    } else if (k.rfind("cmd:", 0) == 0) { // cmd:+forward / cmd:-forward / cmd:weapnext: a bound command as if from a key
                        const std::string c = k.substr(4);
                        if (!c.empty() && c[0] == '-') input.command("+" + c.substr(1), false, "SCRIPTKEY");
                        else input.command(c, true, "SCRIPTKEY");
                    } else if (k == "quit") {
                        running = false;
                    } else if (k == "wait") {
                    } else if (k.rfind("bindkey:", 0) == 0) {
                        frontStack.captureKey(k.substr(8));
                    } else
                    frontStack.key(k == "up" ? K::Up : k == "down" ? K::Down : k == "esc" ? K::Escape : k == "left" ? K::Left : k == "right" ? K::Right : K::Enter);
                    if (const ui::Item* f = frontStack.focus()) std::cout << "  focus " << f->name << ", menus " << frontStack.menus().size() << "\n";
                    std::cout << "  cl_paused=" << menuEnv.getCvar("cl_paused") << " clock=" << (world ? world->timeMs() : -1) << "\n"; // [server time]
                    static const uint64_t keyGap = std::getenv("IW2_MENU_KEY_MS") ? uint64_t(std::max(1, std::atoi(std::getenv("IW2_MENU_KEY_MS")))) * 1000000ull : 2000000000ull;
                    nextKey = SDL_GetTicksNS() + keyGap;
                }
            }
            if (world) { // mission progress written by scripts (setmissioncvar, maps/_endmission.gsc) is archived: copy it to the profile
                for (const char* n : {"mis_01", "mis_02", "mis_03", "mis_04", "mis_05", "mis_06", "mis_07", "mis_08", "mis_09", "mis_10", "mis_difficulty"}) {
                    const auto it = world->cvars.find(n);
                    if (it == world->cvars.end()) continue;
                    auto& u = uiCvars[n];
                    if (u != it->second) { u = it->second; profileDirty = true; }
                }
            }
            if (profileDirty) saveProfileCfg(); // write the archived cvars (config.cfg) after a menu changed one
            // MP intermission (cgame 0x4cb810, before the 2D pass and the UI paint of the frame; docs/spec/mp-ui.md "Escape at
            // intermission"): unless a fullScreen menu is open, ESC goes to the UI three times, so the in-game menu that ESC
            // (togglemenu) opened this frame closes again before it is drawn, blurs the world or takes the cursor. The whole 2D
            // pass, and with it this rule, is skipped with cg_draw2D 0 (0x4cbcb0).
            if (world && world->multiplayer() && mpIntermissionView && menuEnv.getCvar("cg_draw2D") != "0") frontStack.intermissionEscape();
            frontStack.tick(int(SDL_GetTicks()));
            if (const auto sv = uiCvars.find("snd_volume"); sv != uiCvars.end()) mixer.masterVolume = std::clamp(float(std::atof(sv->second.c_str())), 0.0f, 1.0f) * 0.75f;
            frontStack.resumeLoop();
            if (world && frontStack.empty() && menuEnv.getCvar("cl_paused") == "1") menuEnv.setCvar("cl_paused", "0"); // menus closed: unpause
            mixer.pausedChannels = menuEnv.getCvar("cl_paused") == "1"; // 0x442dc0: pause / resume the pausable channels when cl_paused changes
