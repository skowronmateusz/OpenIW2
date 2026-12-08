// A part of iw2view's main() (frame loop: the listen server and the network client pump), included by main.cpp inside the function at this point.
// It is not a unit of its own: the code is lambdas over the locals of main(), so it only compiles in that scope.
// Split off from main.cpp to keep every source file small.
            // Network client (docs/spec/net.md section 10): packets, server commands, the other players from the snapshots.
            if (listenWanted && world && world->multiplayer() && !world->mpRemote()) {
                if (!listenServer) {
                    listenGame = std::make_unique<netgame::WorldGame>(nullptr, "", "", 0, 64);
                    listenGame->worldOwnedByHost = true;
                    listenServer = std::make_unique<net::Server>(*listenGame, uint32_t(netNowMs()));
                    // A listen server's frame makes up at most 200 ms after a long host frame, like the host's own world
                    // (docs/spec/net.md section 10 "Command steps").
                    listenServer->maxFrameMsec = net::frameMsecCap(false, true);
                    listenGame->sendCommand = [s = listenServer.get()](int slot, const std::string& text) { s->sendServerCommand(slot, text); };
                    listenGame->clientPing = [s = listenServer.get()](int slot) { return s->client(slot).ping; };
                    listenGame->onRestart = [s = listenServer.get()] { s->snapFlags ^= 4; };
                    // The game's password check (docs/spec/dedicated.md section 5) and the version gate, from the host's cvars.
                    net::setListenConnectChecks(*listenServer, [&](const char* k) { return world ? world->cvars[k] : std::string(); });
                    const char* lp = std::getenv("IW2_LISTEN_PORT");
                    const std::string np = menuEnv.getCvar("net_port");
                    const int port = lp ? std::atoi(lp) : !np.empty() ? std::atoi(np.c_str()) : 28960;
                    const std::string mc = world->cvars["sv_maxclients"];
                    listenServer->maxClients = mc.empty() ? 8 : std::clamp(std::atoi(mc.c_str()), 1, 64);
                    // sv_snaps (docs/spec/net.md section 10 "Snapshot rate").
                    if (const std::string sn = menuEnv.getCvar("sv_snaps"); !sn.empty()) listenServer->snapshotHz = std::clamp(std::atoi(sn.c_str()), 20, 100);
                    // NET_OpenIP (docs/spec/net.md section 11, "Server socket"): the next free port of ten, written back to net_port.
                    if (const uint16_t got = listenServer->openFirstFree(uint16_t(port))) {
                        menuEnv.setCvar("net_port", std::to_string(got));
                        std::cout << "listen server on UDP port " << got << "\n";
                    } else std::cerr << "listen server: cannot open UDP ports " << port << ".." << port + 9 << "\n";
                }
                // A new map: the clients get its gamestate. Compared by generation, not by address: the next level's
                // World can be allocated where the previous one was, and then the clients never got the new map.
                if (listenWorldGeneration != worldGeneration) {
                    listenWorldGeneration = worldGeneration;
                    game::World* const listenWorld = world.get();
                    const std::string map = world->cvars["mapname"], gt = world->mpState().gametype;
                    const int serverId = net::nextMapServerId(listenServer->serverId); // never the previous map's id
                    // sv_maxclients takes effect at a map load (docs/spec/mp.md "sv_maxclients"): the new level's World
                    // read it at its start; the network slots follow, never below the highest slot in use + 1.
                    {
                        const std::string mcNow = world->cvars["sv_maxclients"];
                        listenServer->changeMaxClients(mcNow.empty() ? 8 : std::clamp(std::atoi(mcNow.c_str()), 1, 64));
                        listenGame->setMaxClients(int(world->mpState().clients.size())); // the server info's sv_maxclients
                    }
                    listenGame->setWorld(listenWorld, map, gt, serverId);
                    listenGame->hostname = menuEnv.getCvar("sv_hostname").empty() ? "openiw2" : menuEnv.getCvar("sv_hostname");
                    listenServer->info().mapname = map;
                    listenServer->info().gametype = gt;
                    listenServer->info().hostname = listenGame->hostname;
                    listenServer->newMap(serverId);
                    for (int s = 0; s < listenServer->maxClients; ++s)
                        if (listenServer->client(s).state != net::ServerClientState::Free) listenGame->clientConnect(s, listenServer->client(s).userinfo);
                }
                listenServer->poll(netNowMs(), 0);
            }
            // Network killcam / follow: the followed client's eye and view angles the server sent (RemoteView::followView).
            bool netFollow = false;
            float netFollowEye[3] = {0, 0, 0}, netFollowAngles[3] = {0, 0, 0};
            if (netClient && world) {
                // One reading of the real time for the frame: the milliseconds for the client clock, the rest for the
                // interpolation fraction (docs/spec/net.md section 10 "Client time").
                const uint64_t nowNetNs = SDL_GetTicksNS();
                const int64_t nowNet = int64_t(nowNetNs / 1000000ull);
                const double nowNetSubMs = double(nowNetNs % 1000000ull) * 1e-6;
                const int snapshotsBefore = netClient->snapshots;
                netClient->poll(nowNet);
                if (log::eventsEnabled()) { // event lines (docs/logging.md): the connection summary, entities that come and go
                    static log::ConnWatch connWatch;
                    static log::EntityWatch entWatch;
                    static std::pair<int, int> watchedFor{-1, -1};
                    static int entMessage = -1;
                    if (watchedFor != std::make_pair(netConnection, netClient->gamestates)) {
                        connWatch.reset(), entWatch.reset(), entMessage = -1;
                        watchedFor = {netConnection, netClient->gamestates};
                    }
                    if (const net::ClientSnapshot* ls = netClient->latest()) {
                        const log::ConnSample cs{netClient->snapshots, netClient->droppedSnapshots, ls->messageNum, ls->receivedMs, netClient->timeDelta(),
                                                 netClient->extrapolating(), -1};
                        for (const auto& l : connWatch.update(cs, nowNet)) log::event("conn", l);
                        // A killcam or spectator view shows another player's entities: the watch pauses and starts again after it.
                        if (netgame::RemoteView::following(*ls)) entWatch.reset();
                        else if (ls->messageNum != entMessage) {
                            entMessage = ls->messageNum;
                            std::map<int, std::string> kinds;
                            for (const auto& [n, es] : ls->entities) {
                                const int type = es.size() >= 8 ? int(uint32_t(es[4]) | uint32_t(es[5]) << 8 | uint32_t(es[6]) << 16 | uint32_t(es[7]) << 24) : -1;
                                if (const char* k = type == netgame::kEtPlayer ? "player" : type == netgame::kEtCorpse ? "corpse" : type == netgame::kEtItem ? "item"
                                                    : type == netgame::kEtGeneral ? "general" : nullptr)
                                    kinds[n] = k;
                            }
                            for (const auto& l : entWatch.update(kinds)) log::event("ent", l);
                        }
                    }
                }
                // The drawn time of this frame (docs/spec/net.md section 10 "Drawn time"), with the frame's part below the
                // millisecond; it does not go back by that part while the clock stands (a reset of the clock, by more, does).
                {
                    const double t = netClient->drawTime(nowNet, nowNetSubMs);
                    netDrawnTime = t < netDrawnTime && t > netDrawnTime - 1.0 ? netDrawnTime : t;
                }
                netTraceClock = int64_t(netDrawnTime);
                if (static const bool frameTrace = std::getenv("IW2_FRAME_TRACE") != nullptr; frameTrace) {
                    const net::ClientSnapshot *ta = nullptr, *tb = nullptr;
                    float tf = 0;
                    const bool have = netClient->interpolation(netDrawnTime, ta, tb, tf);
                    log::tracef("frame", "frametrace us=%llu now=%lld clock=%d draw=%.2f a=%d b=%d frac=%.3f newest=%d got=%d delta=%d ext=%d prevwait=%llu prevframe=%llu\n",
                                static_cast<unsigned long long>(netTraceFrameUs), static_cast<long long>(nowNet), netClient->commandTime(nowNet), netDrawnTime,
                                have ? ta->serverTime : -1, have ? tb->serverTime : -1, double(tf), netClient->latest() ? netClient->latest()->serverTime : -1,
                                netClient->snapshots - snapshotsBefore, netClient->timeDelta(), int(netClient->extrapolating()),
                                static_cast<unsigned long long>(netTracePrevWaitUs), static_cast<unsigned long long>(netTracePrevFrameUs));
                }
                // A new gamestate after the one the level was loaded from (the server changed or restarted the map, e.g.
                // map rotation): the client loads the map it names (docs/spec/net.md section 10, "Map change").
                // A gamestate sent again for the same server id (the client was busy loading) is no new map.
                static std::tuple<int, int, int> loadedGamestate{0, 0, 0};
                if (std::get<0>(loadedGamestate) != netConnection)
                    loadedGamestate = {netConnection, netClient->gamestates, netClient->serverId};
                if (netClient->gamestates > std::get<1>(loadedGamestate) && netClient->serverId != std::get<2>(loadedGamestate) &&
                    !pendingLevel) {
                    loadedGamestate = {netConnection, netClient->gamestates, netClient->serverId};
                    const std::string map = net::infoValueForKey(netClient->configstrings[0], "mapname");
                    std::cout << "new gamestate, map " << map << "\n";
                    log::Event("life") << "gamestate " << netClient->gamestates << ", map " << map;
                    if (!map.empty()) pendingLevel = std::make_pair("mp/" + map, false);
                }
                if (const char* aj = std::getenv("IW2_MP_AUTOJOIN"); aj && std::atoi(aj) != 0 && netClient->latest()) {
                    // debug: the team menu's autoassign once per connection and gamestate, as the local autojoin does
                    static std::pair<int, int> joinedFor{0, 0};
                    bool joined = joinedFor == std::make_pair(netConnection, netClient->gamestates);
                    for (int i = netgame::kMenuConfigstrings; !joined && netClient->configstrings.count(i); ++i)
                        if (netClient->configstrings[i].rfind("team_", 0) == 0) {
                            netClient->addReliableCommand("mr " + std::to_string(netClient->serverId) + " " +
                                                          std::to_string(i - netgame::kMenuConfigstrings) + " autoassign");
                            joined = true;
                            joinedFor = {netConnection, netClient->gamestates};
                        }
                }
                for (const std::string& sc : netClient->takeServerCommands()) {
                    const auto tok = net::tokenize(sc);
                    if (tok.empty() || tok[0].size() != 1) continue;
                    const char letter = tok[0][0];
                    if (letter == 't' && tok.size() >= 2) {
                        // Debug: IW2_MP_AUTOJOIN=1 answers the server's team and weapon menus as the local autojoin does
                        // (autoassign, the side's default weapon) instead of opening them.
                        const char* aj = std::getenv("IW2_MP_AUTOJOIN");
                        const auto cs = netClient->configstrings.find(netgame::kMenuConfigstrings + std::atoi(tok[1].c_str()));
                        const std::string mn = cs != netClient->configstrings.end() ? cs->second : std::string();
                        if (aj && std::atoi(aj) != 0 && (mn.rfind("team_", 0) == 0 || mn.rfind("weapon_", 0) == 0)) {
                            const std::string resp = mn.rfind("team_", 0) == 0 ? "autoassign"
                                                     : std::getenv("IW2_MP_WEAPON") ? std::string(std::getenv("IW2_MP_WEAPON")) // debug: as the local autojoin
                                                     : mn == "weapon_german" ? "mp40_mp" : mn == "weapon_russian" ? "ppsh_mp" : "thompson_mp";
                            netClient->addReliableCommand("mr " + std::to_string(netClient->serverId) + " " + tok[1] + " " + resp);
                        } else menuCommand("popupopen", tok[1]);
                    }
                    else if (letter == 'a') netgame::NetWeaponSelection::serverCommand(tok, netClient->configstrings, weaponSelect); // 0x4d1bd5
                    else if (letter == 'B' || letter == 'n') {
                        // The server restarted the level in place (cgame 0x4d0f40). Its menu close belongs here, in the order of
                        // the commands: the gametype's connect opens the team menu with a later command of the same message, which
                        // a close at the end of the frame would shut again (the player stayed a spectator without a menu).
                        netRestartCommand = letter;
                        if (letter == 'B') menuCommand("popupclose", "");
                    }
                    else if (letter == 'u') menuCommand("popupclose", ""); // TODO(spec): the close-menu letter
                    else if (letter == 'v' && tok.size() >= 3) menuEnv.setCvar(tok[1], tok[2]);
                    else if (letter == 's' && tok.size() >= 2) { // playLocalSound: sound index, configstring 590 + index
                        const auto cs = netClient->configstrings.find(netgame::kSoundConfigstrings - 1 + std::atoi(tok[1].c_str()));
                        if (cs != netClient->configstrings.end()) world->mpRemoteLocalSound(cs->second);
                    }
                    else if (letter == 'b') mpSb.netScores = sc; // scores (0x4d02b0, docs/spec/mp-scoreboard.md)
                    else if ((letter == 'h' || letter == 'i') && tok.size() >= 2) chatCommand(std::string(1, letter), tok[1]); // chat lines (docs/spec/mp-chat.md)
                    else if ((letter == 'e' || letter == 'f' || letter == 'c' || letter == 'g') && tok.size() >= 2) {
                        std::cout << "[print] " << logText(game::printMessageText(tok[1])) << "\n";
                        game::addScreenMessage(screenMessages, game::printMessageText(tok[1]), false, SDL_GetTicksNS());
                    }
                }
                // The level fog: configstring 12 (the gamestate's and its later changes), once the level is up.
                if (netClient->latest() && world && !pendingLevel) {
                    const auto it = netClient->configstrings.find(netgame::kFogConfigstring);
                    netFog.update(it != netClient->configstrings.end() ? it->second : std::string(), world->clientFog, cgNowMs());
                }
                // The level ambient: configstring 3 (the gamestate's and its later changes), once the level is up.
                if (const net::ClientSnapshot* amb = netClient->latest(); amb && world && !pendingLevel) {
                    const auto it = netClient->configstrings.find(netgame::kAmbientConfigstring);
                    if (const auto c = netAmbient.update(it != netClient->configstrings.end() ? it->second : std::string(), amb->serverTime)) {
                        if (c->play) clientSnd.playAmbient(mixer, c->alias, c->fadeMs);
                        else clientSnd.stopAmbient(mixer, c->fadeMs);
                    }
                }
                if (netClient->state() == net::ClientState::Disconnected) {
                    std::cerr << "disconnected: " << netClient->error << "\n";
                    log::Event("net") << "disconnected: " << netClient->error << (netClient->dropFromServer ? " (by the server)" : "");
                    log::dumpTrace("disconnect"); // the trace recorder's last minute (docs/logging.md), when it holds anything
                    netError = netgame::errorDialog(netClient->dropFromServer, netClient->dropReason);
                    pendingDisconnect = true; // the level ends below; netClient goes with it
                }
                // The synced dvars of the gamestate become the client's dvars when they change (docs/spec/net.md
                // section 11): the serverinfo menu's score and time limits, the team names and colours.
                {
                    static std::map<std::string, std::string> appliedDvars;
                    for (const auto& [n, val] : netgame::RemoteView::syncedDvars(netClient->configstrings)) {
                        auto& last = appliedDvars[n];
                        if (last == val && world->cvars.count(n)) continue;
                        last = val;
                        menuEnv.setCvar(n, val);
                    }
                }
                const net::ClientSnapshot *snapA = nullptr, *snapB = nullptr;
                float snapFrac = 0;
                // Self: the client number of the gamestate (the server's MP client number, docs/spec/net.md section 11).
                if (netClient->interpolation(netDrawnTime, snapA, snapB, snapFrac)) {
                    auto drawnPlayers = netgame::RemoteView::players(*snapA, *snapB, snapFrac, netClient->clientNum, netClient->configstrings);
                    // Past the newest snapshot the players move on along their velocity for a moment (docs/spec/net.md section 10).
                    if (const float past = netClient->pastNewestMs(netDrawnTime); past > 0 && !netgame::RemoteView::following(*snapB))
                        netgame::RemoteView::extrapolate(drawnPlayers, past);
                    world->mpSetRemotePlayers(std::move(drawnPlayers));
                    netFollow = netgame::RemoteView::followView(*snapA, *snapB, snapFrac, netFollowEye, netFollowAngles);
                    netKillcam = remoteView.killcamView(*snapA, *snapB, snapFrac, netClient->configstrings, cgNowMs(), world.get());
                } else {
                    netKillcam = {};
                }
                if (const net::ClientSnapshot* last = netClient->latest()) {
                    // The server times of the snapshot move to the client clock: clock at the snapshot's time.
                    const int64_t clockOffset = game::heldClockOffset(netClockOffset, cgNowMs() - netClient->commandTime(nowNet));
                    remoteView.damageFeedback(*world, netClient->snapshotsFrom(-1e18)); // every snapshot since the last frame, in order
                    remoteView.apply(*world, *last, netClient->configstrings, netClient->clientNum, last->serverTime + clockOffset,
                                     &netPredictedWeapon.ammo);
                    // A body slot taken by a new body: drawn at its own place and pose at once, not between the old body's and its own.
                    for (const int n : world->takeMpRemoteResets()) {
                        levelCaches.lerpPrev.erase(n);
                        levelCaches.prevAnim.erase(n);
                    }
                    // Grenades, rockets and falling weapons move along their trajectory in the drawn time (docs/spec/net.md
                    // section 11 "Trajectories"); evaluated from the older snapshot of the pair, as the cgame does.
                    // ... a part of a game frame behind the players when the snapshots come more often than the frames.
                    if (snapA && snapB) {
                        const int trajTime = int(netDrawnTime) - netgame::RemoteView::trajectoryDelayMs(netClient->snapshotIntervalMs());
                        const auto trajSnaps = netClient->snapshotsFrom(trajTime);
                        netgame::RemoteView::placeTrajectories(*world, trajSnaps, trajTime);
                        remoteView.missileEvents(*world, trajSnaps); // bounce sounds where the drawn grenade is
                    }
                    // Map turrets: shots, stop sounds and the fire loop at the drawn pair's newer snapshot (docs/spec/turrets.md).
                    if (snapB) remoteView.turretEvents(*world, *snapB, netClient->configstrings, &netPredictedTurret);
                    // Other players' shots, reloads and throws: sounds, impacts, animations (docs/spec/net.md section 13),
                    // at the drawn pair's newer snapshot as the turrets' (paced by the drawn time, not by the arrivals).
                    if (snapB) remoteView.playerEvents(*world, *snapB, netClient->configstrings, netClient->clientNum);
                    // The followed client's shots in a killcam (the player state's event ring).
                    remoteView.followEvents(*world, *last, netClient->configstrings, cgNowMs());
                    // Debug: IW2_KILLCAM_TRACE=1, one line per snapshot with the bodies and the own puppet a network client holds.
                    static const bool netKcTrace = std::getenv("IW2_KILLCAM_TRACE") != nullptr;
                    static int netKcSnapshot = -1;
                    if (netKcTrace && last->messageNum != netKcSnapshot) {
                        netKcSnapshot = last->messageNum;
                        std::string bodies;
                        for (const auto& e : world->entities())
                            if (!e->obj->removed && e->obj->get("$deathanim").isDefined()) {
                                const auto o = e->obj->get("origin").asVector();
                                char b[96];
                                std::snprintf(b, sizeof b, " %d@%.0f,%.0f,%.0f", e->number, double(o[0]), double(o[1]), double(o[2]));
                                bodies += b;
                            }
                        const game::Entity* own = world->mpClientEntity(netgame::RemoteView::kOwnBodySlot);
                        log::tracef("killcam", "kctrace net t=%d follow=%d own=%d bodies=%zu%s\n", last->serverTime, int(netgame::RemoteView::following(*last)),
                                    own != nullptr, size_t(std::count(bodies.begin(), bodies.end(), '@')), bodies.c_str());
                    }
                }
            }
