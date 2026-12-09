// Battle chatter of the multiplayer bots (docs/spec/mp-bots.md "Battle chatter").
//   (no argument)  the decision table (botChatterDecide / botChatterCommit), the alias tables and the compass; with the game
//                  data (IW2_MAIN) also: every alias the bots can emit loads in multiplayer with a sound file behind every
//                  variant and no variant longer than the table's bound; the mixer still starts an announcer line and a
//                  quick message while chatter fills the stream pool; and lines in a running game (who may speak, what a
//                  client would hear, the cvar, deaths, the end of a round, a restart).
//   budget         for every map and gametype the sound names fit: the map's precached ones, both nations' quick
//                  messages, the whole chatter set and 48 spare, with 32 to spare.
//   pure           the same game with bot_chatter 0 and 2: the bots end at the same places with the same counters.
//   soak <gametype> 31 bots for IW2_CHATTER_SOAK_SECONDS (600) game seconds with bot_chatter 2: the limits hold for every
//                  line that was said.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "audio/sound.h"
#include "fs/vfs.h"
#include "game/mpbots.h"
#include "game/world.h"
#include "netgame/worldgame.h"

namespace {

int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

using namespace iw2;
using namespace iw2::game;
using V = BotChatterVerdict;

BotChatterIn request(int client, int team, BotLine line, int64_t now, script::Vec3 pos = {0, 0, 0}, int mode = 2) {
    BotChatterIn in;
    in.mode = mode;
    in.client = client;
    in.team = team;
    in.line = line;
    in.now = now;
    in.pos = pos;
    in.lengthMs = 2500;
    return in;
}

// A team's bots at places far from each other (beyond the 1500 units within which a team's running line blocks another).
script::Vec3 farPlace(int i) { return {float(i) * 5000.0f, 0, 0}; }

void decisionTable() {
    // The cvar and the state of the game and the speaker.
    {
        BotChatterSelf self;
        BotChatterState st;
        CHECK(botChatterDecide(request(1, 1, BotLine::FragOut, 1000), self, st) == V::Speak);
        CHECK(botChatterDecide(request(1, 1, BotLine::FragOut, 1000, {}, 0), self, st) == V::Off);
        CHECK(botChatterDecide(request(1, 1, BotLine::FragOut, 1000, {}, 1), self, st) == V::Speak);
        for (BotLine l : {BotLine::GrenadeIncoming, BotLine::FragOut, BotLine::Reloading, BotLine::CoverMe, BotLine::EnemyDown, BotLine::ManDown}) {
            CHECK(botLineMode(l) == 1);
            CHECK(botChatterDecide(request(1, 1, l, 1000, {}, 1), self, st) == V::Speak);
            CHECK(botChatterDecide(request(1, 1, l, 1000, {}, 0), self, st) == V::Off);
        }
        for (BotLine l : {BotLine::Spotted, BotLine::SpottedSniper, BotLine::Suppressed}) {
            CHECK(botLineMode(l) == 2);
            CHECK(botChatterDecide(request(1, 1, l, 1000, {}, 1), self, st) == V::Off);
            CHECK(botChatterDecide(request(1, 1, l, 1000, {}, 2), self, st) == V::Speak);
        }
        BotChatterIn in = request(1, 1, BotLine::FragOut, 1000);
        in.gameOn = false; // intermission, or the round has ended
        CHECK(botChatterDecide(in, self, st) == V::GameOver);
        in = request(1, 1, BotLine::FragOut, 1000);
        in.speakerPlaying = false; // dead, spectating
        CHECK(botChatterDecide(in, self, st) == V::NotPlaying);
        in = request(1, 1, BotLine::FragOut, 1000);
        in.lengthMs = 0; // the voice has no such line
        CHECK(botChatterDecide(in, self, st) == V::NoLine);
        in = request(1, 1, BotLine::Count, 1000);
        CHECK(botChatterDecide(in, self, st) == V::Off);
    }
    // One bot: no overlap, 6 s between its lines, 20 s before the same line.
    {
        BotChatterSelf self;
        BotChatterState st, none; // `none`: the team has said nothing (the bot's own rules alone)
        const BotChatterIn first = request(1, 1, BotLine::FragOut, 10000);
        botChatterCommit(first, self, st, "x");
        CHECK(st.lines == 1 && st.recent.size() == 1 && st.log.size() == 1 && st.log[0].alias == "x" && st.log[0].endMs == 12500);
        CHECK(botChatterDecide(request(1, 1, BotLine::EnemyDown, 10050), self, none) == V::SelfBusy);
        CHECK(botChatterDecide(request(1, 1, BotLine::EnemyDown, 12500), self, none) == V::SelfBusy);     // the line's bound
        CHECK(botChatterDecide(request(1, 1, BotLine::EnemyDown, 12749), self, none) == V::SelfBusy);     // ... and 250 ms
        CHECK(botChatterDecide(request(1, 1, BotLine::EnemyDown, 12750), self, none) == V::SelfCooldown);
        CHECK(botChatterDecide(request(1, 1, BotLine::EnemyDown, 15999), self, none) == V::SelfCooldown);
        CHECK(botChatterDecide(request(1, 1, BotLine::EnemyDown, 16000), self, none) == V::Speak);
        CHECK(botChatterDecide(request(1, 1, BotLine::FragOut, 16000), self, none) == V::SelfCooldown);   // the same line
        CHECK(botChatterDecide(request(1, 1, BotLine::FragOut, 29999), self, none) == V::SelfCooldown);
        CHECK(botChatterDecide(request(1, 1, BotLine::FragOut, 30000), self, none) == V::Speak);
        // Reloading and cover me are one line.
        BotChatterSelf r;
        botChatterCommit(request(2, 1, BotLine::Reloading, 0), r, st);
        CHECK(botChatterDecide(request(2, 1, BotLine::CoverMe, 10000), r, none) == V::SelfCooldown);
        CHECK(botChatterDecide(request(2, 1, BotLine::CoverMe, 20000), r, none) == V::Speak);
        // So are the two spotted lines.
        BotChatterSelf t;
        botChatterCommit(request(3, 1, BotLine::Spotted, 0), t, st);
        CHECK(botChatterDecide(request(3, 1, BotLine::SpottedSniper, 8000), t, none) == V::SelfCooldown);
        CHECK(botChatterDecide(request(3, 1, BotLine::SpottedSniper, 19999), t, none) == V::SelfCooldown);
        CHECK(botChatterDecide(request(3, 1, BotLine::SpottedSniper, 20000), t, none) == V::Speak);
        CHECK(botChatterDecide(request(3, 1, BotLine::FragOut, 6000), t, none) == V::Speak); // a report is not held by the spotted wait
    }
    // One team: 8 s between reports (the grenade warning excepted), 8 s between spotted lines, 20 s between reload reports,
    // man down calls and suppressed calls. The other team is not held.
    {
        BotChatterSelf a, b, c, d, e;
        BotChatterState st;
        botChatterCommit(request(1, 1, BotLine::FragOut, 0, farPlace(0)), a, st);
        CHECK(botChatterDecide(request(2, 1, BotLine::EnemyDown, 4000, farPlace(1)), b, st) == V::TeamCooldown);
        CHECK(botChatterDecide(request(2, 1, BotLine::GrenadeIncoming, 4000, farPlace(1)), b, st) == V::Speak);
        CHECK(botChatterDecide(request(2, 1, BotLine::Spotted, 4000, farPlace(1)), b, st) == V::Speak);  // another kind of line
        CHECK(botChatterDecide(request(2, 1, BotLine::ManDown, 4000, farPlace(1)), b, st) == V::Speak);
        CHECK(botChatterDecide(request(9, 2, BotLine::EnemyDown, 4000, farPlace(1)), e, st) == V::Speak); // the other team
        CHECK(botChatterDecide(request(2, 1, BotLine::EnemyDown, 7999, farPlace(1)), b, st) == V::TeamCooldown);
        CHECK(botChatterDecide(request(2, 1, BotLine::EnemyDown, 8000, farPlace(1)), b, st) == V::Speak);
        botChatterCommit(request(2, 1, BotLine::Reloading, 8000, farPlace(1)), b, st);
        CHECK(botChatterDecide(request(3, 1, BotLine::CoverMe, 18000, farPlace(2)), c, st) == V::TeamCooldown);
        CHECK(botChatterDecide(request(3, 1, BotLine::FragOut, 18000, farPlace(2)), c, st) == V::Speak);
        CHECK(botChatterDecide(request(3, 1, BotLine::Reloading, 28000, farPlace(2)), c, st) == V::Speak);
        botChatterCommit(request(3, 1, BotLine::Spotted, 30000, farPlace(2)), c, st);
        CHECK(botChatterDecide(request(4, 1, BotLine::SpottedSniper, 37999, farPlace(3)), d, st) == V::TeamCooldown);
        CHECK(botChatterDecide(request(4, 1, BotLine::SpottedSniper, 38000, farPlace(3)), d, st) == V::Speak);
        botChatterCommit(request(4, 1, BotLine::ManDown, 40000, farPlace(3)), d, st);
        CHECK(botChatterDecide(request(1, 1, BotLine::ManDown, 59999, farPlace(0)), a, st) == V::TeamCooldown);
        CHECK(botChatterDecide(request(1, 1, BotLine::ManDown, 60000, farPlace(0)), a, st) == V::Speak);
        botChatterCommit(request(1, 1, BotLine::Suppressed, 70000, farPlace(0)), a, st);
        CHECK(botChatterDecide(request(2, 1, BotLine::Suppressed, 89999, farPlace(1)), b, st) == V::TeamCooldown);
        CHECK(botChatterDecide(request(2, 1, BotLine::Suppressed, 90000, farPlace(1)), b, st) == V::Speak);
    }
    // One speaker near by, two in the whole team; any team's line holds its surroundings for 2 s.
    {
        BotChatterSelf a, b, c, d;
        BotChatterState st;
        botChatterCommit(request(1, 1, BotLine::ManDown, 0, {0, 0, 0}), a, st); // runs until 2500
        CHECK(botChatterDecide(request(2, 1, BotLine::Spotted, 2100, {1000, 0, 0}), b, st) == V::TeamBusy);   // within 1500 units
        CHECK(botChatterDecide(request(2, 1, BotLine::Spotted, 2499, {1499, 0, 0}), b, st) == V::TeamBusy);
        CHECK(botChatterDecide(request(2, 1, BotLine::Spotted, 2100, {1600, 0, 0}), b, st) == V::Speak);      // far enough: a second line
        CHECK(botChatterDecide(request(2, 1, BotLine::Spotted, 2500, {1000, 0, 0}), b, st) == V::Speak);      // the first one is over
        botChatterCommit(request(2, 1, BotLine::Spotted, 2100, {3000, 0, 0}), b, st);
        CHECK(botChatterDecide(request(3, 1, BotLine::FragOut, 2200, {9000, 0, 0}), c, st) == V::TeamBusy);   // two lines of the team run
        CHECK(botChatterDecide(request(3, 2, BotLine::FragOut, 2200, {9000, 0, 0}), c, st) == V::Speak);      // the other team's first
        CHECK(botChatterDecide(request(3, 1, BotLine::FragOut, 2500, {9000, 0, 0}), c, st) == V::Speak);      // one of the two is over
        // The other team beside a line that has just started.
        CHECK(botChatterDecide(request(4, 2, BotLine::FragOut, 1999, {500, 0, 0}), d, st) == V::AreaBusy);
        CHECK(botChatterDecide(request(4, 2, BotLine::FragOut, 1999, {0, 599, 0}), d, st) == V::AreaBusy);
        CHECK(botChatterDecide(request(4, 2, BotLine::FragOut, 1999, {0, 601, 0}), d, st) == V::Speak);
        CHECK(botChatterDecide(request(4, 2, BotLine::FragOut, 2000, {500, 0, 0}), d, st) == V::Speak);
    }
    // At most 6 lines of a team in 30 s (grenade warnings of six bots: the report wait does not hold them).
    {
        BotChatterState st;
        std::vector<BotChatterSelf> bots(8);
        for (int i = 0; i < 6; ++i) {
            const BotChatterIn in = request(i, 1, BotLine::GrenadeIncoming, i * 4000, farPlace(i));
            CHECK(botChatterDecide(in, bots[size_t(i)], st) == V::Speak);
            botChatterCommit(in, bots[size_t(i)], st);
        }
        CHECK(botChatterDecide(request(6, 1, BotLine::GrenadeIncoming, 24000, farPlace(6)), bots[6], st) == V::RateCap);
        CHECK(botChatterDecide(request(6, 1, BotLine::GrenadeIncoming, 29999, farPlace(6)), bots[6], st) == V::RateCap);
        CHECK(botChatterDecide(request(6, 2, BotLine::GrenadeIncoming, 24000, farPlace(6)), bots[6], st) == V::Speak); // the other team
        CHECK(botChatterDecide(request(6, 1, BotLine::GrenadeIncoming, 30000, farPlace(6)), bots[6], st) == V::Speak); // the first left the window
        // The memory does not grow without bound: lines over and out of the window go when the next is recorded.
        botChatterCommit(request(6, 1, BotLine::GrenadeIncoming, 200000, farPlace(6)), bots[6], st);
        CHECK(st.recent.size() == 1 && st.log.size() == 7 && st.lines == 7);
    }
    // dm: every bot counts to the one team 0.
    {
        BotChatterSelf a, b;
        BotChatterState st;
        botChatterCommit(request(1, 0, BotLine::Reloading, 0, farPlace(0)), a, st);
        CHECK(botChatterDecide(request(2, 0, BotLine::Reloading, 10000, farPlace(1)), b, st) == V::TeamCooldown);
        CHECK(botChatterDecide(request(2, 0, BotLine::EnemyDown, 5000, farPlace(1)), b, st) == V::TeamCooldown);
        CHECK(botChatterDecide(request(2, 0, BotLine::EnemyDown, 8000, farPlace(1)), b, st) == V::Speak);
    }
    // Priorities of the line that waits.
    CHECK(botLinePriority(BotLine::GrenadeIncoming) > botLinePriority(BotLine::FragOut));
    CHECK(botLinePriority(BotLine::FragOut) > botLinePriority(BotLine::EnemyDown));
    CHECK(botLinePriority(BotLine::EnemyDown) > botLinePriority(BotLine::Spotted));
    CHECK(botLinePriority(BotLine::Spotted) == botLinePriority(BotLine::ManDown));
    CHECK(botLinePriority(BotLine::ManDown) > botLinePriority(BotLine::Reloading));
    CHECK(botLinePriority(BotLine::Reloading) == botLinePriority(BotLine::Suppressed));
}

void tables() {
    CHECK(botNationOf("american") == BotNation::American && botNationOf("british") == BotNation::British);
    CHECK(botNationOf("russian") == BotNation::Russian && botNationOf("german") == BotNation::German);
    CHECK(botNationOf("") == BotNation::None && botNationOf("allies") == BotNation::None);
    for (BotNation n : {BotNation::American, BotNation::British, BotNation::Russian, BotNation::German}) {
        CHECK(botChatterVoices(n).size() == 3);
        const std::vector<std::string> all = botChatterAliases(n);
        CHECK(all.size() <= 51 && all.size() >= 45);
        CHECK(std::set<std::string>(all.begin(), all.end()).size() == all.size());
        for (int voice = 0; voice < 4; ++voice) {
            const bool used = std::count(botChatterVoices(n).begin(), botChatterVoices(n).end(), voice) > 0;
            CHECK(botChatterAlias(n, voice, BotLine::FragOut).empty() == !used);
            CHECK(botChatterDirectionAlias(n, voice, 0).empty() == !used);
        }
        CHECK(botChatterDirectionAlias(n, botChatterVoices(n)[0], -1).empty() && botChatterDirectionAlias(n, botChatterVoices(n)[0], 8).empty());
        for (int l = 0; l < int(BotLine::Count); ++l) {
            bool any = false;
            for (int voice : botChatterVoices(n)) any = any || !botChatterAlias(n, voice, BotLine(l)).empty();
            CHECK(any == (botChatterLineMs(n, BotLine(l)) > 0)); // a bound for every line the nation has, 0 for one it has not
            CHECK(botChatterLineMs(n, BotLine(l)) <= 3500);
        }
        CHECK(botChatterDirectionMs(n) > 0 && botChatterDirectionMs(n) <= 2000);
    }
    CHECK(botChatterAlias(BotNation::American, 0, BotLine::GrenadeIncoming) == "US_0_inform_incoming_grenade");
    CHECK(botChatterAlias(BotNation::German, 2, BotLine::EnemyDown) == "GE_2_inform_killconfirm_infantry");
    CHECK(botChatterDirectionAlias(BotNation::British, 3, 6) == "UK_3_direction_relative_east");
    CHECK(botChatterAlias(BotNation::None, 0, BotLine::FragOut).empty() && botChatterAliases(BotNation::None).empty());
    CHECK(botChatterAlias(BotNation::Russian, 0, BotLine::ManDown).empty());        // no Russian casualty line
    CHECK(botChatterAlias(BotNation::British, 1, BotLine::SpottedSniper).empty()); // the holes of the voices used
    CHECK(botChatterDirectionAlias(BotNation::Russian, 1, 3).empty());
    CHECK(botChatterLineMs(BotNation::None, BotLine::FragOut) == 0 && botChatterDirectionMs(BotNation::None) == 0);
    // The compass: sectors of 45 degrees around the map's north, counter-clockwise (north, north-west, west, ...).
    CHECK(botCompassSector(0, 0) == 0 && botCompassSector(22, 0) == 0 && botCompassSector(-22, 0) == 0 && botCompassSector(338, 0) == 0);
    CHECK(botCompassSector(23, 0) == 1 && botCompassSector(45, 0) == 1 && botCompassSector(90, 0) == 2 && botCompassSector(135, 0) == 3);
    CHECK(botCompassSector(180, 0) == 4 && botCompassSector(-180, 0) == 4 && botCompassSector(225, 0) == 5 && botCompassSector(270, 0) == 6);
    CHECK(botCompassSector(-90, 0) == 6 && botCompassSector(315, 0) == 7 && botCompassSector(-45, 0) == 7);
    CHECK(botCompassSector(90, 90) == 0 && botCompassSector(0, 90) == 6 && botCompassSector(180, 90) == 2 && botCompassSector(10, 350) == 0);
}

// Every alias the bots can emit, as a multiplayer client loads it: known, a streamed voice line that is no loop, a sound
// file behind every variant, and no variant longer than the bound the server reckons with (or much shorter than it: the
// bound is the pause before a direction).
void data(fs::Vfs& vfs) {
    audio::SoundAliases aliases;
    aliases.load(vfs, "mp_toujane", false, "all_mp");
    int checked = 0, files = 0;
    for (BotNation n : {BotNation::American, BotNation::British, BotNation::Russian, BotNation::German}) {
        std::map<std::string, int> longest; // per line suffix ("direction" for the eight)
        for (int voice : botChatterVoices(n)) {
            auto check = [&](const std::string& alias, int boundMs, const std::string& key) {
                if (alias.empty()) return;
                ++checked;
                const std::vector<audio::SoundAlias>* vs = aliases.variants(alias);
                if (!vs) {
                    std::cerr << "alias not loaded in multiplayer: " << alias << "\n";
                    ++failures;
                    return;
                }
                for (const audio::SoundAlias& a : *vs) {
                    ++files;
                    CHECK(a.channel == "voice" && a.streamed && !a.loop && a.secondary.empty() && a.startDelayMs == 0);
                    CHECK(a.distMax >= 2000.0f);
                    const auto bytes = vfs.read("sound/" + a.file);
                    if (!bytes) {
                        std::cerr << alias << ": no sound file " << a.file << "\n";
                        ++failures;
                        continue;
                    }
                    try {
                        const audio::Wav wav = audio::parseWav(*bytes);
                        const int ms = wav.rate > 0 ? int(std::ceil(double(wav.frames()) * 1000.0 / double(wav.rate))) : 0;
                        if (ms <= 0 || ms > boundMs) {
                            std::cerr << alias << ": " << a.file << " lasts " << ms << " ms, bound " << boundMs << "\n";
                            ++failures;
                        }
                        longest[key] = std::max(longest[key], ms);
                    } catch (const std::exception& e) {
                        std::cerr << alias << ": " << a.file << ": " << e.what() << "\n";
                        ++failures;
                    }
                }
            };
            for (int l = 0; l < int(BotLine::Count); ++l) check(botChatterAlias(n, voice, BotLine(l)), botChatterLineMs(n, BotLine(l)), botLineName(BotLine(l)));
            for (int s = 0; s < 8; ++s) check(botChatterDirectionAlias(n, voice, s), botChatterDirectionMs(n), "direction");
        }
        for (int l = 0; l < int(BotLine::Count); ++l)
            if (const int bound = botChatterLineMs(n, BotLine(l)); bound > 0) {
                const int ms = longest[botLineName(BotLine(l))];
                if (bound - ms > 100) std::cerr << "nation " << int(n) << " " << botLineName(BotLine(l)) << ": bound " << bound << " ms, longest " << ms << "\n";
                CHECK(bound - ms <= 100);
            }
        CHECK(botChatterDirectionMs(n) - longest["direction"] <= 100);
    }
    std::cout << "data: " << checked << " aliases, " << files << " variants\n";
    CHECK(checked >= 190 && files > 500);
}

// The mixer (docs/spec/sound.md): with more chatter running than the bots ever start at once, an announcer line and a
// quick message still start, and an alias the client does not know plays nothing.
void mixer(fs::Vfs& vfs) {
    audio::SoundAliases aliases;
    aliases.load(vfs, "mp_toujane", false, "all_mp");
    audio::Mixer m(vfs, aliases, 48000);
    m.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
    CHECK(aliases.exists("mp_announcer_allieselim") && aliases.exists("US_mp_cmd_followme"));
    // Twelve chatter lines at once around the listener, each from its own speaker: more than the pool of streamed sounds
    // holds, and three times what the limits allow.
    int started = 0, n = 0;
    for (BotNation nation : {BotNation::American, BotNation::German})
        for (int voice : botChatterVoices(nation))
            for (BotLine l : {BotLine::GrenadeIncoming, BotLine::FragOut}) {
                audio::PlayOptions opt;
                opt.owner = 10 + n;
                started += m.play(botChatterAlias(nation, voice, l), audio::Vec3{200.0f + float(n++) * 10.0f, 0, 0}, nullptr, opt) ? 1 : 0;
            }
    CHECK(n == 12 && started == 12);
    const int running = m.active();
    CHECK(running >= 1 && running <= audio::Mixer::kPoolStream);
    CHECK(m.play("mp_announcer_allieselim") != 0); // the announcer
    audio::PlayOptions voice;
    voice.owner = 3;
    CHECK(m.play("US_mp_cmd_followme", audio::Vec3{100, 0, 0}, nullptr, voice) != 0); // a player's quick message
    CHECK(m.active() <= audio::Mixer::kPoolStream + 1);
    // One speaker's next line replaces its last one (the listen server's own player: the bot's entity owns the sound).
    audio::Mixer one(vfs, aliases, 48000);
    one.setListener({0, 0, 0}, {1, 0, 0}, {0, -1, 0});
    audio::PlayOptions bot;
    bot.owner = 7;
    CHECK(one.play("US_0_inform_incoming_grenade", audio::Vec3{100, 0, 0}, nullptr, bot) != 0);
    CHECK(one.play("US_0_inform_reloading_generic", audio::Vec3{100, 0, 0}, nullptr, bot) != 0);
    CHECK(one.active() == 1);
    // An alias the client does not have (a server with other data): nothing plays, nothing breaks.
    CHECK(one.play("US_0_inform_no_such_line", audio::Vec3{100, 0, 0}, nullptr, bot) == 0);
    CHECK(one.active() == 1);
}

struct Heard {
    int64_t ms = 0;
    std::string alias;
    bool positional = false;
    script::Vec3 at{};
    int owner = -1;
};

bool playing(World& w, int client) {
    Entity* e = w.mpClientEntity(client);
    return e && e->obj->get("sessionstate").toString() == "playing" && e->obj->get("health").isNumber() && e->obj->get("health").asFloat() > 0;
}
script::Vec3 originOf(World& w, int client) {
    Entity* e = w.mpClientEntity(client);
    return e && e->obj->get("origin").isVector() ? e->obj->get("origin").asVector() : script::Vec3{0, 0, 0};
}
float dist(const script::Vec3& a, const script::Vec3& b) { return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])); }
std::string teamOf(World& w, int client) {
    Entity* e = w.mpClientEntity(client);
    return e ? e->obj->get("sessionteam").toString() : std::string();
}
bool isDirection(const std::string& alias) { return alias.find("_direction_relative_") != std::string::npos; }

// Lines in a running game: four bots that do not fight (so nothing is said on its own), lines asked for as the game's
// events ask for them.
void world(fs::Vfs& vfs) {
    World w(vfs, "mp_toujane", true);
    w.vm().setLoopGuardIterations(200000u);
    w.cvars["mapname"] = "mp_toujane";
    w.mpSetDedicated();
    w.mpStart("tdm");
    (void)w.mpNav();
    std::vector<Heard> heard;
    w.playSound = [&](const std::string& played, const script::Vec3* at, float*, int owner) {
            const std::string alias = played.substr(0, played.find('#')); // without the variant stamp (audio::soundVariantName)
        // The bots' voices only (the game plays other sounds: a death, a spawn).
        if (alias.size() > 5 && alias[2] == '_' && alias[4] == '_' && alias[3] >= '0' && alias[3] <= '3')
            heard.push_back({w.timeMs(), alias, at != nullptr, at ? *at : script::Vec3{0, 0, 0}, owner});
        return 0;
    };
    std::vector<int> bots;
    for (int i = 0; i < 6; ++i) {
        const int c = w.mpAddBot();
        CHECK(c >= 0);
        if (c < 0) return;
        bots.push_back(c);
        w.mpBotSetCombat(c, false);
        w.frame();
    }
    auto run = [&](int frames) {
        for (int i = 0; i < frames; ++i) w.frame();
    };
    auto allPlaying = [&] {
        for (int c : bots)
            if (!playing(w, c)) return false;
        return true;
    };
    for (int i = 0; i < 400 && !allPlaying(); ++i) w.frame();
    CHECK(allPlaying());
    if (!allPlaying()) return;
    run(20);
    heard.clear();
    (void)w.mpTakeEntitySounds();
    const BotChatterState* st = w.mpBotChatter();
    CHECK(st != nullptr);
    if (!st) return;
    CHECK(w.mpBotChatterMode() == 2); // the default
    w.cvars["bot_chatter"] = "1";     // until the cvar part: no enemy calls of their own between the lines the test asks for
    CHECK(st->lines == 0);            // bots that do not fight say nothing on their own

    // A line: one sound at the speaker for the server's own player, owned by the speaker's entity, and one optional script
    // sound event for the network clients at the same (whole unit) place.
    const int a = bots[0];
    const script::Vec3 at = originOf(w, a);
    w.mpBotSay(a, BotLine::FragOut);
    run(1);
    const MpBot* ba = w.mpBot(a);
    CHECK(ba && ba->chatter.voice >= 0 && ba->chatter.nation != BotNation::None);
    if (!ba) return;
    const std::string alias = botChatterAlias(ba->chatter.nation, ba->chatter.voice, BotLine::FragOut);
    CHECK(ba->chatter.nation == botNationOf(w.vm().game()->get(teamOf(w, a)).toString()));
    CHECK(heard.size() == 1);
    if (heard.size() == 1) {
        CHECK(heard[0].alias == alias && !alias.empty());
        CHECK(heard[0].positional && dist(heard[0].at, at) < 32.0f);
        CHECK(heard[0].owner == w.mpClientEntity(a)->number);
    }
    {
        const auto ev = w.mpTakeEntitySounds();
        CHECK(ev.size() == 1);
        if (ev.size() == 1) {
            CHECK(ev[0].alias == alias && ev[0].optional && !ev[0].master);
            CHECK(ev[0].at[0] == std::trunc(ev[0].at[0]) && dist(ev[0].at, at) < 32.0f);
        }
    }
    CHECK(st->lines == 1 && st->log.size() == 1 && st->log[0].client == a && st->log[0].line == BotLine::FragOut && st->log[0].alias == alias);
    CHECK(w.precached("sound").empty() || std::count(w.precached("sound").begin(), w.precached("sound").end(), alias) == 0); // not a precached name
    // The same bot again at once, with another line: not while it speaks, and not within its life (500 ms) after.
    w.mpBotSay(a, BotLine::EnemyDown);
    run(20);
    CHECK(heard.size() == 1 && st->lines == 1);

    // Voices: the bots of a nation are spread over its three voices.
    std::map<std::pair<int, int>, int> voices;
    int said = 0;
    for (size_t i = 1; i < bots.size(); ++i) {
        run(200); // past every wait of the team
        const size_t before = heard.size();
        w.mpBotSay(bots[i], BotLine::EnemyDown);
        run(2);
        CHECK(heard.size() == before + 1);
        said += heard.size() == before + 1 ? 1 : 0;
    }
    for (int c : bots)
        if (const MpBot* b = w.mpBot(c); b && b->chatter.voice >= 0) ++voices[{int(b->chatter.nation), b->chatter.voice}];
    CHECK(said == int(bots.size()) - 1);
    for (const auto& [k, count] : voices) CHECK(count == 1); // six bots, two nations, three voices each: nobody shares one
    CHECK(voices.size() == bots.size());

    // The cvar: 0 nothing; 1 no enemy calls; 2 an enemy call with its direction as a second sound after the first one's bound.
    // From here on only the lines the test asks for: with bot_chatter 2 the bots call out each other on their own.
    w.mpBotChatterSetAuto(false);
    run(400);
    heard.clear();
    const int64_t linesBefore = st->lines;
    w.cvars["bot_chatter"] = "0";
    CHECK(w.mpBotChatterMode() == 0);
    w.mpBotSay(a, BotLine::FragOut);
    run(20);
    CHECK(heard.empty() && st->lines == linesBefore);
    w.cvars["bot_chatter"] = "1";
    w.mpBotSay(a, BotLine::Spotted, 0);
    w.mpBotSay(a, BotLine::Suppressed);
    run(20);
    CHECK(heard.empty() && st->lines == linesBefore);
    w.cvars["bot_chatter"] = "7"; // clamped
    CHECK(w.mpBotChatterMode() == 2);
    w.cvars["bot_chatter"] = "2";
    const int b = bots[1]; // a bot whose voice has every direction (the test map's nations are British and German)
    const MpBot* bb = w.mpBot(b);
    w.mpBotSay(b, BotLine::Spotted, 6);
    const int64_t t0 = w.timeMs();
    run(80);
    CHECK(heard.size() == 2);
    if (heard.size() == 2 && bb) {
        const int firstMs = botChatterLineMs(bb->chatter.nation, BotLine::Spotted);
        CHECK(heard[0].alias == botChatterAlias(bb->chatter.nation, bb->chatter.voice, BotLine::Spotted));
        CHECK(heard[1].alias == botChatterDirectionAlias(bb->chatter.nation, bb->chatter.voice, 6));
        CHECK(heard[0].ms - t0 <= 50);
        CHECK(heard[1].ms - heard[0].ms >= firstMs + kChatterPartGapMs && heard[1].ms - heard[0].ms <= firstMs + kChatterPartGapMs + 50);
        CHECK(heard[1].owner == heard[0].owner && heard[1].positional);
    }
    CHECK(st->lines == linesBefore + 1); // one line of two parts
    CHECK(!st->log.empty() && st->log.back().line == BotLine::Count && isDirection(st->log.back().alias));
    (void)w.mpTakeEntitySounds();

    // The game over (intermission) or between two rounds: nothing is said, and a direction under way is dropped.
    run(400);
    heard.clear();
    for (const char* flag : {"mapended", "roundended"}) {
        w.mpBotSay(b, BotLine::Spotted, 6);
        run(2);
        CHECK(heard.size() == 1);
        w.vm().level()->set(flag, script::Value(int32_t(1)));
        w.mpBotSay(a, BotLine::FragOut);
        run(80);
        CHECK(heard.size() == 1); // neither the direction nor the other bot's line
        w.vm().level()->set(flag, script::Value(int32_t(0)));
        run(400);
        CHECK(heard.size() == 1); // and they do not come later
        heard.clear();
    }

    // The dead do not speak: a line that waits dies with the bot, in mid-line the direction is dropped, and neither comes
    // back with the next life.
    w.mpBotSay(b, BotLine::Spotted, 6);
    run(2);
    CHECK(heard.size() == 1);
    w.mpDebugDamage(b, -1, 1000, "MOD_SUICIDE");
    CHECK(!playing(w, b));
    w.mpBotSay(b, BotLine::FragOut);
    run(400);
    CHECK(playing(w, b)); // it has respawned
    CHECK(heard.size() == 1);
    heard.clear();

    w.cvars["bot_chatter"] = "1";
    w.mpBotChatterSetAuto(true);
    // A kill: the killer confirms it 1.5 s later, the nearest team mate of the victim reacts 1.5 s later (when its
    // nation has that line). Both are dropped when the speaker dies first.
    {
        int killer = -1, victim = -1, mate = -1;
        for (int c : bots)
            for (int d : bots)
                for (int m : bots)
                    if (killer < 0 && c != d && d != m && c != m && teamOf(w, c) != teamOf(w, d) && teamOf(w, d) == teamOf(w, m)) killer = c, victim = d, mate = m;
        CHECK(killer >= 0);
        if (killer >= 0) {
            // The mate stands beside the victim; the killer is far from both (the lines must not hold each other).
            Entity* ve = w.mpClientEntity(victim);
            Entity* me = w.mpClientEntity(mate);
            const script::Vec3 vo = originOf(w, victim);
            me->obj->set("origin", script::Value(script::Vec3{vo[0] + 48.0f, vo[1], vo[2]}));
            (void)ve;
            run(1);
            // Far: both lines come 1.5 s later, the bots walk meanwhile, and a line holds 600 units around it.
            if (dist(originOf(w, killer), originOf(w, victim)) < 1500.0f) {
                std::cout << "world: killer and victim spawned close together, kill lines not checked\n";
            } else {
                const MpBot* kb = w.mpBot(killer);
                const MpBot* mb = w.mpBot(mate);
                const std::string mateTeam = teamOf(w, mate);
                const BotNation mateNation = botNationOf(w.vm().game()->get(mateTeam).toString());
                heard.clear();
                const int64_t tk = w.timeMs();
                w.mpDebugDamage(victim, killer, 1000, "MOD_RIFLE_BULLET");
                CHECK(!playing(w, victim));
                run(28);
                CHECK(heard.empty()); // not before 1.5 s
                run(8);
                int confirms = 0, reactions = 0;
                for (const Heard& h : heard) {
                    CHECK(h.ms - tk >= 1500);
                    if (kb && h.alias == botChatterAlias(kb->chatter.nation, kb->chatter.voice, BotLine::EnemyDown)) ++confirms;
                    if (mb && h.alias == botChatterAlias(mateNation, mb->chatter.voice, BotLine::ManDown)) ++reactions;
                }
                CHECK(confirms == 1);
                CHECK(reactions == (botChatterLineMs(mateNation, BotLine::ManDown) > 0 ? 1 : 0));
                CHECK(int(heard.size()) == confirms + reactions);
                // The killer dies half a second after its next kill: no confirmation, ever.
                run(600);
                for (int i = 0; i < 400 && !allPlaying(); ++i) w.frame();
                heard.clear();
                w.mpDebugDamage(victim, killer, 1000, "MOD_RIFLE_BULLET");
                run(10);
                w.mpDebugDamage(killer, -1, 1000, "MOD_SUICIDE");
                run(300);
                for (const Heard& h : heard) CHECK(!kb || h.alias != botChatterAlias(kb->chatter.nation, kb->chatter.voice, BotLine::EnemyDown));
            }
        }
    }

    w.cvars["bot_chatter"] = "2";
    w.mpBotChatterSetAuto(false);
    // A server without the sound packs does not know the aliases (soundexists): nothing is said.
    for (int i = 0; i < 600 && !allPlaying(); ++i) w.frame();
    run(600);
    heard.clear();
    {
        const auto known = w.soundExists;
        const int64_t before = w.mpBotChatter()->lines;
        w.soundExists = [](const std::string&) { return false; };
        w.mpBotSay(b, BotLine::Spotted, 6);
        w.mpBotSay(a, BotLine::FragOut);
        run(80);
        CHECK(heard.empty() && w.mpBotChatter()->lines == before);
        w.soundExists = known;
    }
    // A bot that is kicked takes its direction with it.
    {
        const int gone = bots.back();
        bots.pop_back();
        run(600);
        heard.clear();
        w.mpBotSay(gone, BotLine::Spotted, 6);
        run(2);
        CHECK(heard.size() == 1);
        w.mpKickBot(gone);
        run(80);
        CHECK(heard.size() == 1);
        CHECK(w.mpBot(gone) == nullptr);
    }
    // A restart of the map: the direction under way and the line waiting are gone, the voices stay.
    for (int i = 0; i < 600 && !allPlaying(); ++i) w.frame();
    run(600);
    heard.clear();
    const int voiceBefore = w.mpBot(b) ? w.mpBot(b)->chatter.voice : -2;
    w.mpBotSay(b, BotLine::Spotted, 6);
    run(2);
    CHECK(heard.size() == 1);
    w.mpBotSay(b, BotLine::EnemyDown); // waits: the bot speaks
    const int restarts = w.mpRestarts();
    CHECK(w.mpQueueFastRestart());
    run(100);
    CHECK(w.mpRestarts() == restarts + 1);
    CHECK(heard.size() == 1);
    CHECK(w.mpBotChatter() && w.mpBotChatter()->recent.empty());
    CHECK(w.mpBot(b) && w.mpBot(b)->chatter.voice == voiceBefore);
    std::cout << "world: " << (w.mpBotChatter() ? w.mpBotChatter()->lines : -1) << " lines\n";
}

const char* const kMaps[] = {"breakout", "brecourt", "burgundy", "carentan",  "dawnville", "decoy",    "downtown",    "farmhouse",
                             "harbor",   "leningrad", "matmata", "railyard", "rhine",     "toujane",  "trainstation"};

// The sound configstrings of every map and gametype hold the map's own names, both nations' quick messages, every alias
// the bots can emit, and 48 more for what the gametype scripts play, with the margin the server keeps free.
int budget(fs::Vfs& vfs) {
    // The quick messages' aliases (docs/spec/mp-chat.md "Quick messages"), by nation tag.
    std::map<std::string, std::set<std::string>> quick;
    if (const auto src = vfs.read("maps/mp/gametypes/_quickmessages.gsc")) {
        const std::string text(src->begin(), src->end());
        const std::regex re("soundalias\\s*=\\s*\"(([A-Z]{2})_mp_[a-z0-9_]+)\"", std::regex::icase);
        for (std::sregex_iterator it(text.begin(), text.end(), re), end; it != end; ++it) quick[(*it)[2].str()].insert((*it)[1].str());
    }
    CHECK(quick.size() == 4);
    for (const auto& [tag, names] : quick) CHECK(names.size() >= 20 && names.size() <= 30);
    auto tagOf = [](BotNation n) { return n == BotNation::German ? "GE" : n == BotNation::Russian ? "RU" : n == BotNation::British ? "UK" : "US"; };
    int worst = 0;
    for (const char* m : kMaps)
        for (const char* gt : {"dm", "tdm", "ctf", "hq", "sd"}) {
            const std::string map = std::string("mp_") + m;
            World host(vfs, map, true);
            host.vm().setLoopGuardIterations(200000u);
            host.cvars["mapname"] = map;
            host.cvars["g_gametype"] = gt;
            host.mpSetDedicated();
            host.mpStart(gt);
            netgame::WorldGame game(&host, map, gt, 7, 64);
            std::set<std::string> names;
            for (const auto& [i, s] : game.configstrings())
                if (i >= netgame::kSoundConfigstrings && i < netgame::kSoundConfigstrings + netgame::kSoundConfigstringCount && !s.empty()) names.insert(s);
            const int own = int(names.size());
            int chatter = 0;
            for (const char* side : {"allies", "axis"}) {
                const BotNation n = botNationOf(host.vm().game()->get(side).toString());
                CHECK(n != BotNation::None);
                for (const std::string& a : quick[tagOf(n)]) names.insert(a);
                for (const std::string& a : botChatterAliases(n)) names.insert(a), ++chatter;
            }
            const int total = int(names.size()) + 48;
            worst = std::max(worst, total);
            if (total > netgame::kSoundConfigstringCount - netgame::kOptionalSoundMargin) {
                std::cerr << map << " " << gt << ": " << own << " own sound names, " << chatter << " chatter, " << total << " in all\n";
                ++failures;
            }
            CHECK(chatter <= 102);
        }
    std::cout << "budget: at most " << worst << " of " << netgame::kSoundConfigstringCount << " sound names (" << netgame::kOptionalSoundMargin << " kept free)\n";
    return failures ? 1 : 0;
}

// 31 bots play for ten game minutes with every line on; each line said is checked against the limits, and against the
// state of the game and of its speaker in that frame.
int soak(fs::Vfs& vfs, const std::string& gametype) {
    const char* secs = std::getenv("IW2_CHATTER_SOAK_SECONDS");
    const int seconds = secs ? std::max(30, std::atoi(secs)) : 600;
    const char* map = "mp_carentan";
    World w(vfs, map, true);
    w.vm().setLoopGuardIterations(200000u);
    w.cvars["mapname"] = map;
    w.cvars["g_gametype"] = gametype;
    w.cvars["bot_chatter"] = "2";
    w.cvars["sv_maxclients"] = "32";
    if (gametype == "sd") w.cvars["scr_sd_roundlength"] = "1.5"; // short rounds: many restarts
    w.mpSetDedicated();
    w.mpStart(gametype);
    (void)w.mpNav();
    for (int i = 0; i < kMaxBots; ++i) {
        CHECK(w.mpAddBot() >= 0);
        w.frame();
    }
    const BotChatterState* st = w.mpBotChatter();
    CHECK(st != nullptr);
    if (!st) return 1;
    const bool teams = gametype != "dm";
    struct Line {
        BotChatterSpeech s;
        bool direction = false;
    };
    std::vector<Line> lines;       // every line said, in order
    std::map<int, int64_t> busy;   // per client: its last line's end
    std::map<int, int64_t> dirDue; // per client: a direction it owes, and when
    int counts[int(BotLine::Count) + 1] = {};
    int restarts = w.mpRestarts(), restartCount = 0, bad = 0, optional = 0, overGame = 0;
    size_t logSeen = 0;
    int64_t logLines = 0;
    auto fail = [&](const std::string& what, const BotChatterSpeech& s) {
        if (++bad <= 20) std::cerr << gametype << " " << w.timeMs() << " ms: " << what << " (client " << s.client << ", " << s.alias << ")\n";
        ++failures;
    };
    const int frames = seconds * 20;
    for (int f = 0; f < frames; ++f) {
        // Before the frame: who is alive in the game, and whether the game runs.
        std::set<int> alive;
        for (size_t c = 0; c < w.mpState().clients.size(); ++c)
            if (playing(w, int(c))) alive.insert(int(c));
        const bool over = w.vm().level()->get("mapended").truthy() || w.vm().level()->get("roundended").truthy();
        overGame += over ? 1 : 0;
        w.frame();
        const int64_t now = w.timeMs();
        if (w.mpRestarts() != restarts) {
            restarts = w.mpRestarts();
            ++restartCount;
            dirDue.clear(); // a restart drops the directions under way
            st = w.mpBotChatter();
            CHECK(st && st->recent.empty());
        }
        for (const auto& ev : w.mpTakeEntitySounds()) optional += ev.optional ? 1 : 0;
        if (st->log.size() < logSeen) logSeen = 0; // the log was cut (not in ten minutes)
        for (; logSeen < st->log.size(); ++logSeen) {
            const BotChatterSpeech& s = st->log[logSeen];
            ++logLines;
            const bool direction = s.line == BotLine::Count;
            ++counts[int(s.line)];
            if (over) fail("a line while the game is over or between rounds", s);
            if (!alive.count(s.client) && !playing(w, s.client)) fail("a line of a bot that is not alive in the game", s);
            if (s.alias.empty()) fail("a line without an alias", s);
            if (direction) {
                const auto it = dirDue.find(s.client);
                if (it == dirDue.end()) fail("a direction nobody owes", s);
                else {
                    if (s.startMs < it->second) fail("a direction before the first part's bound", s);
                    dirDue.erase(it);
                }
                lines.push_back({s, true});
                continue;
            }
            if (teams != (s.team != 0)) fail("the line's team", s);
            // The speaker: not while its last line runs, not within 6 s of it.
            if (const auto it = busy.find(s.client); it != busy.end() && s.startMs < it->second) fail("a bot speaks over its own line", s);
            for (auto it = lines.rbegin(); it != lines.rend() && s.startMs - it->s.startMs < kChatterSelfGapMs; ++it)
                if (!it->direction && it->s.client == s.client) fail("two lines of a bot within 6 s", s);
            busy[s.client] = s.endMs;
            if (s.sector >= 0) dirDue[s.client] = s.endMs - botChatterDirectionMs(botNationOf(w.vm().game()->get(teamOf(w, s.client) == "axis" ? "axis" : "allies").toString()));
            // The team: at most two lines at once, none near a running one, at most 6 in 30 s; any team: the area.
            int running = 1, window = 1;
            for (auto it = lines.rbegin(); it != lines.rend() && s.startMs - it->s.startMs < kChatterRateWindowMs; ++it) {
                if (it->direction) continue;
                const BotChatterSpeech& o = it->s;
                if (s.startMs - o.startMs < kChatterAreaMs && dist(o.pos, s.pos) < kChatterAreaDist) fail("a line beside one that just started", s);
                if (o.team != s.team) continue;
                ++window;
                if (o.endMs > s.startMs) {
                    ++running;
                    if (dist(o.pos, s.pos) < kChatterTeamNear) fail("a line near a running line of the team", s);
                }
            }
            if (running > kChatterTeamVoices) fail("more than two lines of a team at once", s);
            if (window > kChatterRateLines) fail("more than six lines of a team in 30 s", s);
            lines.push_back({s, false});
        }
        (void)now;
    }
    // Per team and minute: the rate.
    std::map<std::pair<int, int64_t>, int> perMinute;
    int most = 0;
    for (const Line& l : lines)
        if (!l.direction) most = std::max(most, ++perMinute[{l.s.team, l.s.startMs / 60000}]);
    CHECK(most <= 2 * kChatterRateLines);
    CHECK(logLines == optional); // every line and direction is one optional sound event, and nothing else is
    CHECK(bad == 0);
    std::cout << gametype << ": " << seconds << " s, " << st->lines << " lines, " << logLines << " sounds, at most " << most
              << " lines of a team in a minute, " << restartCount << " restarts, " << overGame << " frames with the game over\n";
    for (int l = 0; l <= int(BotLine::Count); ++l) std::cout << "  " << (l < int(BotLine::Count) ? botLineName(BotLine(l)) : "direction") << ": " << counts[l] << "\n";
    // The lines do occur (ten minutes of 31 bots).
    if (seconds >= 600) {
        CHECK(counts[int(BotLine::FragOut)] > 0);
        CHECK(counts[int(BotLine::Reloading)] + counts[int(BotLine::CoverMe)] > 0);
        CHECK(counts[int(BotLine::EnemyDown)] > 0);
        CHECK(counts[int(BotLine::Spotted)] + counts[int(BotLine::SpottedSniper)] > 0);
        CHECK(counts[int(BotLine::Count)] > 0);
        CHECK(counts[int(BotLine::GrenadeIncoming)] > 0);
        CHECK(counts[int(BotLine::ManDown)] > 0);
        CHECK(counts[int(BotLine::Suppressed)] > 0);
        if (gametype == "sd") CHECK(restartCount > 0);
    }
    return failures ? 1 : 0;
}

// The chatter changes nothing in the game: the same game with bot_chatter 0 and 2 ends with every bot at the same place
// with the same counters (the chatter draws no random numbers and moves nobody).
int pure(fs::Vfs& vfs) {
    struct End {
        std::vector<script::Vec3> origins;
        std::vector<int> shots, kills, deaths;
        int64_t lines = 0;
    };
    auto play = [&](const char* mode) {
        World w(vfs, "mp_toujane", true);
        w.vm().setLoopGuardIterations(200000u);
        w.cvars["mapname"] = "mp_toujane";
        w.cvars["bot_chatter"] = mode;
        w.mpSetDedicated();
        w.mpStart("tdm");
        (void)w.mpNav();
        std::vector<int> bots;
        for (int i = 0; i < 10; ++i) {
            bots.push_back(w.mpAddBot());
            w.frame();
        }
        for (int f = 0; f < 120 * 20; ++f) w.frame();
        End e;
        for (int c : bots) {
            e.origins.push_back(originOf(w, c));
            const MpBotStats* s = w.mpBotStats(c);
            e.shots.push_back(s ? s->shots : -1);
            e.kills.push_back(s ? s->kills : -1);
            e.deaths.push_back(s ? s->deaths : -1);
        }
        e.lines = w.mpBotChatter() ? w.mpBotChatter()->lines : -1;
        return e;
    };
    const End off = play("0"), on = play("2");
    CHECK(off.lines == 0 && on.lines > 0);
    CHECK(off.shots == on.shots && off.kills == on.kills && off.deaths == on.deaths);
    CHECK(off.origins == on.origins);
    int shots = 0;
    for (int n : on.shots) shots += n;
    std::cout << "pure: " << on.lines << " lines, " << shots << " shots, the same game with and without\n";
    CHECK(shots > 0);
    return failures ? 1 : 0;
}

} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    const char* main = std::getenv("IW2_MAIN");
    if (mode.empty()) {
        decisionTable();
        tables();
    }
    if (!main) {
        std::cout << "IW2_MAIN not set, the tests with the game data skipped\n";
        return failures ? 1 : 0;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(main);
    if (mode == "budget") return budget(vfs);
    if (mode == "pure") return pure(vfs);
    if (mode == "soak") return soak(vfs, argc > 2 ? argv[2] : "tdm");
    data(vfs);
    mixer(vfs);
    world(vfs);
    return failures ? 1 : 0;
}
