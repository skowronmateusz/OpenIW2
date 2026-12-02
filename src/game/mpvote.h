// Multiplayer voting (docs/spec/mp-vote.md): the callvote / vote client commands, the count each server frame and the
// four vote configstrings. Implemented from the spec. The rules know nothing about the world: the caller hands in the
// server's state (VoteEnv) and takes the prints, console commands and script notifies that result (VoteOut).
#pragma once

#include <bitset>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace iw2::game {

// One used client slot.
struct VoteClient {
    int num = 0;
    std::string name;       // as the client set it, colour codes included
    bool connected = false; // fully connected (the game's client state 2)
    bool spectator = false; // on the spectator team
    bool bot = false;       // openiw2: a bot neither calls nor votes and is not counted
};

struct VoteEnv {
    bool allowVote = true;      // g_allowVote
    bool oldVoting = true;      // g_oldVoting
    float abstainWeight = 0.5f; // g_voteAbstainWeight
    std::string gametype, mapname; // the running g_gametype and mapname
    int maxClients = 64;        // sv_maxclients
    std::vector<VoteClient> clients;
    // maps/mp/<name>.d3dbsp exists.
    std::function<bool(const std::string&)> mapExists;
    // The gametype is in the server's list; `display` gets its display name (a localization key or the name).
    std::function<bool(const std::string&, std::string& display)> gametypeInfo;
    // ---- openiw2 additions ----
    int botSkill = 3;                         // the skill preset of the server's bots
    std::function<std::string(int)> botSkillName;
    std::vector<std::string> weaponsNow;      // the allowed weapon classes, "grenades" among them
    // The error text of a weapon list ("rifle,smg,grenades"), empty when it is valid.
    std::function<std::string(const std::string&)> weaponListError;
};

struct VoteOut {
    // Reliable print commands: (client, text); client -1 is everybody. The text is what follows `e`: a localization
    // key with its parameters behind 0x15, or literal text behind a leading 0x15.
    std::vector<std::pair<int, std::string>> prints;
    // Text for the server's command buffer, in order.
    std::vector<std::string> console;
    // Script notifies on a client's entity (g_oldVoting 0).
    struct Notify {
        int client = 0;
        std::string name;
        std::vector<std::string> args;
    };
    std::vector<Notify> notifies;
};

// The weapon list of a preset of `callvote weapons` ("" when the name is not a preset) and the text shown for it.
std::string voteWeaponPreset(const std::string& name, std::string* text = nullptr);
// The preset names in menu order.
const std::vector<std::string>& voteWeaponPresets();
// The class names `callvote weapon` takes, in list order.
const std::vector<std::string>& voteWeaponClasses();
constexpr int kVoteMaxBots = 30;  // the most `callvote bots` asks for
constexpr int kVoteTimeMs = 30000;
constexpr int kVoteRunDelayMs = 3000;
constexpr int kVotedFlag = 0x100000; // the player state's eFlags bit of a client that has voted

class MpVote {
public:
    // args[0] is the command word itself (callvote / vote), as the client sent the line.
    void callVote(int client, const std::vector<std::string>& args, int levelTime, const VoteEnv& env, VoteOut& out);
    void vote(int client, const std::vector<std::string>& args, const VoteEnv& env, VoteOut& out);
    // Every server frame.
    void check(int levelTime, const VoteEnv& env, VoteOut& out);

    // A client slot taken by a new connection starts without the voted bit.
    void clientConnected(int client) {
        if (client >= 0 && client < 64) voted_.reset(size_t(client));
    }
    bool voted(int client) const { return client >= 0 && client < 64 && voted_.test(size_t(client)); }
    bool running() const { return time_ != 0; }
    int time() const { return time_; }
    int runTime() const { return runTime_; }
    int yes() const { return yes_; }
    int no() const { return no_; }
    const std::string& command() const { return command_; }
    // Configstrings 15..18 (index 0..3) as last written.
    const std::string& config(int i) const { return config_[i]; }
    // The voting clients of env: fully connected, not spectators, not bots.
    static int votingClients(const VoteEnv& env);

    // The script built-ins setvotestring / setvotetime / setvoteyescount / setvotenocount.
    void scriptSetString(const std::string& text);
    void scriptSetTime(int time);
    void scriptSetYes(int n);
    void scriptSetNo(int n);

private:
    void writeCounts();
    int time_ = 0, runTime_ = 0, yes_ = 0, no_ = 0;
    std::string command_, display_;
    std::bitset<64> voted_;
    std::string config_[4];
};

} // namespace iw2::game
