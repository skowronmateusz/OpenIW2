// The world side of multiplayer voting (docs/spec/mp-vote.md): the client commands, the count each frame, the script
// built-ins and the openiw2 vote commands. The rules are in src/game/mpvote.cpp.
#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "game/mpbots.h"
#include "game/mpgame.h"
#include "game/world.h"

namespace iw2::game {
namespace {

// Words of a command line: quotes group and are dropped.
std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && static_cast<unsigned char>(text[i]) <= ' ') ++i;
        if (i >= text.size()) break;
        std::string w;
        if (text[i] == '"') {
            ++i;
            while (i < text.size() && text[i] != '"') w += text[i++];
            if (i < text.size()) ++i;
        } else {
            while (i < text.size() && static_cast<unsigned char>(text[i]) > ' ') w += text[i++];
        }
        out.push_back(w);
    }
    return out;
}

std::string lowerText(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

template <class Cvars>
bool cvarOn(const Cvars& cvars, const char* name, bool def) {
    const auto it = cvars.find(name);
    if (it == cvars.end() || it->second.empty()) return def;
    return std::atoi(it->second.c_str()) != 0;
}

} // namespace

// The server's state for the vote rules.
static VoteEnv voteEnv(World& w, const MpState& mp, const fs::Vfs& vfs) {
    VoteEnv env;
    env.allowVote = cvarOn(w.cvars, "g_allowVote", true);
    env.oldVoting = cvarOn(w.cvars, "g_oldVoting", true);
    if (const auto it = w.cvars.find("g_voteAbstainWeight"); it != w.cvars.end() && !it->second.empty())
        env.abstainWeight = std::clamp(float(std::atof(it->second.c_str())), 0.0f, 1.0f);
    env.gametype = mp.gametype;
    if (const auto it = w.cvars.find("mapname"); it != w.cvars.end()) env.mapname = it->second;
    env.maxClients = int(mp.clients.size());
    for (size_t i = 0; i < mp.clients.size(); ++i) {
        const MpClient& cl = mp.clients[i];
        if (cl.state == MpClientState::Free) continue;
        VoteClient c;
        c.num = int(i);
        c.name = cl.name;
        c.connected = cl.state == MpClientState::Active;
        c.spectator = cl.ent && w.mpTeamOf(cl.ent) == 3;
        c.bot = w.mpIsBot(int(i));
        env.clients.push_back(c);
    }
    env.mapExists = [&vfs](const std::string& m) { return !m.empty() && vfs.exists("maps/mp/" + m + ".d3dbsp"); };
    env.gametypeInfo = [&vfs](const std::string& g, std::string& display) {
        if (g.empty() || g[0] == '_' || g.find('/') != std::string::npos) return false;
        const std::string base = "maps/mp/gametypes/" + lowerText(g);
        if (!vfs.exists(base + ".gsc")) return false;
        display = g;
        if (const auto txt = vfs.read(base + ".txt")) { // the display name: the file's first word
            const auto t = words(std::string(txt->begin(), txt->end()));
            if (!t.empty() && !t[0].empty()) display = t[0];
        }
        return true;
    };
    env.botSkill = w.mpBotSkillNow();
    env.botSkillName = [](int n) { return std::string(botSkill(n).name); };
    env.weaponsNow = w.mpWeaponClassesNow();
    env.weaponListError = [](const std::string& list) {
        MpWeaponSelection sel;
        return mpParseWeaponList(list, sel);
    };
    return env;
}

void World::mpServerPrint(int client, const std::string& text) {
    if (!mp_) return;
    for (size_t i = 0; i < mp_->clients.size(); ++i) {
        if (mp_->clients[i].state == MpClientState::Free || (client >= 0 && int(i) != client)) continue;
        if (mpIsBot(int(i))) continue; // nobody reads a bot's prints
        if (int(i) == mp_->localClient) clientCommands_.push_back({"print", text});
        else mp_->clientCommands.push_back({int(i), "e \"" + text + "\""});
    }
}

// What the rules produced: prints, console text, script notifies.
void World::mpVoteApply(const VoteOut& out) {
    for (const auto& [client, text] : out.prints) mpServerPrint(client, text);
    for (const std::string& c : out.console) mp_->consoleCommands.push_back(c);
    for (const VoteOut::Notify& n : out.notifies) {
        Entity* e = mpClientEntity(n.client);
        if (!e) continue;
        std::vector<Value> args;
        for (const std::string& a : n.args) args.push_back(Value(a));
        vm_.notify(e->obj, n.name, args);
        vm_.drainReady();
    }
}

bool World::mpClientCommand(int client, const std::string& text) {
    if (!mp_ || client < 0 || size_t(client) >= mp_->clients.size() || mp_->clients[size_t(client)].state == MpClientState::Free) return false;
    const std::vector<std::string> args = words(text);
    if (args.empty()) return false;
    const std::string cmd = lowerText(args[0]);
    if (cmd != "callvote" && cmd != "vote") return false;
    // A client on the intermission screen has only say, say_team and score (the command dispatcher's check).
    const Entity* e = mp_->clients[size_t(client)].ent;
    if (e && e->obj->get("sessionstate").toString() == "intermission") return true;
    const VoteEnv env = voteEnv(*this, *mp_, vfs_);
    VoteOut out;
    if (cmd == "callvote") mp_->vote.callVote(client, args, int(timeMs_), env, out);
    else mp_->vote.vote(client, args, env, out);
    mpVoteApply(out);
    return true;
}

void World::mpVoteFrame() {
    MpVote& v = mp_->vote;
    if (!v.running() && v.runTime() == 0) return;
    VoteOut out;
    v.check(int(timeMs_), voteEnv(*this, *mp_, vfs_), out);
    mpVoteApply(out);
}

std::vector<std::string> World::mpTakeConsoleCommands() {
    if (!mp_) return {};
    return std::exchange(mp_->consoleCommands, {});
}

std::string World::mpVoteConfig(int i) const { return mp_ && i >= 0 && i < 4 ? mp_->vote.config(i) : std::string(); }
bool World::mpVoted(int client) const { return mp_ && mp_->vote.voted(client); }

// setvotestring / setvotetime / setvoteyescount / setvotenocount: a script's own vote display (g_oldVoting 0).
void World::registerMpVoteBuiltins() {
    vm_.registerBuiltin("setvotestring", [this](script::CallContext& c) {
        if (mp_ && c.argc() > 0) mp_->vote.scriptSetString(c.arg(0).toString());
        return Value();
    });
    auto number = [](script::CallContext& c) {
        const Value& v = c.arg(0);
        return v.isInt() ? v.asInt() : v.isFloat() ? int(v.asFloat()) : std::atoi(v.toString().c_str());
    };
    vm_.registerBuiltin("setvotetime", [this, number](script::CallContext& c) {
        if (mp_ && c.argc() > 0) mp_->vote.scriptSetTime(number(c));
        return Value();
    });
    vm_.registerBuiltin("setvoteyescount", [this, number](script::CallContext& c) {
        if (mp_ && c.argc() > 0) mp_->vote.scriptSetYes(number(c));
        return Value();
    });
    vm_.registerBuiltin("setvotenocount", [this, number](script::CallContext& c) {
        if (mp_ && c.argc() > 0) mp_->vote.scriptSetNo(number(c));
        return Value();
    });
}

// ---- openiw2 vote commands ----

bool World::mpStepBotCount(int target) {
    if (!mp_) return false;
    target = std::clamp(target, 0, kMaxBots);
    const int have = mpBotCount();
    if (have < target) return mpAddBot() >= 0;
    if (have > target) {
        int newest = -1; // the bot with the highest client number goes first
        for (size_t i = 0; i < mp_->clients.size(); ++i)
            if (mp_->clients[i].state != MpClientState::Free && mpIsBot(int(i))) newest = int(i);
        if (newest < 0) return false;
        mpKickBot(newest);
        return true;
    }
    return false;
}

void World::mpApplyBotSkill(int skill) {
    mpSetBotSkill(skill);
    if (!mp_) return;
    for (size_t i = 0; i < mp_->clients.size(); ++i)
        if (mp_->clients[i].state != MpClientState::Free && mpIsBot(int(i))) mpBotSetSkill(int(i), skill);
}

std::vector<std::string> World::mpWeaponClassesNow() {
    std::vector<std::string> out;
    for (const std::string& nation : mpWeaponNations())
        for (const std::string& w : mpAllowedWeapons("weapon_" + nation)) {
            const std::string cls = mpMenuWeaponClass(w);
            if (!cls.empty() && std::find(out.begin(), out.end(), cls) == out.end()) out.push_back(cls);
        }
    auto on = [&](const char* n) {
        const auto it = cvars.find(n);
        return it == cvars.end() || it->second.empty() || std::atoi(it->second.c_str()) != 0;
    };
    if (on("scr_allow_fraggrenades") || on("scr_allow_smokegrenades")) out.push_back("grenades");
    return out;
}

std::string World::mpApplyWeaponList(const std::string& list) {
    MpWeaponSelection sel;
    const std::string err = mpParseWeaponList(list, sel);
    if (!err.empty()) return err;
    cvars["iw2_weaponclasses"] = sel.classesCvar;
    cvars["scr_allow_fraggrenades"] = sel.grenades ? "1" : "0";
    cvars["scr_allow_smokegrenades"] = sel.grenades ? "1" : "0";
    mpSetAllowedWeaponClasses(sel.primaries);
    return {};
}

} // namespace iw2::game
