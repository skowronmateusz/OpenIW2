// Multiplayer voting, implemented from the spec in docs/spec/mp-vote.md.
#include "game/mpvote.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace iw2::game {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
bool ieq(const std::string& a, const std::string& b) { return lower(a) == lower(b); }

// A name without its colour codes (^ and a digit) and without the characters outside 0x20..0x7e (0x80b7e54).
std::string cleanName(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '^' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
            ++i;
            continue;
        }
        if (static_cast<unsigned char>(s[i]) >= 0x20 && static_cast<unsigned char>(s[i]) <= 0x7e) o += s[i];
    }
    return o;
}

bool wholeNumber(const std::string& s) { return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos && s.size() <= 4; }

// The vote types and the arguments the list message names for them: the nine of the original, then openiw2's additions
// (docs/spec/mp-vote.md "More vote types").
struct VoteType {
    const char* name;
    const char* args;
    bool original;
};
const VoteType kVoteTypes[] = {
    {"map_restart", "", true},
    {"map_rotate", "", true},
    {"map", "<map>", true},
    {"g_gametype", "<gametype>", true},
    {"typemap", "<gametype> <map>", true},
    {"kick", "<name>", true},
    {"clientkick", "<number>", true},
    {"tempBanUser", "<name>", true},
    {"tempBanClient", "<number>", true},
    {"bots", "<0..30>", false},
    {"botskill", "<0..3>", false},
    {"weapon", "<class> <on|off>", false},
    {"weapons", "<preset>", false},
};

// The print after GAME_INVALIDVOTESTRING: the localized heading, then the forms this server takes as literal text.
std::string commandsAre() {
    std::string s = "GAME_VOTECOMMANDSARE\x15";
    bool first = true;
    for (const VoteType& t : kVoteTypes) {
        s += std::string(first ? " " : ", ") + t.name + (*t.args ? std::string(" ") + t.args : std::string());
        first = false;
    }
    return s;
}

struct Preset {
    const char* name;
    const char* list;
    const char* text;
};
const Preset kPresets[] = {
    {"all", "rifle,bolt,sniper,smg,mg,shotgun,grenades", "all weapons"},
    {"nosnipers", "rifle,bolt,smg,mg,shotgun,grenades", "no snipers"},
    {"rifles", "rifle,bolt,grenades", "rifles only"},
    {"smg", "smg,grenades", "SMG only"},
    {"nogrenades", "rifle,bolt,sniper,smg,mg,shotgun", "no grenades"},
};

// The classes of a set in list order, comma separated.
std::string joinClasses(const std::vector<std::string>& have) {
    std::string out;
    for (const std::string& c : voteWeaponClasses())
        if (std::find(have.begin(), have.end(), c) != have.end()) out += (out.empty() ? "" : ",") + c;
    return out;
}

} // namespace

const std::vector<std::string>& voteWeaponClasses() {
    static const std::vector<std::string> v = {"rifle", "bolt", "sniper", "smg", "mg", "shotgun", "grenades"};
    return v;
}

const std::vector<std::string>& voteWeaponPresets() {
    static const std::vector<std::string> v = [] {
        std::vector<std::string> n;
        for (const Preset& p : kPresets) n.push_back(p.name);
        return n;
    }();
    return v;
}

std::string voteWeaponPreset(const std::string& name, std::string* text) {
    for (const Preset& p : kPresets)
        if (ieq(name, p.name)) {
            if (text) *text = p.text;
            return p.list;
        }
    return {};
}

int MpVote::votingClients(const VoteEnv& env) {
    int n = 0;
    for (const VoteClient& c : env.clients)
        if (c.connected && !c.spectator && !c.bot) ++n;
    return n;
}

void MpVote::writeCounts() {
    config_[2] = std::to_string(yes_);
    config_[3] = std::to_string(no_);
}

void MpVote::callVote(int client, const std::vector<std::string>& args, int levelTime, const VoteEnv& env, VoteOut& out) {
    const VoteClient* self = nullptr;
    for (const VoteClient& c : env.clients)
        if (c.num == client) self = &c;
    if (!self || self->bot) return; // openiw2: a bot never calls a vote
    auto say = [&](const std::string& text) { out.prints.push_back({client, text}); };
    auto arg = [&](size_t i) { return i < args.size() ? args[i].substr(0, 255) : std::string(); };

    if (!env.allowVote) return say("GAME_VOTINGNOTENABLED");
    if (env.oldVoting) {
        if (time_ != 0) return say("GAME_VOTEALREADYINPROGRESS");
        // The call counter of the original (limit 3) is never raised by the 1.3 game, so its message cannot appear.
        if (self->spectator) return say("GAME_NOSPECTATORCALLVOTE");
    }
    std::string a1 = arg(1), a2 = arg(2), a3 = arg(3);
    if (a1.find(';') != std::string::npos || a2.find(';') != std::string::npos || a3.find(';') != std::string::npos)
        return say("GAME_INVALIDVOTESTRING");
    if (!env.oldVoting) {
        out.notifies.push_back({client, "call_vote", {a1, a2, a3}});
        return;
    }
    bool known = false, ext = false;
    for (const VoteType& t : kVoteTypes)
        if (ieq(a1, t.name)) (t.original ? known : ext) = true;
    if (!known && !ext) {
        say("GAME_INVALIDVOTESTRING");
        say(commandsAre());
        return;
    }
    // A passed vote that still waits runs now.
    if (runTime_ != 0) {
        runTime_ = 0;
        out.console.push_back(command_);
    }

    std::string command, display;
    auto gametypeText = [&](const std::string& g) {
        std::string d;
        if (env.gametypeInfo) env.gametypeInfo(g, d);
        return "GAME_VOTE_GAMETYPE\x14" + d;
    };
    auto isGametype = [&](const std::string& g) {
        std::string d;
        return env.gametypeInfo && env.gametypeInfo(g, d);
    };
    auto hasMap = [&](const std::string& m) { return env.mapExists && env.mapExists(m); };

    if (ieq(a1, "typemap")) {
        if (!isGametype(a2)) return say("GAME_INVALIDGAMETYPE");
        const std::string shown = gametypeText(a2);
        if (ieq(a2, env.gametype)) a2.clear();
        if (!hasMap(a3)) return say("\x15the server doesn't have that map");
        if (ieq(a3, env.mapname)) a3.clear();
        if (a2.empty() && a3.empty()) return say("GAME_TYPEMAP_NOCHANGE");
        if (!a3.empty()) {
            if (!a2.empty()) {
                command = "g_gametype " + a2 + "; map " + a3;
                display = shown + "\x15 - \x14GAME_VOTE_MAP\x15" + a3;
            } else {
                command = "map " + a3;
                display = "GAME_VOTE_MAP\x15" + a3;
            }
        } else {
            command = "g_gametype " + a2 + "; map_restart";
            display = shown;
        }
    } else if (ieq(a1, "g_gametype")) {
        if (!isGametype(a2)) return say("GAME_INVALIDGAMETYPE");
        command = a1 + " " + a2 + "; map_restart";
        display = gametypeText(a2);
    } else if (ieq(a1, "map_restart")) {
        command = "fast_restart";
        display = "GAME_VOTE_MAPRESTART";
    } else if (ieq(a1, "map_rotate")) {
        command = a1;
        display = "GAME_VOTE_NEXTMAP";
    } else if (ieq(a1, "map")) {
        if (!hasMap(a2)) return say("\x15the server doesn't have that map");
        command = a1 + " " + a2;
        display = "GAME_VOTE_MAP\x15" + a2;
    } else if (known) { // kick, clientkick, tempBanUser, tempBanClient
        const VoteClient* target = nullptr;
        if (ieq(a1, "kick") || ieq(a1, "tempBanUser")) {
            for (const VoteClient& c : env.clients) // the last match in client order
                if (c.num >= 0 && c.num < 64 && c.connected && ieq(cleanName(c.name), a2) && (!target || c.num > target->num)) target = &c;
        } else {
            const int n = std::atoi(a2.c_str());
            if ((n != 0 || a2 == "0") && n >= 0 && n < 64)
                for (const VoteClient& c : env.clients)
                    if (c.num == n && c.connected) target = &c;
        }
        if (!target) return say("GAME_CLIENTNOTONSERVER");
        const bool ban = a1[0] == 't' || a1[0] == 'T';
        command = std::string(ban ? "tempBanClient" : "clientkick") + " \"" + std::to_string(target->num) + "\"";
        display = "GAME_VOTE_KICK\x15(" + std::to_string(target->num) + ")" + target->name;
    } else if (ieq(a1, "bots")) { // ---- openiw2 additions ----
        if (!wholeNumber(a2) || std::atoi(a2.c_str()) > kVoteMaxBots)
            return say("\x15" "callvote bots <0.." + std::to_string(kVoteMaxBots) + ">");
        const int n = std::atoi(a2.c_str());
        int bots = 0, players = 0;
        for (const VoteClient& c : env.clients) (c.bot ? bots : players)++;
        if (n == bots) return say("\x15the server already has " + std::to_string(n) + " bots");
        if (n > env.maxClients - players)
            return say("\x15the server has room for " + std::to_string(std::max(0, env.maxClients - players)) + " bots at most");
        command = "iw2_bots " + std::to_string(n);
        display = "\x15" "bots: " + std::to_string(n);
    } else if (ieq(a1, "botskill")) {
        if (!wholeNumber(a2) || std::atoi(a2.c_str()) > 3) return say("\x15" "callvote botskill <0..3>");
        const int n = std::atoi(a2.c_str());
        if (n == env.botSkill) return say("\x15the bot skill is already " + std::to_string(n));
        command = "iw2_botskill " + std::to_string(n);
        const std::string name = env.botSkillName ? env.botSkillName(n) : std::string();
        display = "\x15" "bot skill: " + std::to_string(n) + (name.empty() ? "" : " (" + name + ")");
    } else { // weapon <class> <on|off>, weapons <preset>
        std::string list;
        if (ieq(a1, "weapon")) {
            const std::string cls = lower(a2), sw = lower(a3);
            const auto& all = voteWeaponClasses();
            const bool on = sw == "on" || sw == "1" || sw == "allow", off = sw == "off" || sw == "0" || sw == "forbid";
            if (std::find(all.begin(), all.end(), cls) == all.end() || (!on && !off))
                return say("\x15" "callvote weapon <rifle|bolt|sniper|smg|mg|shotgun|grenades> <on|off>");
            std::vector<std::string> have = env.weaponsNow;
            const bool has = std::find(have.begin(), have.end(), cls) != have.end();
            if (has == on) return say("\x15" + cls + " is already " + (on ? "allowed" : "forbidden"));
            if (on) have.push_back(cls);
            else have.erase(std::remove(have.begin(), have.end(), cls), have.end());
            list = joinClasses(have);
            display = std::string("\x15") + (on ? "allow " : "forbid ") + cls;
        } else {
            std::string text;
            list = voteWeaponPreset(a2, &text);
            if (list.empty()) {
                std::string names;
                for (const std::string& p : voteWeaponPresets()) names += (names.empty() ? "" : "|") + p;
                return say("\x15" "callvote weapons <" + names + ">");
            }
            if (list == joinClasses(env.weaponsNow)) return say("\x15the weapons are already set so");
            display = "\x15weapons: " + text;
        }
        const std::string err = env.weaponListError ? env.weaponListError(list) : std::string();
        if (!err.empty()) return say("\x15" + err);
        command = "iw2_weapons " + list;
        // openiw2: a class that was allowed and no longer is ends the round at once, so nobody keeps a weapon that is now
        // forbidden (docs/spec/mp-vote.md "More vote types"). A vote that only allows more needs no restart.
        std::vector<std::string> kept;
        for (size_t a = 0; a <= list.size();) {
            size_t b = list.find(',', a);
            if (b == std::string::npos) b = list.size();
            kept.push_back(list.substr(a, b - a));
            a = b + 1;
        }
        for (const std::string& c : env.weaponsNow)
            if (std::find(kept.begin(), kept.end(), c) == kept.end()) {
                command += "; fast_restart";
                break;
            }
    }

    command_ = command;
    display_ = display;
    out.prints.push_back({-1, "GAME_CALLEDAVOTE\x15" + self->name});
    time_ = levelTime + kVoteTimeMs;
    yes_ = 1;
    no_ = 0;
    voted_.reset();
    if (client >= 0 && client < 64) voted_.set(size_t(client));
    config_[0] = std::to_string(time_);
    config_[1] = display_;
    writeCounts();
}

void MpVote::vote(int client, const std::vector<std::string>& args, const VoteEnv& env, VoteOut& out) {
    const VoteClient* self = nullptr;
    for (const VoteClient& c : env.clients)
        if (c.num == client) self = &c;
    if (!self || self->bot) return; // openiw2: a bot never votes
    auto say = [&](const std::string& text) { out.prints.push_back({client, text}); };
    if (env.oldVoting) {
        if (time_ == 0) return say("GAME_NOVOTEINPROGRESS");
        if (voted(client)) return say("GAME_VOTEALREADYCAST");
        if (self->spectator) return say("GAME_NOSPECTATORVOTE");
        say("GAME_VOTECAST");
        if (client >= 0 && client < 64) voted_.set(size_t(client));
    }
    // The three character tests of the original: first character y, or second character Y or 1.
    const std::string a = args.size() > 1 ? args[1].substr(0, 63) : std::string();
    const char c0 = a.empty() ? '\0' : a[0], c1 = a.size() > 1 ? a[1] : '\0';
    const bool yes = c0 == 'y' || c1 == 'Y' || c1 == '1';
    if (!env.oldVoting) {
        out.notifies.push_back({client, "vote", {yes ? "yes" : "no"}});
        return;
    }
    if (yes) {
        ++yes_;
        config_[2] = std::to_string(yes_);
    } else {
        ++no_;
        config_[3] = std::to_string(no_);
    }
}

void MpVote::check(int levelTime, const VoteEnv& env, VoteOut& out) {
    if (!env.oldVoting) return;
    if (runTime_ != 0 && runTime_ < levelTime) {
        runTime_ = 0;
        out.console.push_back(command_);
    }
    if (time_ == 0) return;
    const int voters = votingClients(env);
    bool passed;
    if (levelTime - time_ >= 0) {
        // The abstainers times the weight in the FPU's own precision (the product is not rounded to a float before the
        // ceiling): 5 abstainers at weight 0.2, a float just above 1/5, count as 2.
        const double against = std::ceil(double(voters - (yes_ + no_)) * double(env.abstainWeight)) + double(no_);
        passed = yes_ > int(against);
    } else {
        const int need = voters / 2 + 1;
        if (yes_ >= need) passed = true;
        else if (no_ > voters - need) passed = false;
        else return;
    }
    if (passed) {
        out.prints.push_back({-1, "GAME_VOTEPASSED"});
        runTime_ = levelTime + kVoteRunDelayMs;
    } else {
        out.prints.push_back({-1, "GAME_VOTEFAILED"});
    }
    time_ = 0;
    config_[0].clear();
}

void MpVote::scriptSetString(const std::string& text) {
    config_[1] = text;
    config_[0] = std::to_string(time_);
    writeCounts();
}
void MpVote::scriptSetTime(int time) {
    config_[0] = std::to_string(time);
    writeCounts();
}
void MpVote::scriptSetYes(int n) {
    config_[2] = std::to_string(n);
    config_[3] = std::to_string(no_);
}
void MpVote::scriptSetNo(int n) { config_[3] = std::to_string(n); }

} // namespace iw2::game
