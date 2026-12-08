// A part of iw2view's main() (frame loop: text input and the SDL event pump (keys, mouse, window)), included by main.cpp inside the function at this point.
// It is not a unit of its own: the code is lambdas over the locals of main(), so it only compiles in that scope.
// Split off from main.cpp to keep every source file small.
            // Text events only while a menu edit field has the focus (both the app start and --menu run this loop).
            if ((frontStack.wantsTextInput() || chatField.open) != SDL_TextInputActive(window)) {
                if (frontStack.wantsTextInput() || chatField.open) SDL_StartTextInput(window);
                else SDL_StopTextInput(window);
            }
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                // The message field (0x40ade0) takes the keys: Escape closes it, Enter sends `say` / `say_team` "\x15<text>" when the
                // field is not empty, both clear it; other keys edit it. Key releases still reach the bindings.
                // The history panel scrolls with PgUp / PgDn and the wheel (OpenIW2 addition, cvar iw2_chatHistory).
                if (chatField.open && cvarInt("iw2_chatHistory", 1) != 0) {
                    if (ev.type == SDL_EVENT_KEY_DOWN && (ev.key.scancode == SDL_SCANCODE_PAGEUP || ev.key.scancode == SDL_SCANCODE_PAGEDOWN)) {
                        chatHistory.scrollBy((ev.key.scancode == SDL_SCANCODE_PAGEUP ? 1 : -1) * (game::MpChatHistory::kVisible - 1));
                        continue;
                    }
                    if (ev.type == SDL_EVENT_MOUSE_WHEEL && ev.wheel.y != 0) { chatHistory.scrollBy(ev.wheel.y > 0 ? 3 : -3); continue; }
                }
                if (chatField.open && ev.type == SDL_EVENT_KEY_DOWN) {
                    const auto sc2 = ev.key.scancode;
                    if (sc2 == SDL_SCANCODE_ESCAPE || sc2 == SDL_SCANCODE_RETURN || sc2 == SDL_SCANCODE_KP_ENTER) {
                        // A network client sends the line to the server (docs/spec/net.md section 10), a local game says it.
                        if (sc2 != SDL_SCANCODE_ESCAPE && !chatField.text.empty() && netClient)
                            netClient->addReliableCommand(netgame::sayCommand(chatField.team, chatField.text));
                        else if (sc2 != SDL_SCANCODE_ESCAPE && !chatField.text.empty() && world && world->multiplayer())
                            world->mpSay(world->mpLocalClient(), chatField.team ? 1 : 0, "\x15" + chatField.text);
                        chatField.open = false;
                        chatField.text.clear();
                    } else if (sc2 == SDL_SCANCODE_BACKSPACE && !chatField.text.empty()) {
                        chatField.text.pop_back();
                    }
                    continue;
                }
                if (chatField.open && ev.type == SDL_EVENT_TEXT_INPUT) {
                    // The field takes any character code >= 0x20 as one byte (0x40a25e, the buffer holds 255); the keyboard text is
                    // converted from UTF-8 to the language's code page, as the localized strings and the fonts use it.
                    for (const unsigned char t : util::utf8ToCodePage(ev.text.text, logCodePage))
                        if (t >= 0x20 && t != 0x7f && chatField.text.size() < 255) chatField.text += char(t);
                    continue;
                }
                // A menu that leaves the input to the game (cl_bypassMouseInput 1: the quick-message menus) takes only its
                // execKey keys and Escape (0x5345b0); everything else goes on to the bindings below.
                if (menuBypassesInput()) {
                    if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                        if (ev.key.scancode == SDL_SCANCODE_ESCAPE) { frontStack.key(ui::MenuStack::Key::Escape); continue; }
                        if (ev.key.key < 0x80 && frontStack.execKey(char(ev.key.key))) continue;
                    }
                } else if (!frontStack.empty()) {
                    if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat && ev.key.key < 0x80 && frontStack.execKey(char(ev.key.key))) continue;
                    // The menus own the mouse (cursor), the keyboard navigation and ESC; key releases still reach the bindings.
                    if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                        const auto v = toVirtual(ev.motion.x, ev.motion.y);
                        menuMx = v[0], menuMy = v[1];
                        frontStack.mouseMove(menuMx, menuMy);
                        continue;
                    }
                    if (frontStack.capturing()) { // a BIND item waits for a key (exe 0x4ce100)
                        if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) frontStack.captureKey(keyName(ev.key.scancode));
                        else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
                            frontStack.captureKey(ev.button.button == SDL_BUTTON_RIGHT ? "MOUSE2" : ev.button.button == SDL_BUTTON_MIDDLE ? "MOUSE3" : "MOUSE" + std::to_string(int(ev.button.button)));
                        else if (ev.type == SDL_EVENT_MOUSE_WHEEL && ev.wheel.y != 0) frontStack.captureKey(ev.wheel.y > 0 ? "MWHEELUP" : "MWHEELDOWN");
                        continue;
                    }
                    if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                        if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                            const auto v = toVirtual(ev.button.x, ev.button.y);
                            menuMx = v[0], menuMy = v[1];
                            frontStack.click(menuMx, menuMy);
                        } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_RIGHT) {
                            const auto v = toVirtual(ev.button.x, ev.button.y);
                            menuMx = v[0], menuMy = v[1];
                            frontStack.clickBack(menuMx, menuMy);
                        } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP && ev.button.button == SDL_BUTTON_LEFT) {
                            frontStack.release();
                        }
                        continue;
                    }
                    if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                        using K = ui::MenuStack::Key;
                        const auto sc2 = ev.key.scancode;
                        if (sc2 == SDL_SCANCODE_ESCAPE) frontStack.key(K::Escape);
                        else if (sc2 == SDL_SCANCODE_UP) frontStack.key(K::Up);
                        else if (sc2 == SDL_SCANCODE_DOWN) frontStack.key(K::Down);
                        else if (sc2 == SDL_SCANCODE_LEFT) frontStack.key(K::Left);
                        else if (sc2 == SDL_SCANCODE_RIGHT) frontStack.key(K::Right);
                        else if (sc2 == SDL_SCANCODE_RETURN || sc2 == SDL_SCANCODE_KP_ENTER) frontStack.key(K::Enter);
                        else if (sc2 == SDL_SCANCODE_BACKSPACE) frontStack.key(K::Backspace);
                        else if (sc2 == SDL_SCANCODE_DELETE) frontStack.key(K::Delete);
                        else if (sc2 == SDL_SCANCODE_HOME) frontStack.key(K::Home);
                        else if (sc2 == SDL_SCANCODE_END) frontStack.key(K::End);
                        else if (sc2 == SDL_SCANCODE_INSERT) frontStack.key(K::Insert);
                        else if (sc2 == SDL_SCANCODE_PAGEUP) frontStack.key(K::PageUp);
                        else if (sc2 == SDL_SCANCODE_PAGEDOWN) frontStack.key(K::PageDown);
                        else if (sc2 == SDL_SCANCODE_TAB) frontStack.key(K::Tab);
                        continue;
                    }
                    if (ev.type == SDL_EVENT_KEY_DOWN) {
                        using K = ui::MenuStack::Key; // key repeat: only the editing / list keys repeat
                        const auto sc2 = ev.key.scancode;
                        if (sc2 == SDL_SCANCODE_UP) frontStack.key(K::Up);
                        else if (sc2 == SDL_SCANCODE_DOWN) frontStack.key(K::Down);
                        else if (sc2 == SDL_SCANCODE_BACKSPACE) frontStack.key(K::Backspace);
                        else if (sc2 == SDL_SCANCODE_DELETE) frontStack.key(K::Delete);
                        else if (sc2 == SDL_SCANCODE_LEFT) frontStack.key(K::Left);
                        else if (sc2 == SDL_SCANCODE_RIGHT) frontStack.key(K::Right);
                        continue;
                    }
                    if (ev.type == SDL_EVENT_TEXT_INPUT) { frontStack.textInput(ev.text.text); continue; }
                    if (ev.type == SDL_EVENT_MOUSE_WHEEL && ev.wheel.y != 0) { frontStack.key(ev.wheel.y > 0 ? ui::MenuStack::Key::WheelUp : ui::MenuStack::Key::WheelDown); continue; }
                }
                if (ev.type == SDL_EVENT_QUIT) running = false;
                else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat && mpScoreboardScroll(keyName(ev.key.scancode))) {
                    // taken by the scoreboard's scroll keys: no binding runs (docs/spec/mp-scoreboard.md "Visibility")
                } else if (ev.type == SDL_EVENT_MOUSE_WHEEL && ev.wheel.y != 0 && mpScoreboardScroll(ev.wheel.y > 0 ? "MWHEELUP" : "MWHEELDOWN")) {
                } else if ((ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) && !ev.key.repeat) {
                    input.key(keyName(ev.key.scancode), ev.type == SDL_EVENT_KEY_DOWN);
                    // The bound screenshot commands ask for the capture; the file is written once the frame was drawn.
                    if (ev.type == SDL_EVENT_KEY_DOWN) {
                        std::string c = input.commandFromKey(keyName(ev.key.scancode));
                        for (char& ch : c) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                        if (c == "screenshotjpeg") pendingShot = Shot::Jpeg;
                        else if (c == "screenshot") pendingShot = Shot::Png;
                    }
                }
                else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP)
                    // SDL numbers left, middle, right as 1, 2, 3; the engine's MOUSE2 is the right button.
                    input.key(ev.button.button == SDL_BUTTON_RIGHT ? "MOUSE2" : ev.button.button == SDL_BUTTON_MIDDLE ? "MOUSE3"
                                                                                                                     : "MOUSE" + std::to_string(int(ev.button.button)),
                              ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
                else if (ev.type == SDL_EVENT_MOUSE_WHEEL && ev.wheel.y != 0)
                    input.key(ev.wheel.y > 0 ? "MWHEELUP" : "MWHEELDOWN", true), input.key(ev.wheel.y > 0 ? "MWHEELUP" : "MWHEELDOWN", false);
                else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                    // The mouse deltas of a frame are summed into the current slot (0x4096f8: two slots, 0x621538 / 0x621540) and
                    // used once per frame by CL_MouseMove (below, after the events).
                    mouseAccX += ev.motion.xrel, mouseAccY += ev.motion.yrel;
                }
                if (ev.type != SDL_EVENT_KEY_DOWN || ev.key.repeat) continue;
                if (ev.key.scancode == SDL_SCANCODE_ESCAPE) {
                    // ui::escRoute: in an MP level the ESCAPE binding (togglemenu, already queued by input.key above) is the only
                    // toggle; toggling here as well opened and closed the menu on the same press.
                    bool escBound = false;
                    for (const std::string& k : input.keysFor("togglemenu")) escBound = escBound || k == "ESCAPE";
                    switch (ui::escRoute(!frontStack.empty(), world != nullptr, world && world->multiplayer(), escBound)) {
                    case ui::EscRoute::ToggleMenu: mpToggleMenu(); break;
                    case ui::EscRoute::PauseMenu: // CL_KeyEvent 0x40c216: ESC in a running level -> UI_SetActiveMenu(2)
                        menuEnv.setCvar("cl_paused", "1");
                        menuMx = 320.0f, menuMy = 240.0f;
                        frontStack.open("main");
                        break;
                    case ui::EscRoute::MainMenu:
                        // 0x40c2c7 -> 0x40e0b0: ESC with no level and no menu never quits; disconnected (state 0) it opens the main
                        // menu again (UI_SetActiveMenu(1)). The game is left only through the menu's Quit.
                        menuMx = 320.0f, menuMy = 240.0f;
                        frontStack.open("main");
                        break;
                    case ui::EscRoute::Menu: case ui::EscRoute::Binding: break;
                    }
                }
                // Fullbright, walk/fly and god cycle (default keys L, N, F10, rebindable) are openiw2 developer keys: like the cheat commands, they need sv_cheats
                // (--cvar, or the Cheats option of the OpenIW2 page) and are never available in a multiplayer / network game.
                else if (const ui::CheatKey ck = ui::cheatKeyFromCommand(input.commandFromKey(keyName(ev.key.scancode))); ck != ui::CheatKey::None) {
                    // The keys bound to iw2_fullbright / iw2_godmode / iw2_noclip (OpenIW2 page; defaults L, F10, N).
                    if (!ui::cheatKeysAllowed(std::atoi(menuEnv.getCvar("iw2_cheats").c_str()) != 0, cheatsOn(), mpFrontEnd || bool(netClient) || (world && world->multiplayer()))) {}
                    else if (ck == ui::CheatKey::Fullbright) {
                        renderer.fullbright = !renderer.fullbright;
                        game::addScreenMessage(screenMessages, renderer.fullbright ? "fullbright ON" : "fullbright OFF", false, SDL_GetTicksNS()); // openiw2 text, no original string
                    }
                    else if (ck == ui::CheatKey::God) {
                        pendingF10 = true; // cycle off -> god -> demigod -> off, each step a cheat command behind the sv_cheats / alive gate
                    }
                    else {
                        walk = !walk;
                        game::addScreenMessage(screenMessages, walk ? "walk mode ON" : "fly mode ON", false, SDL_GetTicksNS()); // openiw2 text, no original string
                        if (walk) { ps.origin = {cam.pos.x, cam.pos.y, cam.pos.z - ps.viewHeight}; ps.velocity = {0, 0, 0}; }
                    }
                }
                else if (ev.key.scancode == SDL_SCANCODE_P) {
                    std::cout << "--pos " << cam.pos.x << "," << cam.pos.y << "," << cam.pos.z << " --yaw " << cam.yaw << " --pitch " << cam.pitch << "\n";
                    if (moveRecorder.write("pmove_replay.bin")) std::cout << "wrote pmove_replay.bin (iw2game <main> <map> --replay pmove_replay.bin)\n";
                }
            }
