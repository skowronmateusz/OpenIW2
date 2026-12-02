// Dedicated-server console: commands, cvars, map rotation, status and the remote console. Implemented from the spec
// (docs/spec/dedicated.md). The console knows nothing about worlds or sockets; the server behind it is a ConsoleHost.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace iw2::net {

// One used client slot as the status command and the server queries show it.
struct ConsoleClient {
    enum class State { Connecting, Active, Zombie };
    int num = 0;
    int score = 0;
    int ping = 0;
    State state = State::Active;
    std::string name;
    int lastMsgMs = 0;
    std::string address;
    int qport = 0;
    int rate = 0;
    std::string userinfo;
    bool bot = false;
};

class ConsoleHost {
public:
    virtual ~ConsoleHost() = default;
    virtual bool running() const = 0;
    virtual std::string mapName() const = 0;
    // Loads a map with the console's g_gametype; false when the map does not exist (the current map keeps running).
    virtual bool loadMap(const std::string& map) = 0;
    virtual void restartMap(bool fast) = 0;
    virtual std::vector<ConsoleClient> clients() = 0;
    virtual void kick(int num, const std::string& reason) = 0;
    // Reliable server command to one client (-1: all clients).
    virtual void serverCommand(int num, const std::string& text) = 0;
    virtual bool readFile(const std::string& name, std::string& out) = 0;
    virtual void quit() = 0;
    virtual bool addTestClient() { return false; }
    // Bots on the server now and the most it takes (OpenIW2 limit, docs/dedicated-server.md "Bots").
    virtual int botCount() { return 0; }
    virtual int botCap() { return 31; }
    // Debug (env IW2_DEBUG_DAMAGE=1, docs/debug-flags.md): damages client victim through the MP damage path.
    virtual bool debugDamage(int victim, int attacker, int amount) { (void)victim, (void)attacker, (void)amount; return false; }
    // openiw2 commands a passed vote runs (docs/spec/mp-vote.md "More vote types"): iw2_bots, iw2_botskill, iw2_weapons.
    // setWeaponList returns the error text of a refused list, empty when it was applied.
    virtual void setBotCount(int n) { (void)n; }
    virtual void setBotSkill(int skill) { (void)skill; }
    virtual std::string setWeaponList(const std::string& list) { (void)list; return "no weapon list on this server"; }
    virtual void cvarChanged(const std::string& name, const std::string& value) { (void)name, (void)value; }
};

struct CaseLess {
    bool operator()(const std::string& a, const std::string& b) const;
};

// Removes ^N colour codes.
std::string stripColors(const std::string& s);

// The status table of docs/spec/dedicated.md section 3.
std::string formatStatus(const std::string& mapName, const std::vector<ConsoleClient>& clients);

// Result of one rotation step (docs/spec/dedicated.md section 2): the map to load, or none (map_restart).
struct RotationStep {
    std::optional<std::string> map;
    std::optional<std::string> gametype;  // set when a gametype keyword was read
    std::string log;                      // the lines the original prints
};
// Advances current (sv_mapRotationCurrent) through rotation (sv_mapRotation).
RotationStep rotateMap(std::string& current, const std::string& rotation);

// The text of a typed console line for the event log (`[ev] cmd`, docs/logging.md): the value of a password cvar
// (any cvar whose name holds "password", set with set / seta / sets or the bare `<name> <value>` form) becomes ***, and
// control characters (a terminal's arrow keys send escape sequences) are shown as \xHH.
std::string consoleLineForLog(const std::string& line);

class ServerConsole {
public:
    explicit ServerConsole(ConsoleHost& host);

    // Output of commands (stdout by default); while an rcon request runs it goes to the requester.
    std::function<void(const std::string&)> print;

    std::map<std::string, std::string, CaseLess> cvars;
    std::string cvar(const std::string& name) const;
    // Sets a cvar as the server does (no range or latch check; start-up values, the rotation, the map load).
    void setCvar(const std::string& name, const std::string& value);

    // Integer dvars the server registers with a range, some of them latched (docs/spec/dedicated.md section 1 "Dvar
    // ranges and latched dvars"): `set` refuses a value outside the range; while a map runs, a latched dvar keeps its
    // value and the new one waits (printed as "<name> will be changed upon restarting.") until applyLatched. By default
    // sv_maxclients 1..64, latched.
    struct IntDvar {
        int min = 0, max = 0;
        bool latched = false;
    };
    std::map<std::string, IntDvar, CaseLess> intDvars;
    // The `set` command's path (console, rcon, config files): the checks above, then setCvar.
    void setFromConsole(const std::string& name, const std::string& value);
    // The value a latched dvar waits with ("" when none).
    std::string latchedValue(const std::string& name) const;
    // A map load: the waiting value of a latched dvar becomes its value. True when there was one.
    bool applyLatched(const std::string& name);

    // Runs a command buffer: commands separated by newlines or ';' outside quotes.
    void execute(const std::string& text);
    // A line typed by the operator (`source`: "console" for standard input, "window" for the app's server window):
    // logged as the event line `cmd <source>: <line>` (consoleLineForLog), then executed. openiw2 addition: the
    // original's console does not log its input.
    void executeTyped(const std::string& source, const std::string& line);
    // Runs text and returns what it printed.
    std::string capture(const std::string& text);
    void mapRotate();

    // A connectionless `rcon <password> <command…>` line (docs/spec/dedicated.md section 4). Returns the reply
    // texts to send back (each is already `print\n…`); nothing when the request is dropped by the rate limit.
    std::optional<std::vector<std::string>> rcon(const std::string& line, const std::string& from, int64_t nowMs);

    // The info string of the server-info cvars (serverinfo command, getstatus).
    std::string serverInfo() const;

private:
    void command(const std::vector<std::string>& args, const std::string& argsText);
    void out(const std::string& s) { print(s); }
    ConsoleHost& host_;
    int64_t lastRconMs_ = 0;
    bool haveRcon_ = false;
    int execDepth_ = 0;
    size_t execBytes_ = 0;                       // file text run by the current outermost exec
    static constexpr size_t kExecBudget = 1 << 20;
    std::map<std::string, std::string, CaseLess> latched_;
};

} // namespace iw2::net
