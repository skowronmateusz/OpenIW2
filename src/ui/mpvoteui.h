// The client side of multiplayer voting (docs/spec/mp-vote.md "Client"): the player list of the kick menu, the uiScripts'
// callvote lines, the vote HUD rows, and openiw2's own vote menus (bots, weapons) with the two entries they add to the
// shipped `callvote` menu.
#pragma once

#include "ui/menu.h"

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace iw2::ui {

constexpr int kFeederPlayerList = 7; // FEEDER_PLAYER_LIST

// FEEDER_PLAYER_LIST (MP 0x533020): the names of the clients without colour codes, in client-number order. The list is
// built again when the row count is asked and 3000 ms have passed since the last time (MP 0x5374fe).
class VotePlayerList {
public:
    // The names by client number ("" for a free slot), below sv_maxclients.
    using Names = std::function<std::vector<std::string>()>;
    int count(int64_t nowMs, const Names& names);
    std::string text(int row) const;
    void select(int row) { selected_ = row; }
    // uiScript voteKick / voteTempBan: the callvote line, empty when no row of the list is selected.
    std::string kickCommand(bool tempBan) const;

private:
    std::vector<std::string> rows_;
    int64_t nextMs_ = 0;
    bool built_ = false;
    int selected_ = 0; // the UI state starts at 0
};

// The two rows of the vote HUD (MP 0x4cb5b0). `display` is the localized display text; yesWord / noWord / voteWord are
// the localized CGAME_YES / CGAME_NO / CGAME_VOTE; yesKey / noKey the key names or the command texts.
struct VoteHud {
    std::string row1, row2;
};
VoteHud voteHudRows(int voteTime, int clientTime, const std::string& display, int yes, int no, bool voted, const std::string& voteWord,
                    const std::string& yesWord, const std::string& noWord, const std::string& yesKey, const std::string& noKey);
constexpr float kVoteHudX = 8.0f, kVoteHudY1 = 200.0f, kVoteHudY2 = 210.0f, kVoteHudScale = 0.2083333283662796f;

// The display text of configstring 16 with every map file name replaced by the map's long name (MP 0x4d0b70): at each
// position the first arena whose map name is a prefix there (any case) is taken.
std::string voteDisplayMapNames(const std::string& text, const std::vector<std::pair<std::string, std::string>>& mapToLongName);

// ---- openiw2 additions (docs/spec/mp-vote.md "Menu entries") ----
namespace voteext {
// openiw2's own menus `iw2_votebots` and `iw2_voteweapons` (menu source text, not from the game files).
std::string menuSource();
// Appends the entries 6 (bots) and 7 (weapons) to the parsed `callvote` menu.
void addCallVoteEntries(Menu& callvote);
// The texts of the menus (keys IW2_VOTE_*), English or Polish (language "polish", Windows-1250).
std::vector<std::pair<std::string, std::string>> localizedStrings(const std::string& language);
// The callvote lines of the menus' uiScripts from their cvars (ui_iw2_vote_bots, ui_iw2_vote_botskill, ui_iw2_vote_class,
// ui_iw2_vote_allow), and the -5 / +5 step of the bot number (0..30).
using GetCvar = std::function<std::string(const std::string&)>;
using SetCvar = std::function<void(const std::string&, const std::string&)>;
std::string botsCommand(const GetCvar& get);
std::string botSkillCommand(const GetCvar& get);
std::string weaponCommand(const GetCvar& get);
void stepBots(int delta, const GetCvar& get, const SetCvar& set);
// The cvars' starting values when a vote menu opens: the server's bot number and skill when known (-1: keep).
void initCvars(const GetCvar& get, const SetCvar& set, int bots, int skill);
} // namespace voteext

} // namespace iw2::ui
