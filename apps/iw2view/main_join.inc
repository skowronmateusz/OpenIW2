// A part of iw2view's main() (server join and connect pumping (pendingJoin, pumpJoin, pumpConnect) and the server browser), included by main.cpp inside the function at this point.
// It is not a unit of its own: the code is lambdas over the locals of main(), so it only compiles in that scope.
// Split off from main.cpp to keep every source file small.
        std::unique_ptr<net::GameClient> pendingJoin; // a join whose handshake is still running
        int pendingJoinFrames = 0;                    // the frames drawn while it waited (the log line of its end)
        std::function<void()> pumpJoin;
        auto joinAddress = [&](const net::NetAddress& to) {
            std::cout << "joining " << to.toString() << "\n";
            auto nc = std::make_unique<net::GameClient>();
            nc->name = ui::profilePlayerName(playersDir, menuEnv.getCvar("name")); // the multiplayer options name, else the profile
            if (const char* n = std::getenv("IW2_NET_NAME")) nc->name = n;
            nc->password = menuEnv.getCvar("password"); // ui_mp/password.menu
            if (netClient) netClient->disconnect(); // a connection still held goes first
            if (pendingJoin) pendingJoin->disconnect(); // a join still waiting gives way to the new one
            pendingJoin.reset();
            if (!nc->connect(to, netNowMs())) { std::cerr << "error: " << nc->error << "\n"; return; }
            // The handshake runs on in the frames that follow (pumpJoin): the window and the menus stay responsive while the
            // server is slow or does not answer (docs/spec/mp-ui.md "Joining a server").
            pendingJoin = std::move(nc);
            pendingJoinFrames = 0;
        };
        // Once per frame: a waiting join's handshake; it fails with the error popup or ends in the server's map.
        pumpJoin = [&] {
            if (!pendingJoin) return;
            pendingJoin->poll(netNowMs(), 0);
            if (listenServer) listenServer->poll(netNowMs(), 0);
            if (pendingJoin->state() != net::ClientState::Disconnected && pendingJoin->state() < net::ClientState::Primed) {
                ++pendingJoinFrames;
                return;
            }
            std::unique_ptr<net::GameClient> nc = std::move(pendingJoin);
            if (nc->state() == net::ClientState::Disconnected) {
                std::cerr << "error: " << nc->error << "\n";
                log::Event("net") << "connect failed: " << nc->error << " (" << pendingJoinFrames << " frames drawn meanwhile)";
                netError = netgame::errorDialog(nc->dropFromServer, nc->dropReason);
                return;
            }
            const std::string map = net::infoValueForKey(nc->configstrings[0], "mapname");
            std::cout << "connected as client " << nc->clientNum << ", map " << map << "\n";
            log::Event("net") << "connected as client " << nc->clientNum << ", map " << map;
            netClient = std::move(nc);
            ++netConnection;
            chatHistory.clear();
            if (frontPtr) frontPtr->closeAll();
            execText("map " + map);
        };
        connectText = [&](const std::string& text) { pendingConnect.start(text, net::kDefaultPort, netNowMs()); };
        // Once per frame: a lookup that finished joins, one that failed shows the error popup.
        auto pumpConnect = [&] {
            const auto st = pendingConnect.poll(netNowMs());
            if (st == net::Resolver::Status::Done) { const auto to = pendingConnect.address(); pendingConnect.reset(); joinAddress(to); }
            else if (st == net::Resolver::Status::Failed) {
                std::cerr << "error: bad address " << pendingConnect.text() << "\n";
                pendingConnect.reset();
                netError = netgame::errorDialog(false, "\x14" "EXE_BADSERVERADDRESS");
            }
        };
        net::FavoriteList favorites; // per profile, next to its config.cfg
        auto favoritesFile = [&] { return profileCfg.parent_path() / "favorites.txt"; };
        auto loadFavorites = [&] {
            favorites.clear();
            if (std::ifstream ff(favoritesFile()); ff) favorites.parse(std::string(std::istreambuf_iterator<char>(ff), {}), net::kDefaultPort);
        };
        loadFavorites();
        auto saveFavorites = [&] {
            std::error_code ec;
            std::filesystem::create_directories(favoritesFile().parent_path(), ec);
            if (std::ofstream of(favoritesFile()); of) of << favorites.format();
        };
        auto refreshBrowser = [&] {
            const int source = std::atoi(menuEnv.getCvar("ui_netSource").c_str());
            const char* extra = std::getenv("IW2_LAN_EXTRA"); // openiw2: also ask this host:port (tests, no broadcast)
            std::vector<net::NetAddress> ex;
            if (net::NetAddress a; extra && net::NetAddress::parse(extra, a, net::kDefaultPort)) ex.push_back(a);
            lanBrowser.setSource(source);
            lanBrowser.setFavorites(favorites.items());
            lanBrowser.refresh(netNowMs(), ex);
            lastServerRefresh[source & 3] = std::time(nullptr);
            std::cout << "lan browser: refresh\n";
        };
