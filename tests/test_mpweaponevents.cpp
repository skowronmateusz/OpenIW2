// The entity events of a player's weapon state changes (docs/spec/net.md section 13 "Entity events"): reload, rechamber
// (the bolt of a bolt-action rifle), raise and put away go into the player's event ring, so other players and the killcam
// hear them. The server's shot of a network client (section 13 "Shot direction and spread": along the shot inputs, the
// spread point by its seed) and the client-hit events of a damage the gametype applies ("Bullet hit events"). Needs
// IW2_MAIN.
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/mpkillcam.h"
#include "game/playerweapon.h"
#include "game/world.h"
#include "netgame/netcombat.h"
#include "netgame/netshot.h"
#include "netgame/spreadcheck.h"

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
using game::PlayerWeapon;
using script::Value;

std::vector<int> stateEvents(PlayerWeapon& w) {
    std::vector<int> out;
    for (const auto& e : w.takeEvents())
        if (e.kind == PlayerWeapon::Event::StateEvent) out.push_back(e.code);
    return out;
}
bool has(const std::vector<int>& v, int code) {
    for (int c : v)
        if (c == code) return true;
    return false;
}
// The angle between two directions, degrees.
float angleBetween(const game::Vec3& a, const game::Vec3& b) {
    const double cx = double(a[1]) * b[2] - double(a[2]) * b[1], cy = double(a[2]) * b[0] - double(a[0]) * b[2],
                 cz = double(a[0]) * b[1] - double(a[1]) * b[0];
    return float(std::atan2(std::sqrt(cx * cx + cy * cy + cz * cz), double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2]) *
                 180.0 / M_PI);
}
game::Vec3 flight(const game::World::FiredBullet& b) { return {b.end[0] - b.start[0], b.end[1] - b.start[1], b.end[2] - b.start[2]}; }

std::vector<int> ringEvents(const game::MpEventRing& r, int fromSeq) {
    std::vector<int> out;
    for (int s = fromSeq; s != r.sequence; s = (s + 1) & 0xff) out.push_back(r.events[size_t(s & 3)]);
    return out;
}

} // namespace

int main() {
    const char* mainDir = std::getenv("IW2_MAIN");
    if (!mainDir) {
        std::cout << "IW2_MAIN not set, skipped\n";
        return 0;
    }
    fs::Vfs vfs;
    vfs.mountDirectory(mainDir);

    // The weapon itself: a kar98k raise (0x9a), the shot's bolt (0xa1), the reload (0x96 / 0x97), the drop (0x9b).
    {
        game::World w(vfs, "mp_toujane", true);
        PlayerWeapon pw;
        pw.lookup = [&](const std::string& n) { return w.weapon(n); };
        const auto* kar = w.weapon("kar98k_mp");
        CHECK(kar != nullptr);
        if (kar) {
            pw.equip("kar98k_mp", *kar);
            CHECK(has(stateEvents(pw), 0x9a));
            PlayerWeapon::Input in;
            in.weapon = "kar98k_mp";
            for (int i = 0; i < 40; ++i) pw.update(0.05f, in); // raised
            (void)pw.takeEvents();
            in.fire = true;
            std::vector<int> ev;
            for (int i = 0; i < 20; ++i) {
                pw.update(0.05f, in);
                for (int c : stateEvents(pw)) ev.push_back(c);
            }
            CHECK(has(ev, 0xa1)); // the bolt after the shot
            in.fire = false;
            for (int i = 0; i < 40; ++i) pw.update(0.05f, in);
            (void)pw.takeEvents();
            in.reload = true;
            pw.update(0.05f, in);
            in.reload = false;
            ev = stateEvents(pw);
            for (int i = 0; i < 10; ++i) {
                pw.update(0.05f, in);
                for (int c : stateEvents(pw)) ev.push_back(c);
            }
            CHECK(has(ev, 0x96) || has(ev, 0x97));
            for (int i = 0; i < 80; ++i) pw.update(0.05f, in);
            (void)pw.takeEvents();
            in.weapon = "luger_mp";
            pw.update(0.05f, in);
            CHECK(has(stateEvents(pw), 0x9b));
        }
    }

    // The server's weapon step of a network client puts them into its ring and the client's archived ring (the killcam).
    {
        game::World w(vfs, "mp_toujane", true);
        w.mpStart("dm");
        const int slot = w.mpConnect("rifleman");
        w.mpBegin(slot);
        w.frame();
        w.mpMenuResponse(slot, "team_britishgerman", "axis");
        w.frame();
        w.mpMenuResponse(slot, w.mpState().clients[size_t(slot)].openMenu, "kar98k_mp");
        for (int i = 0; i < 4; ++i) w.frame();
        game::Entity* e = w.mpClientEntity(slot);
        CHECK(e && e->obj->get("sessionstate").toString() == "playing");
        CHECK(e && e->obj->get("$weapon").toString() == "kar98k_mp");
        netgame::NetCombat nc;
        nc.weaponIndex = [](const std::string& n) { return n.empty() ? 0 : 1; };
        game::PlayerState ps;
        if (e) {
            const auto o = e->obj->get("origin").asVector();
            ps.origin = {o[0], o[1], o[2]};
        }
        ps.viewHeight = 60;
        const game::MpEventRing* ring = w.mpClientEvents(slot);
        const int seq0 = ring ? ring->sequence : 0;
        std::vector<int> wire;
        int wireSeq = nc.ring().sequence;
        net::UserCmd cmd{};
        cmd.angles[1] = 16384; // the command looks along +y; the shot inputs below along +x
        const netgame::ShotAim along{0.0f, 0.0f, 0.0f, 0.0f};
        std::vector<game::World::FiredBullet> fired;
        w.firedBulletLog = &fired;
        int t = 0;
        auto step = [&](int buttons) {
            cmd.buttons = buttons;
            cmd.serverTime = (t += 50);
            nc.think(w, slot, cmd, ps, 50, "kar98k_mp", along, cmd.serverTime);
            const netgame::EventRing& r = nc.ring();
            for (; wireSeq != r.sequence; wireSeq = (wireSeq + 1) & 0xff) wire.push_back(r.events[size_t(wireSeq & 3)]);
        };
        for (int i = 0; i < 30; ++i) step(0);
        for (int i = 0; i < 4; ++i) step(int(game::Button::Attack));
        for (int i = 0; i < 30; ++i) step(0);
        CHECK(has(wire, netgame::kEvFireWeapon) || has(wire, netgame::kEvFireWeaponLastShot));
        CHECK(has(wire, netgame::kEvRechamberWeapon));
        if (ring) {
            const std::vector<int> archived = ringEvents(*ring, seq0);
            CHECK(has(archived, game::mpev::kRechamber));
        }
        // The shot (docs/spec/net.md section 13 "Shot direction and spread"): along the shot inputs the caller took before the
        // move, not along the command's own angles; from the eye of the state after the move; with the spread angle of the
        // inputs' scale (0: the standing minimum, 1.5 degrees for this rifle) and the spread point of the command's time.
        CHECK(fired.size() == 1);
        if (!fired.empty()) {
            const game::World::FiredBullet& b = fired.front();
            CHECK(angleBetween(flight(b), {1, 0, 0}) <= 1.5f + 0.01f);
            CHECK(std::fabs(b.start[0] - ps.origin[0]) < 0.01f && std::fabs(b.start[2] - (ps.origin[2] + ps.viewHeight)) < 0.01f);
            CHECK(b.seed >= 0);
        }
        // The same command time and shot number give the same bullet whatever the world's random sequence did in between;
        // another time or number gives another point of the disc.
        if (e) {
            netgame::ShotAim wide{2.0f, 30.0f, 255.0f, 30.0f};
            fired.clear();
            for (int k = 0; k < 2; ++k) {
                (void)netgame::fireShot(w, *e, "kar98k_mp", ps, wide, 123456, 0, false, 0.0f, k == 1);
                (void)w.clientFire(*e, {ps.origin[0], ps.origin[1], ps.origin[2] + 60}, {1, 0, 0}, false, 5.0f); // an unseeded shot between them
            }
            (void)netgame::fireShot(w, *e, "kar98k_mp", ps, wide, 123457, 0, false, 0.0f, false);
            (void)netgame::fireShot(w, *e, "kar98k_mp", ps, wide, 123456, 1, false, 0.0f, false);
            CHECK(fired.size() == 6);
            if (fired.size() == 6) {
                CHECK(fired[0].seed == netgame::shotSpreadSeed(123456, 0) && fired[2].seed == fired[0].seed);
                CHECK(fired[1].seed < 0 && fired[3].seed < 0); // the plain shots keep the world's sequence
                CHECK(fired[0].end == fired[2].end && fired[0].start == fired[2].start);
                CHECK(fired[4].end != fired[0].end && fired[5].end != fired[0].end && fired[4].end != fired[5].end);
                const float pr = 2.0f * float(M_PI) / 180.0f, yr = 30.0f * float(M_PI) / 180.0f;
                const game::Vec3 view{std::cos(pr) * std::cos(yr), std::cos(pr) * std::sin(yr), -std::sin(pr)};
                for (size_t k : {size_t(0), size_t(4), size_t(5)}) CHECK(angleBetween(flight(fired[k]), view) <= 5.5f + 0.01f); // hipSpreadMax
            }
            CHECK(w.fireSpreadSeed == -1 && !w.firePredicted); // both are one shot's
            // What the server's spread check reads (docs/spec/net.md section 13 "Spread check"): the shot tells its seed
            // and spread angle, the server's weapon keeps those of a command's bullets, and the point and turn the check
            // works out from them are the bullet's: the view turned by spreadTurn points along the bullet.
            float worst = 0;
            for (int k = 0; k < 200; ++k) {
                const netgame::ShotAim aim{-35.0f + float(k % 15) * 5.0f, float(k * 37 % 360), float(k % 4) * 85.0f, 0.0f};
                fired.clear();
                netgame::ShotSpread told;
                (void)netgame::fireShot(w, *e, "kar98k_mp", ps, aim, 200000 + k * 13, k % 2, false, 0.0f, false, &told);
                CHECK(fired.size() == 1 && told.seed == netgame::shotSpreadSeed(200000 + k * 13, k % 2));
                CHECK(std::fabs(told.degrees - w.weaponFireSpread("kar98k_mp", ps.viewHeight, aim.aimSpread, 0.0f)) < 1e-4f);
                if (fired.size() != 1) break;
                const auto o = netgame::spreadTurn(netgame::spreadDiscPoint(told.seed), told.degrees);
                const float pr = (aim.pitch + o[0]) * float(M_PI) / 180.0f;
                const float yr = (aim.yaw + o[1] / std::cos(aim.pitch * float(M_PI) / 180.0f)) * float(M_PI) / 180.0f;
                worst = std::max(worst, angleBetween(flight(fired[0]), {std::cos(pr) * std::cos(yr), std::cos(pr) * std::sin(yr), -std::sin(pr)}));
            }
            std::cout << "spread turn against the bullets: at most " << worst << " deg off\n";
            CHECK(worst < 0.2f); // of up to 5.5 degrees of spread; the rest is the small-angle form
            cmd.buttons = int(game::Button::Attack);
            for (int i = 0; i < 4 && nc.firedSpreads().empty(); ++i) {
                cmd.serverTime = (t += 50);
                nc.think(w, slot, cmd, ps, 50, "kar98k_mp", along, cmd.serverTime);
                if (!nc.firedSpreads().empty()) CHECK(nc.firedSpreads()[0].seed == netgame::shotSpreadSeed(cmd.serverTime, 0) && nc.firedSpreads()[0].degrees > 1.0f);
            }
            CHECK(nc.firedSpreads().size() == 1);
            cmd.buttons = 0;
            cmd.serverTime = (t += 50);
            nc.think(w, slot, cmd, ps, 50, "kar98k_mp", along, cmd.serverTime);
            CHECK(nc.firedSpreads().empty()); // a think's own
        }
        w.firedBulletLog = nullptr;
    }

    // The client-hit events (docs/spec/net.md section 13 "Bullet hit events") come from the damage the gametype applies: a
    // bullet that hits a teammate while friendly fire is off makes none (no flesh impact anywhere, as there is no hit
    // marker), the same bullet with friendly fire on makes the pair: the flesh impact for everybody but the victim and
    // the victim's own sound.
    {
        game::World w(vfs, "mp_toujane", true);
        w.cvars["scr_friendlyfire"] = "0";
        w.mpStart("tdm");
        const int s1 = w.mpConnect("shooter");
        w.mpBegin(s1);
        const int s2 = w.mpConnect("mate");
        w.mpBegin(s2);
        w.frame();
        for (int s : {s1, s2}) {
            w.mpMenuResponse(s, "team_britishgerman", "axis");
            w.frame();
            w.mpMenuResponse(s, w.mpState().clients[size_t(s)].openMenu, "kar98k_mp");
        }
        for (int i = 0; i < 4; ++i) w.frame();
        game::Entity* shooter = w.mpClientEntity(s1);
        game::Entity* mate = w.mpClientEntity(s2);
        CHECK(shooter && mate && shooter->obj->get("sessionstate").toString() == "playing" && mate->obj->get("sessionstate").toString() == "playing");
        CHECK(shooter && mate && shooter->obj->get("sessionteam").toString() == mate->obj->get("sessionteam").toString());
        if (shooter && mate) {
            // The mate 150 units from the shooter where the line between them is clear.
            const game::Vec3 so = shooter->obj->get("origin").asVector();
            game::Vec3 mo = so;
            bool placed = false;
            for (int k = 0; k < 16 && !placed; ++k) {
                const float a = float(k) * float(M_PI) / 8.0f;
                mo = {so[0] + std::cos(a) * 150.0f, so[1] + std::sin(a) * 150.0f, so[2]};
                const auto tr = w.collision().trace({so[0], so[1], so[2] + 40}, {mo[0], mo[1], mo[2] + 40}, {-16, -16, -16}, {16, 16, 16},
                                                    game::Contents::PlayerClipMask, shooter->number);
                placed = tr.fraction == 1 && !tr.startSolid;
            }
            CHECK(placed);
            mate->obj->set("origin", Value(mo));
            w.frame();
            (void)w.mpTakeBulletHits();
            const game::Vec3 eye{so[0], so[1], so[2] + 60}, chest{mo[0], mo[1], mo[2] + 40};
            game::Vec3 dir{chest[0] - eye[0], chest[1] - eye[1], chest[2] - eye[2]};
            const float dl = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            for (float& c : dir) c /= dl;
            const auto shoot = [&] {
                const int health = mate->obj->get("health").asInt();
                const int hits = w.stats.hits;
                (void)w.clientFire(*shooter, eye, dir, false, 0.0f);
                int flesh = 0, own = 0, world = 0;
                for (const game::MpState::BulletHit& h : w.mpTakeBulletHits()) {
                    if (h.event == 0xb7 && h.surface == 7 && h.hidden == s2 && h.shooter == s1) ++flesh;
                    else if (h.event == 0xba && h.surface == 7 && h.only == s2) ++own;
                    else ++world;
                }
                std::cout << "friendly fire " << w.cvars["scr_friendlyfire"] << ": bullets that hit the mate " << w.stats.hits - hits << ", health "
                          << health << " -> " << mate->obj->get("health").asInt() << ", flesh events " << flesh << ", victim events " << own
                          << ", other events " << world << "\n";
                CHECK(w.stats.hits == hits + 1); // the bullet does hit him
                return std::array<int, 4>{flesh, own, world, health - mate->obj->get("health").asInt()};
            };
            const int drawn = w.stats.fleshImpacts;
            const auto off = shoot();
            CHECK(off[0] == 0 && off[1] == 0 && off[3] == 0);
            CHECK(w.stats.fleshImpacts == drawn); // nor does the listen server's own view draw one
            w.cvars["scr_friendlyfire"] = "1";
            for (int i = 0; i < 110; ++i) w.frame(); // the gametype reads the dvar again every 5 s (_serversettings.gsc:31-34)
            mate->obj->set("origin", Value(mo));
            w.frame();
            (void)w.mpTakeBulletHits();
            const auto on = shoot();
            CHECK(on[0] == 1 && on[1] == 1 && on[3] > 0);
            CHECK(w.stats.fleshImpacts == drawn + 1);
        }
        for (const auto& err : w.vm().errors()) std::cerr << "tdm script error: " << err << "\n";
    }

    // The listening side: another player's bolt at its position (the plain alias), the followed client's as the view's.
    {
        game::World mp(vfs, "mp_toujane", true);
        mp.mpStartRemote();
        game::World::RemotePlayer rp;
        rp.client = 3;
        rp.name = "far";
        rp.origin = {500, 0, 0};
        mp.mpSetRemotePlayers({rp});
        std::vector<std::pair<std::string, bool>> sounds;
        mp.playSound = [&](const std::string& a, const game::Vec3* pos, float*, int) {
            sounds.emplace_back(a, pos != nullptr);
            return 0;
        };
        auto played = [&](const char* alias, bool positional) {
            for (const auto& [a, p] : sounds)
                if (a == alias && p == positional) return true;
            return false;
        };
        mp.mpRemotePlayerEvent(3, 0xa1, "kar98k_mp", 0.0f);
        CHECK(played("weap_kar98k_rechamber_npc", true));
        sounds.clear();
        mp.mpRemotePlayerEvent(3, 0x98, "kar98k_sniper_mp", 0.0f);
        mp.mpRemotePlayerEvent(3, 0x99, "kar98k_sniper_mp", 0.0f);
        CHECK(played("weap_kar98k_sniper_reload_start_npc", true) && played("weap_kar98k_sniper_reload_end_npc", true));
        sounds.clear();
        mp.mpRemotePlayerEvent(3, 0x9a, "bar_mp", 0.0f);
        mp.mpRemotePlayerEvent(3, 0x9b, "bar_mp", 0.0f);
        CHECK(played("weap_bar_raise", true) && played("weap_bar_putaway", true));
        sounds.clear();
        mp.mpRemoteFollowEvent(0xa1, "kar98k_mp");
        mp.mpRemoteFollowEvent(0x96, "kar98k_mp");
        CHECK(played("weap_kar98k_rechamber", false) && played("weap_kar98k_reload", false)); // the player variants

        // Every hand weapon of the multiplayer set, as the killcam replays it: emptied and reloaded, its state events
        // (reload, reload start / end, rechamber, raise, put away) give the followed client's sounds.
        const char* const kWeapons[] = {"thompson_mp", "greasegun_mp", "m1carbine_mp", "m1garand_mp", "bar_mp", "springfield_mp",
                                        "shotgun_mp", "colt_mp", "mp40_mp", "mp44_mp", "kar98k_mp", "kar98k_sniper_mp",
                                        "g43_mp", "luger_mp", "sten_mp", "bren_mp", "enfield_mp", "enfield_scope_mp",
                                        "webley_mp", "ppsh_mp", "pps42_mp", "mosin_nagant_mp", "mosin_nagant_sniper_mp",
                                        "svt40_mp", "tt30_mp"};
        for (const char* wn : kWeapons) {
            const auto* def = mp.weapon(wn);
            CHECK(def != nullptr);
            if (!def) continue;
            auto field = [&](const char* k) {
                const auto it = def->find(k);
                return it == def->end() ? std::string() : it->second;
            };
            PlayerWeapon pw;
            pw.lookup = [&](const std::string& n) { return mp.weapon(n); };
            pw.equip(wn, *def);
            PlayerWeapon::Input in;
            in.weapon = wn;
            std::vector<int> codes;
            auto run = [&](int frames, bool tapFire, bool reload) {
                for (int i = 0; i < frames; ++i) {
                    in.fire = tapFire && (i % 4) < 2;
                    in.reload = reload && i == 0;
                    pw.update(0.05f, in);
                    for (int c : stateEvents(pw)) codes.push_back(c);
                }
            };
            run(40, false, false);
            run(400, true, false); // the clip emptied, shot by shot
            in.fire = false;
            run(200, false, true); // reloaded
            const bool reloaded = has(codes, 0x96) || has(codes, 0x97) || has(codes, 0x98);
            if (!reloaded) std::cerr << wn << ": no reload event\n";
            CHECK(reloaded);
            if (!field("rechamberSound").empty() && !has(codes, 0xa1)) {
                std::cerr << wn << ": no rechamber event\n";
                CHECK(false);
            }
            // Each event of the replay plays its weapon's sound when the weapon has one.
            for (int c : codes) {
                // The own-view chains (player variant first) of the followed client.
                std::vector<const char*> chain;
                if (c == 0x96) chain = {"reloadSoundPlayer", "reloadEmptySoundPlayer", "reloadSound", "reloadEmptySound"};
                else if (c == 0x97) chain = {"reloadEmptySoundPlayer", "reloadSoundPlayer", "reloadEmptySound", "reloadSound"};
                else if (c == 0x98) chain = {"reloadStartSoundPlayer", "reloadStartSound"};
                else if (c == 0x99) chain = {"reloadEndSoundPlayer", "reloadEndSound"};
                else if (c == 0xa1) chain = {"rechamberSoundPlayer", "rechamberSound"};
                else if (c == 0x9a) chain = {"raiseSound"};
                else chain = {"putawaySound"};
                std::string want;
                for (const char* k : chain)
                    if (want.empty()) want = field(k);
                if (want.empty()) continue;
                sounds.clear();
                mp.mpRemoteFollowEvent(c, wn);
                if (!played(want.c_str(), false)) {
                    std::cerr << wn << ": event 0x" << std::hex << c << std::dec << " did not play " << want << "\n";
                    CHECK(false);
                }
            }
        }
    }
    // The weapon change sound (docs/spec/weapons.md "Raise and put-away sounds"): a weapon without raiseSound /
    // putawaySound raises with weap_raise and puts away with weap_putaway, in the own view, for another player and for
    // the followed client; a weapon that names its own (the BAR) keeps them.
    {
        game::World mp(vfs, "mp_toujane", true);
        PlayerWeapon pw;
        pw.lookup = [&](const std::string& n) { return mp.weapon(n); };
        const auto* mp40 = mp.weapon("mp40_mp");
        CHECK(mp40 != nullptr);
        if (mp40) {
            pw.equip("mp40_mp", *mp40);
            CHECK(pw.takeSounds() == std::vector<std::string>{"weap_raise"});
            PlayerWeapon::Input in;
            in.weapon = "mp40_mp";
            for (int i = 0; i < 40; ++i) pw.update(0.05f, in);
            (void)pw.takeSounds();
            in.weapon = "bar_mp";
            pw.update(0.05f, in);
            const auto drop = pw.takeSounds();
            CHECK(!drop.empty() && drop.front() == "weap_putaway");
            for (int i = 0; i < 40; ++i) pw.update(0.05f, in);
            bool barRaise = false;
            for (const std::string& a : pw.takeSounds()) barRaise = barRaise || a == "weap_bar_raise";
            CHECK(pw.name() == "bar_mp" && barRaise);
        }
        mp.mpStartRemote();
        game::World::RemotePlayer rp;
        rp.client = 3;
        rp.name = "other";
        rp.origin = {500, 0, 0};
        mp.mpSetRemotePlayers({rp});
        std::vector<std::pair<std::string, bool>> sounds;
        mp.playSound = [&](const std::string& a, const game::Vec3* pos, float*, int) {
            sounds.emplace_back(a, pos != nullptr);
            return 0;
        };
        mp.mpRemotePlayerEvent(3, 0x9a, "mp40_mp", 0.0f);
        mp.mpRemotePlayerEvent(3, 0x9b, "mp40_mp", 0.0f);
        CHECK(sounds.size() == 2 && sounds[0] == std::make_pair(std::string("weap_raise"), true) &&
              sounds[1] == std::make_pair(std::string("weap_putaway"), true));
        sounds.clear();
        mp.mpRemoteFollowEvent(0x9a, "thompson_mp");
        CHECK(sounds.size() == 1 && sounds[0] == std::make_pair(std::string("weap_raise"), false));
    }
    std::cout << (failures ? "mpweaponevents: FAILED\n" : "mpweaponevents: OK\n");
    return failures ? 1 : 0;
}
