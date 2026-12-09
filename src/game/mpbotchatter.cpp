// Multiplayer bot battle chatter (docs/spec/mp-bots.md "Battle chatter"): the bots call out what they do and see with the
// voice lines of the single player squads. An OpenIW2 extension, implemented from the spec; the original multiplayer has
// no automatic shouts.
#include "audio/sound.h"
#include "game/mpbots.h"
#include "game/world.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace iw2::game {

using script::Value;

namespace {

constexpr int kLines = int(BotLine::Count);
constexpr int kNations = int(BotNation::Count);

const char* const kNationTag[kNations] = {"US", "UK", "RU", "GE"};
const char* const kLineSuffix[kLines] = {"inform_incoming_grenade",  "inform_attacking_grenade",    "inform_reloading_generic",
                                         "inform_reloading_coverme", "inform_killconfirm_infantry", "reaction_casualty_generic",
                                         "threat_infantry_generic",  "threat_infantry_sniper",      "inform_suppressed_generic"};
const char* const kLineName[kLines] = {"grenade incoming", "frag out", "reloading", "cover me", "enemy down", "man down", "spotted", "sniper", "suppressed"};
const char* const kSector[8] = {"north", "northwest", "west", "southwest", "south", "southeast", "east", "northeast"};

// Upper bounds of a line's length per nation (ms): the longest multiplayer variant of the voices used, rounded up
// (test mpbotchatter checks them against the sound files). 0: the nation has no such line.
constexpr int kLineMs[kNations][kLines] = {
    {2200, 2700, 1900, 3000, 2200, 1600, 1550, 2050, 2250}, // US
    {2100, 2100, 2650, 2050, 2200, 1200, 1400, 1850, 2200}, // UK
    {3050, 3400, 2100, 1800, 2600, 0, 1600, 2550, 2250},    // RU
    {2250, 2750, 2750, 2800, 2200, 2450, 1750, 2650, 2150}, // GE
};
constexpr int kDirectionMs[kNations] = {1350, 1900, 1800, 1800};

bool validNation(BotNation n) { return int(n) >= 0 && int(n) < kNations; }
bool validLine(BotLine l) { return int(l) >= 0 && int(l) < kLines; }

// The holes inside the voices used (docs/spec/mp-bots.md "Battle chatter": rows without a sound file).
bool hasLine(BotNation n, int voice, BotLine l) {
    if (n == BotNation::Russian && l == BotLine::ManDown) return false;
    if (n == BotNation::British && voice == 1 && l == BotLine::SpottedSniper) return false;
    return true;
}
bool hasDirection(BotNation n, int voice, int sector) { return !(n == BotNation::Russian && voice == 1 && sector == 3); }

bool voiceOf(BotNation n, int voice) {
    const std::vector<int>& v = botChatterVoices(n);
    return std::find(v.begin(), v.end(), voice) != v.end();
}

enum class Category { Inform, Threat, Reaction };
Category categoryOf(BotLine l) {
    if (l == BotLine::Spotted || l == BotLine::SpottedSniper) return Category::Threat;
    if (l == BotLine::ManDown) return Category::Reaction;
    return Category::Inform;
}
// Reloading and cover me are one kind of line, the two spotted lines another.
int kindOf(BotLine l) {
    if (l == BotLine::CoverMe) return int(BotLine::Reloading);
    if (l == BotLine::SpottedSniper) return int(BotLine::Spotted);
    return int(l);
}

} // namespace

BotNation botNationOf(const std::string& name) {
    if (name == "american") return BotNation::American;
    if (name == "british") return BotNation::British;
    if (name == "russian") return BotNation::Russian;
    if (name == "german") return BotNation::German;
    return BotNation::None;
}

const char* botLineName(BotLine line) { return validLine(line) ? kLineName[int(line)] : ""; }

int botLineMode(BotLine line) { return line == BotLine::Spotted || line == BotLine::SpottedSniper || line == BotLine::Suppressed ? 2 : 1; }

int botLinePriority(BotLine line) {
    switch (line) {
    case BotLine::GrenadeIncoming: return 9;
    case BotLine::FragOut: return 8;
    case BotLine::EnemyDown: return 6;
    case BotLine::ManDown:
    case BotLine::Spotted:
    case BotLine::SpottedSniper: return 5;
    default: return 2;
    }
}

const std::vector<int>& botChatterVoices(BotNation nation) {
    static const std::vector<int> kVoices[kNations] = {{0, 2, 3}, {0, 1, 3}, {0, 1, 3}, {0, 1, 2}};
    static const std::vector<int> kNone;
    return validNation(nation) ? kVoices[int(nation)] : kNone;
}

std::string botChatterAlias(BotNation nation, int voice, BotLine line) {
    if (!validNation(nation) || !validLine(line) || !voiceOf(nation, voice) || !hasLine(nation, voice, line)) return {};
    return std::string(kNationTag[int(nation)]) + "_" + std::to_string(voice) + "_" + kLineSuffix[int(line)];
}

std::string botChatterDirectionAlias(BotNation nation, int voice, int sector) {
    if (!validNation(nation) || sector < 0 || sector > 7 || !voiceOf(nation, voice) || !hasDirection(nation, voice, sector)) return {};
    return std::string(kNationTag[int(nation)]) + "_" + std::to_string(voice) + "_direction_relative_" + kSector[sector];
}

std::vector<std::string> botChatterAliases(BotNation nation) {
    std::vector<std::string> out;
    for (int voice : botChatterVoices(nation)) {
        for (int l = 0; l < kLines; ++l)
            if (std::string a = botChatterAlias(nation, voice, BotLine(l)); !a.empty()) out.push_back(std::move(a));
        for (int s = 0; s < 8; ++s)
            if (std::string a = botChatterDirectionAlias(nation, voice, s); !a.empty()) out.push_back(std::move(a));
    }
    return out;
}

int botChatterLineMs(BotNation nation, BotLine line) { return validNation(nation) && validLine(line) ? kLineMs[int(nation)][int(line)] : 0; }
int botChatterDirectionMs(BotNation nation) { return validNation(nation) ? kDirectionMs[int(nation)] : 0; }

int botCompassSector(float yawDeg, float northYawDeg) {
    float a = std::fmod(yawDeg - northYawDeg, 360.0f);
    if (a < 0) a += 360.0f;
    return int((a + 22.5f) / 45.0f) % 8;
}

BotChatterVerdict botChatterDecide(const BotChatterIn& in, const BotChatterSelf& self, const BotChatterState& st) {
    if (!validLine(in.line) || in.mode < botLineMode(in.line)) return BotChatterVerdict::Off;
    if (!in.gameOn) return BotChatterVerdict::GameOver;
    if (!in.speakerPlaying) return BotChatterVerdict::NotPlaying;
    if (in.lengthMs <= 0) return BotChatterVerdict::NoLine;
    const int64_t now = in.now;
    // The bot itself.
    if (now < self.busyUntilMs + 250) return BotChatterVerdict::SelfBusy;
    if (now < self.startMs + kChatterSelfGapMs) return BotChatterVerdict::SelfCooldown;
    const Category cat = categoryOf(in.line);
    const int kind = kindOf(in.line);
    if (now < self.lineMs[kind] + kChatterSameLineMs) return BotChatterVerdict::SelfCooldown;
    // Its team.
    const bool kindWait = kind == int(BotLine::Reloading) || in.line == BotLine::ManDown || in.line == BotLine::Suppressed;
    // Man down has only the 20 s wait of its kind (the single player reaction wait of 1 s is shorter than that).
    const int catWait = cat == Category::Threat ? kChatterTeamThreatMs : cat == Category::Reaction ? 0 : kChatterTeamInformMs;
    int running = 0, inWindow = 0;
    bool teamNear = false, area = false, cooldown = false;
    for (const BotChatterSpeech& s : st.recent) {
        const float dx = s.pos[0] - in.pos[0], dy = s.pos[1] - in.pos[1], dz = s.pos[2] - in.pos[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (now - s.startMs < kChatterAreaMs && d2 < kChatterAreaDist * kChatterAreaDist) area = true;
        if (s.team != in.team) continue;
        if (s.endMs > now) {
            ++running;
            if (d2 < kChatterTeamNear * kChatterTeamNear) teamNear = true;
        }
        if (now - s.startMs < kChatterRateWindowMs) ++inWindow;
        if (categoryOf(s.line) == cat && now - s.startMs < catWait && in.line != BotLine::GrenadeIncoming) cooldown = true;
        if (kindWait && kindOf(s.line) == kind && now - s.startMs < kChatterTeamLineMs) cooldown = true;
    }
    if (cooldown) return BotChatterVerdict::TeamCooldown;
    if (running >= kChatterTeamVoices || teamNear) return BotChatterVerdict::TeamBusy;
    if (area) return BotChatterVerdict::AreaBusy;
    if (inWindow >= kChatterRateLines) return BotChatterVerdict::RateCap;
    return BotChatterVerdict::Speak;
}

void botChatterCommit(const BotChatterIn& in, BotChatterSelf& self, BotChatterState& st, const std::string& alias, int sector) {
    if (!validLine(in.line)) return;
    self.startMs = in.now;
    self.busyUntilMs = in.now + in.lengthMs;
    self.lineMs[kindOf(in.line)] = in.now;
    std::erase_if(st.recent, [&](const BotChatterSpeech& s) { return s.endMs <= in.now && in.now - s.startMs >= kChatterRateWindowMs; });
    BotChatterSpeech sp;
    sp.client = in.client;
    sp.team = in.team;
    sp.line = in.line;
    sp.pos = in.pos;
    sp.startMs = in.now;
    sp.endMs = in.now + in.lengthMs;
    sp.alias = alias;
    sp.sector = sector;
    st.recent.push_back(sp);
    if (st.log.size() >= 8192) st.log.erase(st.log.begin(), st.log.begin() + 4096);
    st.log.push_back(std::move(sp));
    ++st.lines;
}

// ---- The World's side ----

int World::mpBotChatterMode() const { return std::clamp(int(cvarFloat("bot_chatter", 2.0f)), 0, 2); }

const BotChatterState* World::mpBotChatter() const { return bots_ ? &bots_->chatter : nullptr; }

// A line the bot wants to say `delayMs` from now, dropped unsaid `lifeMs` after that. A line already waiting stays unless
// the new one has a higher priority.
void World::mpBotChatterRequest(MpBot& b, BotLine line, int delayMs, int lifeMs, int sector, bool fromGame) {
    if (!bots_ || !mp_ || size_t(b.client) >= mp_->clients.size() || mpBotChatterMode() < botLineMode(line)) return;
    if (fromGame && !bots_->chatterAuto) return;
    MpBot::Chatter::Pending& p = b.chatter.pending;
    if (p.valid && botLinePriority(p.line) >= botLinePriority(line)) return;
    p.valid = true;
    p.line = line;
    p.dueMs = timeMs_ + delayMs;
    p.expireMs = p.dueMs + lifeMs;
    p.spawnCount = mp_->clients[size_t(b.client)].spawnCount;
    p.sector = sector;
}

void World::mpBotSay(int client, BotLine line, int sector) {
    if (MpBot* b = mpBot(client)) mpBotChatterRequest(*b, line, 0, 500, sector, false);
}

void World::mpBotChatterSetAuto(bool enabled) {
    if (bots_) bots_->chatterAuto = enabled;
}

// The team the chatter rules count a bot to: its session team in a team game, 0 (all bots together) in dm.
int World::mpBotChatterTeam(const MpBot& b) const {
    if (mp_->gametype == "dm" || size_t(b.client) >= bots_->clients.size()) return 0;
    return bots_->clients[size_t(b.client)].team;
}

// An enemy's frag grenade the bot heard land close by: one bot of a team warns of a grenade.
void World::mpBotChatterGrenade(MpBot& b, const Entity& grenade, int reactMs) {
    if (!grenade.grenade || mpBotChatterMode() < 1) return;
    const int delay = std::min(reactMs, 500);
    if (timeMs_ + delay + 300 > grenade.grenade->explodeMs) return; // it goes off before the line would be out
    const int team = mpBotChatterTeam(b);
    for (const BotSystem::ChatterGrenade& g : bots_->chatterGrenades)
        if (g.entity == grenade.number && g.team == team) return;
    bots_->chatterGrenades.push_back({grenade.number, team, grenade.grenade->explodeMs + 1000});
    mpBotChatterRequest(b, BotLine::GrenadeIncoming, delay, 600);
}

// The bot starts a reload: reported when an enemy was in sight lately, as a call for cover with a team mate close by.
void World::mpBotChatterReload(MpBot& b) {
    if (!b.enemyVisible && timeMs_ - b.enemySeenMs >= 5000) return;
    BotLine line = BotLine::Reloading;
    if (const int team = mpBotChatterTeam(b); team != 0)
        for (size_t c = 0; c < bots_->clients.size(); ++c) {
            const BotClientInfo& ci = bots_->clients[c];
            if (int(c) == b.client || !ci.playing || ci.team != team) continue;
            const float dx = ci.origin[0] - b.ps.origin[0], dy = ci.origin[1] - b.ps.origin[1], dz = ci.origin[2] - b.ps.origin[2];
            if (dx * dx + dy * dy + dz * dz < 384.0f * 384.0f) {
                line = BotLine::CoverMe;
                break;
            }
        }
    mpBotChatterRequest(b, line, 200, 600);
}

// The bot noticed an enemy by sight while it had none in sight.
void World::mpBotChatterSpotted(MpBot& b, const Entity& enemy, const Vec3& at) {
    if (mpBotChatterMode() < 2) return;
    const std::string weapon = enemy.obj->get("$weapon").toString();
    const bool sniper = !weapon.empty() && weapon != "none" && mpBotWeaponInfo(weapon).cls == "sniper";
    const float yaw = std::atan2(at[1] - b.ps.origin[1], at[0] - b.ps.origin[0]) * 180.0f / 3.14159265f;
    mpBotChatterRequest(b, sniper ? BotLine::SpottedSniper : BotLine::Spotted, 300, 1000, botCompassSector(yaw, northYaw()));
}

// A client died: the bot that killed an enemy confirms it, and in a team game the nearest bot of the victim's team
// within 600 units reacts.
void World::mpBotChatterDeath(Entity& victim, Entity* attacker) {
    if (!bots_ || !mp_ || mpBotChatterMode() < 1) return;
    const int vc = mpClientOf(victim), ac = attacker ? mpClientOf(*attacker) : -1;
    const bool teams = mp_->gametype != "dm";
    const std::string vteam = victim.obj->get("sessionteam").toString();
    if (ac >= 0 && ac != vc && !(teams && attacker->obj->get("sessionteam").toString() == vteam))
        if (MpBot* killer = mpBot(ac)) mpBotChatterRequest(*killer, BotLine::EnemyDown, 1500, 1500);
    if (!teams || vc < 0 || !victim.obj->get("origin").isVector()) return;
    const int team = vteam == "axis" ? 1 : vteam == "allies" ? 2 : 0;
    if (team == 0) return;
    const Vec3 at = victim.obj->get("origin").asVector();
    MpBot* nearest = nullptr;
    float best = 600.0f * 600.0f;
    for (MpBot& b : bots_->bots) {
        if (b.client == vc || !b.psValid || size_t(b.client) >= bots_->clients.size()) continue;
        const BotClientInfo& ci = bots_->clients[size_t(b.client)];
        if (!ci.playing || ci.team != team) continue;
        const float dx = b.ps.origin[0] - at[0], dy = b.ps.origin[1] - at[1], dz = b.ps.origin[2] - at[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < best) best = d2, nearest = &b;
    }
    if (nearest) mpBotChatterRequest(*nearest, BotLine::ManDown, 1500, 1500);
}

// A map_restart: nothing waits and nothing is remembered in the new round (the bots' own state goes with their rebuild).
void World::mpBotChatterReset() {
    if (!bots_) return;
    bots_->chatter.recent.clear();
    bots_->chatterGrenades.clear();
}

// The sound of a line at the speaker: the script sound event for the network clients and the local play of a listen
// server's own player, as the playSound builtin makes them (src/game/sounds.cpp).
void World::mpBotChatterEmit(const Entity& speaker, const std::string& alias) {
    const Value o = speaker.obj->get("origin");
    if (!o.isVector()) return;
    const Vec3 at = o.asVector();
    MpState::EntitySound s;
    s.alias = alias;
    s.at = {std::trunc(at[0]), std::trunc(at[1]), std::trunc(at[2])};
    s.optional = true;
    s.stamp = soundStamp();
    s.speaker = mpClientOf(speaker);
    const std::string played = audio::soundVariantName(alias, s.stamp);
    mp_->entitySounds.push_back(s);
    if (mp_->entitySounds.size() > 512) mp_->entitySounds.erase(mp_->entitySounds.begin(), mp_->entitySounds.begin() + 256);
    ArchivedEvent ev{ArchivedEvent::ScriptSound, alias, {}, s.at};
    ev.owner = speaker.number;
    ev.surface = s.stamp;
    mpArchiveEvent(std::move(ev)); // the killcam replays it (docs/spec/mp-hud.md "Script sounds in the killcam")
    if (!(mp_ && !mpRemote_ && mpLocalInKillcam())) startSound(played, &at, speaker.number);
}

// Once a server frame, after the bots' own frames: the lines and directions that are due.
void World::mpBotChatterFrame() {
    if (!bots_ || !mp_) return;
    const int64_t now = timeMs_;
    const int mode = mpBotChatterMode();
    BotChatterState& st = bots_->chatter;
    std::erase_if(bots_->chatterGrenades, [&](const BotSystem::ChatterGrenade& g) { return g.untilMs < now; });
    const bool gameOn = !vm_.level()->get("mapended").truthy() && !vm_.level()->get("roundended").truthy();
    for (MpBot& b : bots_->bots) {
        MpBot::Chatter& ch = b.chatter;
        if (!ch.pending.valid && !ch.direction.valid) continue;
        if (size_t(b.client) >= mp_->clients.size()) continue;
        const MpClient& cl = mp_->clients[size_t(b.client)];
        Entity* e = cl.ent;
        // Alive in the game now (a shot of this frame may have killed the bot after the clients were gathered).
        const bool playing = cl.state == MpClientState::Active && e && isAlive(*e) && e->obj->get("sessionstate").toString() == "playing";
        if (ch.direction.valid && (now >= ch.direction.dueMs || !playing || !gameOn || mode < 2 || ch.direction.spawnCount != cl.spawnCount)) {
            const MpBot::Chatter::Direction d = std::exchange(ch.direction, {});
            if (playing && gameOn && mode >= 2 && d.spawnCount == cl.spawnCount) {
                mpBotChatterEmit(*e, d.alias);
                BotChatterSpeech sp; // the log's record of the second part (line Count)
                sp.client = b.client;
                sp.team = mpBotChatterTeam(b);
                sp.pos = e->obj->get("origin").isVector() ? e->obj->get("origin").asVector() : Vec3{0, 0, 0};
                sp.startMs = sp.endMs = now;
                sp.alias = d.alias;
                if (st.log.size() >= 8192) st.log.erase(st.log.begin(), st.log.begin() + 4096);
                st.log.push_back(std::move(sp));
            }
        }
        MpBot::Chatter::Pending& p = ch.pending;
        if (!p.valid) continue;
        if (mode == 0 || now > p.expireMs || !playing || p.spawnCount != cl.spawnCount) {
            p = {};
            continue;
        }
        if (now < p.dueMs) continue;
        // The bot's nation and voice.
        std::string team;
        if (const Value pers = e->obj->get("pers"); pers.isArray())
            if (const Value* v = std::get<script::ArrayPtr>(pers.v)->get(script::ArrayKey{true, 0, "team"}); v && v->isDefined()) team = v->toString();
        const BotNation nation = team == "allies" || team == "axis" ? botNationOf(vm_.game()->get(team).toString()) : BotNation::None;
        if (nation != ch.nation || ch.voice < 0) {
            ch.nation = nation;
            ch.voice = -1;
            int fewest = 1 << 30;
            for (int voice : botChatterVoices(nation)) {
                int used = 0;
                for (const MpBot& o : bots_->bots) used += (&o != &b && o.chatter.nation == nation && o.chatter.voice == voice) ? 1 : 0;
                if (used < fewest) fewest = used, ch.voice = voice;
            }
        }
        BotLine line = p.line;
        std::string alias = botChatterAlias(nation, ch.voice, line);
        if (alias.empty() && line == BotLine::SpottedSniper) alias = botChatterAlias(nation, ch.voice, line = BotLine::Spotted);
        if (alias.empty() || !soundExists(alias)) {
            p = {};
            continue;
        }
        std::string direction;
        if (categoryOf(line) == Category::Threat && p.sector >= 0) {
            direction = botChatterDirectionAlias(nation, ch.voice, p.sector);
            if (!direction.empty() && !soundExists(direction)) direction.clear();
        }
        BotChatterIn in;
        in.mode = mode;
        in.gameOn = gameOn;
        in.speakerPlaying = playing;
        in.client = b.client;
        in.team = mpBotChatterTeam(b);
        in.pos = e->obj->get("origin").isVector() ? e->obj->get("origin").asVector() : Vec3{0, 0, 0};
        in.now = now;
        in.line = line;
        const int firstMs = botChatterLineMs(nation, line);
        in.lengthMs = direction.empty() ? firstMs : firstMs + kChatterPartGapMs + botChatterDirectionMs(nation);
        const BotChatterVerdict v = botChatterDecide(in, ch.self, st);
        if (v == BotChatterVerdict::Speak) {
            mpBotChatterEmit(*e, alias);
            botChatterCommit(in, ch.self, st, alias, direction.empty() ? -1 : p.sector);
            if (!direction.empty()) ch.direction = {true, direction, now + firstMs + kChatterPartGapMs, cl.spawnCount};
            p = {};
        } else if (v == BotChatterVerdict::Off || v == BotChatterVerdict::GameOver || v == BotChatterVerdict::NotPlaying || v == BotChatterVerdict::NoLine) {
            p = {};
        } // else: tried again until its life is over
    }
}

} // namespace iw2::game
