// iw2view's client state and the functions over it. main() owns one LaunchOptions, one ClientState and a FrameState per frame.
#pragma once
#include "appstart.h"
#include "client_types.h"

namespace iw2view {

// The command line and what main() settles before the data is loaded.
struct LaunchOptions {
    std::vector<std::string> args{};
    std::string shot{};
    std::optional<Vec3> pos{};
    std::optional<float> yaw{};
    std::optional<float> pitch{};
    uint32_t width{};
    uint32_t height{};
    float walkSeconds{};
    float simSeconds{};
    float fireSeconds{};
    bool atExitMarks{};
    float forcedBlur{};
    int shootMarks{};
    bool audioOn{};
    bool menuMode{};
    float shotViewHeight{};
    float shotLean{};
    bool shotAds{};
    bool pendingF10{};
    bool pendingGod{};
    bool pendingDemigod{};
    bool pendingNotarget{};
    bool pendingNoclip{};
    bool pendingUfo{};
    bool shotUse{};
    std::string language{};
    bool scripts{};
    bool spawnAll{};
    std::vector<std::pair<std::string, std::string>> extraCvars{};
    std::optional<std::array<float, 2>> rideDrive{};
    float rideAfter{};
    uint32_t rideButtons{};
    int followVehicle{};
    float followDist{};
    float followYaw{};
    float followPitch{};
    std::optional<std::array<float, 2>> forceTurret{};
    std::optional<std::array<float, 2>> forceJolt{};
    Renderer renderer{};
    std::optional<AppStart> app{};
    std::filesystem::path homeDir{};
    bool homeChosen{};
    std::unique_ptr<net::GameClient> netClient{};
    netgame::RemoteView remoteView{};
    uint64_t netTraceFrameUs{};
    uint64_t netTracePrevWaitUs{};
    uint64_t netTracePrevFrameUs{};
    int64_t netTraceClock{};
    double netDrawnTime{};
    game::World::MpKillcamView netKillcam{};
    net::LanBrowser lanBrowser{};
    std::optional<netgame::ErrorDialog> netError{};
    int netConnection{};
};

// The game data (main.cpp).
struct DataState {
    fs::Vfs vfs{};
};

// Audio, profile, world and effects (client_setup.cpp).
struct SetupState {
    audio::SoundAliases aliases{};
    std::optional<audio::Mixer> mixer;
    SDL_AudioStream* audioStream{};
    SDL_GPUDevice* dev{};
    metal::Caps metalCaps{};
    game::ClientInput input{};
    game::ProfileKeys profileKeys{};
    std::vector<Subtitle> subtitles{};
    game::CompassSpring compassSpring{};
    game::CompassSpring pointerSpring{};
    game::CursorHintFade cursorHint{};
    HudFade hudFade{};
    MpScoreboardState mpSb{};
    bool netControlsFrozen{};
    bool mpIntermissionView{};
    std::map<std::string, std::string> uiCvars{};
    std::filesystem::path prefBase{};
    std::filesystem::path playersDir{};
    std::filesystem::path shotBase{};
    std::string profileName{};
    std::filesystem::path profileCfg{};
    bool profileDirty{};
    std::optional<ui::ProfileList> profiles;
    bool startTrace{};
    uint64_t traceT0{};
    bool firstFramePending{};
    int traceFramesAfterLoad{};
    std::optional<std::pair<int, int>> mpMenuBots{};
    std::optional<netgame::DedicatedSettings> dedicatedStart{};
    int worldGeneration{};
    std::string currentMap{};
    std::unique_ptr<game::World> world{};
    bool listenWanted{};
    std::unique_ptr<netgame::WorldGame> listenGame{};
    std::unique_ptr<net::Server> listenServer{};
    int listenWorldGeneration{};
    Scene scene{};
    std::vector<game::ScreenMessage> screenMessages{};
    std::string mpCenterText{};
    int64_t mpCenterStartMs{};
    int mpCrossClient{};
    int64_t mpCrossMs{};
    game::MpChatBuffer chatBuffer{};
    game::MpChatHistory chatHistory{};
    ChatField chatField{};
    int64_t deadScreenMs{};
    uint64_t slowStartNs{};
    uint64_t slowEndNs{};
    audio::ClientSoundHandles clientSnd{};
    float slowFrom{};
    float slowTo{};
    float slowmo{};
    game::ScreenFade screenFade{};
    game::ScreenBlur screenBlur{};
    game::FxSystem fxSystem{};
    std::map<std::string, std::shared_ptr<const assets::EfxEffect>> efxCache{};
    Vec3 fxRight{};
    Vec3 fxUp{};
    std::shared_ptr<iw2view::ViewFlash> viewFlash{};
    game::ClientLevelCaches levelCaches{};
    std::map<int, std::pair<script::Vec3, script::Vec3>>* lerpPrev = nullptr;
    std::map<int, game::AnimState>* prevAnim = nullptr;
    std::map<int, std::pair<float, float>>* prevTurret = nullptr;
    std::map<int, int>* prevTexScroll = nullptr;
    float lerpFrac{};
    std::optional<int64_t> netClockOffset{};
    std::optional<int64_t> fxTimeOverride{};
    bool presentModeDirty{};
    std::optional<std::pair<float, float>> playerTurretPose{};
    FollowTurretPose followTurretPose{};
    uint64_t renderFrameNo{};
    game::V3 followShake{};
    std::map<std::pair<int, std::string>, DrawnTag> drawnTags{};
    std::map<int, std::set<std::string>> boltTags{};
    int64_t renderStamp{};
    uint64_t worldGen{};
};

// Draw items, view weapon, shadow body, killcam (client_items.cpp).
struct ItemsState {
    game::PlayerWeapon pweapon{};
    game::ViewWeaponMotion vmMotion{};
    game::RecoilKick recoil{};
    int hostWeaponStatePrev{};
    unsigned int turretJitterSeed{};
    game::ViewShake viewShake{};
    game::AimBlend aimBlend{};
    std::string aimBlendWeapon{};
    game::ViewImpulses viewImp{};
    int lastLandSeq{};
    int lastEventSeq{};
    int netDeltaApplied[3] = {};
    netgame::Predictor netPredictor{};
    netgame::PredictedWeapon netPredictedWeapon{};
    netgame::PredictedTurret netPredictedTurret{};
    int netWeaponSnapshot{};
    netgame::AdsSpawnReset netAdsReset{};
    std::pair<const net::GameClient *, int> netPredictorFor{};
    int64_t netDrawNowMs{};
    bool breathWeapon{};
    game::V3 gunBobAngles{};
    game::V3 rawGunBob{};
    game::V3 rawGunBobPrev{};
    std::string weaponSelect{};
    std::string weaponWritten{};
    std::string prevSelect{};
    netgame::NetWeaponSelection netWeaponSelection{};
    game::HealthOverlay healthOverlay{};
    int healthOverlayPm{};
    int healthOverlayResets{};
    game::KillcamListener killcamListener{};
    ShadowBodyState shadowBody{};
    KillcamRig killcamRig{};
    game::FollowViewImpulses followImp{}; // the step and landing offsets of a followed or replayed player state
    game::FollowViewImpulses hostFollowImp{}; // the same for the listen host's live follow (client_loop_player.cpp)
    assets::Localization loc{};
};

// Console, cvars, HUD menu items, profile (client_console.cpp).
struct ConsoleState {
    int logCodePage{};
    std::map<std::string, std::optional<assets::Font>> fonts{};
    std::map<std::string, std::string> materialAliases{};
    std::optional<ui::MenuLibrary> hudMenus;
    std::optional<ui::MenuLibrary> hudMenusMp;
    bool hudMenusMpLoaded{};
    const ui::Item* deadQuoteItem{};
    const ui::Item* mantleHintItem{};
    const ui::Item* invalidCmdItem{};
    game::InvalidCmdHint invalidCmd{};
    const ui::Item* objListItem{};
    const ui::Item* objHeaderItem{};
    float objMenuX{};
    float objMenuY{};
    const ui::Item* holdBreathItem{};
    std::optional<ui::MenuLibrary> scriptMenus;
    float menuMx{};
    float menuMy{};
    std::string pendingShotPng{};
    bool pendingDisconnect{};
    std::optional<std::pair<std::string, bool>> pendingLevel{};
    bool pendingPersistent{};
    std::string deferredExec{};
    std::optional<ui::MpLoadScreenText> mpLoadText{};
    int loadScreenPhase{};
    std::optional<std::string> pendingLoad{};
    bool quickReload{};
    bool continueRestart{};
    ui::MenuEnv menuEnv{};
    bool mpFrontEnd{};
    std::optional<bool> pendingFrontEnd{};
    ui::MpServerSetup mpSetup{};
    char netRestartCommand{};
    std::function<void (const std::string &)> connectText{};
    int cfgExecDepth{};
    std::function<void (const std::string &)> execText{};
    int menuLoopHandle{};
    bool consoleRotate{};
    int listenBotTarget{};
    int64_t listenBotStepMs{};
    std::array<std::time_t, 4> lastServerRefresh{};
    ui::MenuStack* frontPtr{};
    std::vector<SaveRow> saveRows{};
    uint64_t saveRowsAt{};
    std::string saveDetail{};
    std::string saveSelName{};
    int saveSel{};
    std::filesystem::path savePref{};
    const char* binBase{};
    std::filesystem::path saveDir{};
    net::Resolver pendingConnect{};
};

// Joining and the server browser (client_join.cpp).
struct JoinState {
    std::unique_ptr<net::GameClient> pendingJoin{};
    int pendingJoinFrames{};
    std::function<void ()> pumpJoin{};
    net::FavoriteList favorites{};
};

// The front end (client_frontend.cpp).
struct FrontendState {
    ui::VotePlayerList votePlayers{};
    std::map<std::string, ui::MpLoadScreenText> browserTextCache{};
    std::optional<ui::MenuStack> frontStack;
};

// Server and console commands (client_commands.cpp).
struct CommandState {
    int voteMapRow{};
    bool mantleHint{};
    float hudAimSpread{};
    float hudViewHeight{};
    float aimSpreadBeforeCmd{};
    game::V3 netKick{};
    game::GunAim drawnGunAim{};
    game::GunAimDelay gunAimDelay{};
    std::array<DamageIcon, 8> damageIcons{};
    int lastDamageEvent{};
};

// HUD helpers (client_hudtext.cpp, client_hud.cpp).
struct HudState {
    const ui::Item* ammoBackItem{};
    const ui::Item* fireModeItem{};
    const ui::Item* weapNameItem{};
    const ui::Item* ammoTextItem{};
    const ui::Item* cursorHintItem{};
    const ui::Menu* compassMenu{};
    float menuScreenH{};
    std::optional<game::World::MpKillcamView> hudKillcam{};
    int fpsShown{};
    Shot pendingShot{};
    Camera cam{};
};

// The window, the movies and the frame loop's own values (main.cpp).
struct WindowState {
    SDL_Window* window{};
    SDL_GPUSwapchainComposition composition{};
    uint64_t last{};
    bool running{};
    bool walk{};
    uint32_t prevButtons{};
    int64_t lastWeaponCycleMs{};
    std::string cgOffhand{};
    float gameClock{};
    script::Vec3 prevPlayerO{};
    game::LinkViewSmoother linkView{};
    bool camLinkLerp{};
    float camLinkHeight{};
    game::PlayerState ps{};
    log::PlayerWatch playerWatch{};
    bool wasDead{};
    std::array<float, 2> bobAngles{};
    float deadYaw{};
    float deadPitch{};
    game::MoveRecorder moveRecorder{};
    bool fellOut{};
    std::array<game::Vec3, 3> prevBody{};
    bool havePrevBody{};
    std::array<game::Vec3, 3> tickBodyPrev{};
    bool haveTickBodyPrev{};
    game::MoveParams mp{};
    game::MantleAnims mantleAnims{};
    std::function<void ()> stopAllSounds{};
    game::ShockEndSound shockEnd{};
    game::BreathSounds breathSnd{};
    game::ShockRecord holdBreathRec{};
    audio::ChannelVolumeSlots volSlots{};
    VictoryVol victoryVol{};
    float frameDt{};
    float mouseAccX{};
    float mouseAccY{};
    float mousePrevX{};
    float mousePrevY{};
    uint64_t fpsSince{};
    int fpsFrames{};
    int profEvery{};
    double profWater{};
    double profDraw{};
    double profFrame{};
    double profWait{};
    int profFrames{};
    int profReports{};
    uint64_t profT0{};
    int binocDamageEvent{};
    game::FogConfigTracker netFog{};
    netgame::AmbientConfigTracker netAmbient{};
};

// What one frame loop iteration passes from a phase to the next; built anew each iteration.
struct FrameState {
    uint64_t profFrameStart{};
    bool netFollow{};
    float netFollowEye[3] = {};
    float netFollowAngles[3] = {};
    SDL_Event ev{};
    uint64_t now{};
    float dt{};
    bool linkLook{};
    float simDt{};
    const bool* keys{};
    int mpSession{};
    int mpFollow{};
    bool playerDead{};
    bool inVehicle{};
    bool onTurret{};
    bool controlsBlocked{};
    uint32_t buttons{};
    bool reloadPressed{};
    std::optional<game::LoadedSave> loadedSave{};
    bool loadNow{};
    Camera camBase{};
    const game::V3* vk = nullptr;
    Vec3 killcamLivePos{};
    float killcamLiveFov{};
    std::optional<game::World::MpKillcamView> killcamView{};
    std::vector<DrawItem> vmItems{};
    int wstate{};
    std::vector<DrawItem> items{};
    SDL_GPUCommandBuffer* cmd{};
    SDL_GPUTexture* swap{};
    uint32_t w{};
    uint32_t h{};
    uint64_t profA{};
    bool gotSwap{};
};

// Not copyable: the callbacks stored in it and in the menus keep its address.
struct ClientState {
    explicit ClientState(LaunchOptions& options) : opt(options) {}
    ClientState(const ClientState&) = delete;
    ClientState& operator=(const ClientState&) = delete;

    LaunchOptions& opt;
    DataState session;
    SetupState setup;
    ItemsState items;
    ConsoleState console;
    JoinState join;
    FrontendState frontend;
    CommandState commands;
    HudState hud;
    WindowState window;
};

// client_session.cpp
std::array<float, 2> toVirtual(ClientState& ctx, float wx, float wy);
bool playCinematic(ClientState& ctx, const std::string& rawName, bool skippable, bool letterbox, bool loop);
bool playScripted(ClientState& ctx, const std::string& n);
void resetLevelBoundState(ClientState& ctx);
int resetClientState(ClientState& ctx, const char* why);

// client_setup.cpp
int aaSamples(ClientState& ctx);
void upgradeKeyBindings(ClientState& ctx);
game::EnhancedSettings enhancedSettings(ClientState& ctx);
void trace(ClientState& ctx, const std::string& what, int64_t levelMs);
std::unique_ptr<iw2::game::World> makeWorld(ClientState& ctx, const std::string& map, const script::ObjectPtr& carriedGame, const game::LoadedSave* save = nullptr,
                             std::optional<game::World::CarriedPlayer> carriedPlayer = std::nullopt);
std::shared_ptr<const assets::EfxEffect> efx(ClientState& ctx, const std::string& path);
int64_t cgNowMs(ClientState& ctx);
int64_t fxTime(ClientState& ctx);
void endWorldFx(ClientState& ctx);
void recordDrawnTags(ClientState& ctx, int number, const BoneMap& bones, const Vec3& ov, const Vec3& av);
void playWorldFx(ClientState& ctx);
float rendererFarDist(ClientState& ctx);
void setupSession(ClientState& ctx);

// client_items.cpp
std::vector<DrawItem> gatherItems(ClientState& ctx, const Camera& viewCam);
std::array<float, 4> killcamRigStep(ClientState& ctx, const game::World::MpKillcamView& v);
std::optional<game::World::MpKillcamView> killcamCamera(ClientState& ctx, Camera& c, float frac);
void viewShot(ClientState& ctx);
void syncWeapon(ClientState& ctx);
void writeWeapon(ClientState& ctx);
game::V3 gunRelativeAngles(ClientState& ctx);
void poseViewWeapon(ClientState& ctx, std::vector<DrawItem>& items, const Camera& c, const ViewWeaponSource& s, bool drawn);
void addViewModel(ClientState& ctx, std::vector<DrawItem>& items, const Camera& c, bool drawn = true);
bool updateShadowBody(ClientState& ctx, const ShadowBodyInput& in);
void addShadowBody(ClientState& ctx, const ShadowBodyInput& in);
std::string killcamField(ClientState& ctx, const std::string& weapon, const char* key);
float killcamNumber(ClientState& ctx, const std::string& weapon, const char* key);
float killcamScopeAlpha(ClientState& ctx);
void addKillcamViewModel(ClientState& ctx, std::vector<DrawItem>& items, const Camera& c, const game::World::MpKillcamView& v);
std::vector<DrawItem> gatherKillcamItems(ClientState& ctx, const Camera& c, float frac);
void setupItems(ClientState& ctx);

// client_console.cpp
std::string logText(ClientState& ctx, const std::string& msg);
const assets::Font* font(ClientState& ctx, const std::string& name);
void loadMapAliases(ClientState& ctx, const std::string& map);
int materialTexture(ClientState& ctx, const std::string& name);
void setInvalidCmd(ClientState& ctx, int state, int64_t nowMs);
void pushObituary(ClientState& ctx, const game::MpObituary& ev, uint64_t startNs, int64_t atMs);
std::string lowerAscii(ClientState& ctx, std::string t);
bool restartInPlace(ClientState& ctx);
void sendClientCommand(ClientState& ctx, const std::string& line);
std::string afterFirstWord(ClientState& ctx, const std::string& line);
void serverConsoleText(ClientState& ctx, const std::string& text);
void saveProfileCfg(ClientState& ctx);
void profileCountChanged(ClientState& ctx);
void selectProfileRow(ClientState& ctx, int row);
std::string saveLoc(ClientState& ctx, const std::string& k);
void setupConsole(ClientState& ctx);

// client_join.cpp
void joinAddress(ClientState& ctx, const net::NetAddress& to);
void pumpConnect(ClientState& ctx);
std::filesystem::path favoritesFile(ClientState& ctx);
void loadFavorites(ClientState& ctx);
void saveFavorites(ClientState& ctx);
void refreshBrowser(ClientState& ctx);
void setupJoin(ClientState& ctx);

// client_frontend.cpp
bool mpMenus(ClientState& ctx);
void refreshSaves(ClientState& ctx);
net::BrowserFilter readBrowserFilter(ClientState& ctx);
iw2::ui::MpLoadScreenText browserText(ClientState& ctx, const std::string& gt, const std::string& map);
void applyFrontEnd(ClientState& ctx);
void showNetError(ClientState& ctx);
bool menuExtraToken(ClientState& ctx, const std::string& k);
void setupFrontEnd(ClientState& ctx);

// client_commands.cpp
void endLoad(ClientState& ctx);
void prepareVoteMenus(ClientState& ctx);
int cvarInt(ClientState& ctx, const char* n, int def);
void chatCommand(ClientState& ctx, const std::string& name, const std::string& arg);
void menuCommand(ClientState& ctx, const std::string& name, const std::string& arg);
void mpToggleMenu(ClientState& ctx);
void runConsoleCommands(ClientState& ctx);
void setupCommands(ClientState& ctx);

// client_hudtext.cpp
float scopeAlpha(ClientState& ctx);
void hudText(ClientState& ctx, std::vector<Quad2D>& out, const std::string& text, float x, float y, float scale, const assets::Font& f,
                           const uint8_t rgba[4], float alignX, float alignY, int style = 0);
std::string menuLocalized(ClientState& ctx, const std::string& raw);
const assets::Font * menuFont(ClientState& ctx, float ts, int textFont);
bool mpScoreboardScroll(ClientState& ctx, const std::string& key);
void drawMpScoreboard(ClientState& ctx, std::vector<Quad2D>& out, uint32_t w, uint32_t h);
float worldMenuBlur(ClientState& ctx);
bool showFpsOn(ClientState& ctx);
bool menuBypassesInput(ClientState& ctx);
void takeShot(ClientState& ctx, Shot s, const std::vector<uint8_t>& px, uint32_t w, uint32_t h);
void setupHudText(ClientState& ctx);

// client_hud.cpp
std::vector<Quad2D> buildHud(ClientState& ctx, uint32_t w, uint32_t h, const Camera& c);
void setupHud(ClientState& ctx);

// client_shot.cpp
std::optional<int> runShot(ClientState& ctx);

// the frame loop, in this order
void loopNet(ClientState& ctx, FrameState& fr);
void loopInput(ClientState& ctx, FrameState& fr);
void loopPlayer(ClientState& ctx, FrameState& fr);
void loopWorld(ClientState& ctx, FrameState& fr);
void loopTransitions(ClientState& ctx, FrameState& fr);
void loopRender(ClientState& ctx, FrameState& fr);

} // namespace iw2view
