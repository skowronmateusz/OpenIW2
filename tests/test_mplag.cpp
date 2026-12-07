// Movement through an impaired network path (docs/spec/net.md section 10 "Command redundancy", "Client time",
// "Prediction and interpolation"): iw2server runs as a child process, two scripted network clients reach it through a
// UDP relay in this process that delays every datagram (a base latency plus jitter, in order like a real path), loses
// some, reorders some and has stretches that lose everything, from a fixed seed. Client A walks back and forth; client
// B stands and watches A. Measured per profile:
//   - A's prediction against the server: the predicted origin after the command a snapshot acknowledges against the
//     snapshot's origin (a correction of the prediction);
//   - how far A's track falls back from the furthest point of the current leg: on the server (A's snapshots), as A
//     draws himself (the prediction with the error decay) and as B draws him (interpolated between snapshots).
//   - how long after A drew himself at a place B draws him there, on the straight part of a leg (the whole path: A's
//     commands, the server, the snapshot, B's clock).
// Default profiles: "wan" (40-45 ms each way, +-10 ms jitter, 1.5 % loss, 2 % reordered) and "wifiburst" (a LAN peer
// on Wi-Fi: 2-25 ms each way, +-15 ms jitter, 1 % loss and stretches of 80-180 ms that lose every datagram). A snap
// above kMaxSnap units fails the test. "radio" (a LAN peer whose radio leaves the channel: both directions held for 220 ms
// out of every 520 ms) also fails when A's command clock stands or leaps in a frame. "spike" (a LAN peer on a radio path
// with short spikes: both directions held for 85 ms out of every 500 ms, below the 100 ms at which the 1.3 clock rule
// steps) fails when B draws the walking A held and then moved at once (A walks about one unit per frame here: more than
// kMaxDrawnJumps frames with a step over kDrawnJump units, or more than one frame in a hundred without a move;
// IW2_CLOCK_PLAIN=1 and IW2_CMD_PLAIN=1 give the original's behaviour, which fails). "scan" (a LAN peer whose Wi-Fi
// radio scans: every 6 s a storm of 17 dark stretches of 100-158 ms with 17-40 ms open between them, on B's path
// only; not in the default set, ctest runs it as mplag_scan for 20 s) fails when B draws the walking A with a step
// that makes up for held frames (more than one per 10 s) or without a move in more than kMaxScanStandPercent of the
// frames; "scana" (the storms on A's path: the server's
// command hold), "scanboth" and "scanreal" (both paths; storms every 13.9 s as measured) are for measurements and the
// relay mode. The server's NETTRACE
// counters (docs/debug-flags.md) are printed. The evenness checks (loopback, spike) leave out the second after each
// stall of the machine (this process or the server descheduled, see kStallMs): on a busy machine they measured it.
// IW2_LAG_SPREAD=1 (ctest mplag_spread, profile scanboth: the storms on both paths) is a run of its own: both fire
// submachine guns from the hip; it fails when the server's spread check flags one of them or counts too few of their
// shots (docs/spec/net.md section 13 "Spread check"). Every other run also fails on a flag.
// IW2_LAG_HITMARK=1 (ctest mplag_hitmark, profile scan: the storms on the shooter's path) is another run: B taps a
// self-loading rifle every 400 ms, sights up, at the walking A, who cannot die. It fails when B's hit marker comes late
// after the press (kMaxMarkerP50 / kMaxMarkerP90), when the server held a command with the attack button, or when a
// hit of the server has no marker in B's snapshots (docs/spec/net.md section 10 "Commands on a bursty path", actions
// are not held); the movement checks are left to the other runs.
//
// Environment: IW2_MAIN (required), IW2_LAG_SERVER (the iw2server binary, set by CMake); docs/debug-flags.md lists the
// IW2_LAG_* options.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "assets/xanim.h"
#include "fs/vfs.h"
#include "game/clientinput.h"
#include "game/playerweapon.h"
#include "game/pmove.h"
#include "game/world.h"
#include "net/gameclient.h"
#include "net/netfields.h"
#include "net/oob.h"
#include "net/playerstate.h"
#include "net/udp.h"
#include "netgame/netcombat.h"
#include "netgame/netmove.h"
#include "netgame/remoteview.h"
#include "netgame/weaponselect.h"
#include "netgame/worldgame.h"

extern char** environ;

namespace {

using namespace iw2;

constexpr float kMaxSnap = 4.0f;
constexpr float kDrawnJump = 2.5f; // B draws A moved by more than this in one frame of 8 ms (twice the walk; scaled for a
                                   // longer frame of a busy machine)
constexpr int kMaxDrawnJumps = 3;  // profile spike, per 10 s
constexpr int kMaxScanStandPercent = 6;  // profile scan: frames in which B draws the walking A without a move
// IW2_LAG_HITMARK: B's attack press to the frame that shows the hit marker, ms (profile scan; with every command of the
// storms held the two were about 115 and 210).
constexpr int kMaxMarkerP50 = 45, kMaxMarkerP90 = 160;

// A stall of the machine: a loop iteration of this process (it aims at its frame time, 8 ms) or a game frame of the
// server (IW2_NET_TRACE=2 `NETTRACE frame ... late=`) that came more than kStallMs late. This process runs both clients
// and the relay, so its stalls hold A's commands and the path itself back (on the spike profile the holds grow past
// the profile's); a stall of the server makes it read late and make up frames, and the clients' clocks follow the late
// snapshots. The server side is handled (docs/spec/net.md section 10 "Player positions in a snapshot" and "Commands
// on a bursty path": with the server process stopped for 20 to 80 ms every 0.2 to 1 s the loopback walk stays even
// with nothing left out, IW2_LAG_SETTLE=0), but a longer stall under a loaded test pass still measures the machine,
// not the network path or the engine, and so do the frames after it. 12 ms: A's commands a frame and a half late
// already raise the lag of the server's track at once, which shortens one step of his walk in B's snapshots by as much
// (seen in a pass with ctest -j6 and eight more mplag runs beside it: 12 of 71 steps off, no stall over 25 ms).
constexpr int64_t kStallMs = 12;
// The frames this long after a stall are left out of the evenness checks; IW2_LAG_SETTLE=<ms> replaces it (0: nothing is
// left out, to see what the stalls do).
const int64_t kSettleMs = std::getenv("IW2_LAG_SETTLE") ? std::atoll(std::getenv("IW2_LAG_SETTLE")) : 1000;

int64_t gStart = 0;
int gSelectCommands = 0; // server commands `a` received (the spawn weapon, a script's switchToWeapon)
bool gFireOn = false; // IW2_LAG_BFIRE: B fires once the measurement runs
int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string lower(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

// ---------------------------------------------------------------------------------------------------------------
// The server process

struct ServerProcess {
    pid_t pid = -1;
    int out = -1, in = -1;
    std::string buffer;
    std::vector<std::string> status;  // lines after a status command
    bool collect = false;
    std::map<std::string, int> trace;
    int shotsHeld = 0;       // `NETTRACE shot` lines of an attack press that waited in the command hold
    int64_t lateFrameMs = 0; // when a frame of the server more than kStallMs late was read
    int spreadFlags = 0;     // clients the server's spread check flagged (docs/spec/net.md section 13 "Spread check")
    std::map<std::string, std::string> spreadSums; // slot -> the last `NETTRACE spread` line of it
    void command(const std::string& l) {
        const std::string t = l + "\n";
        if (in >= 0) (void)!write(in, t.data(), t.size());
    }
    int port = 0;
    bool start(const std::string& exe, const std::vector<std::string>& args) {
        int pout[2], pin[2];
        if (pipe(pout) != 0 || pipe(pin) != 0) return false;
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, pin[0], 0);
        posix_spawn_file_actions_addclose(&fa, pin[1]);
        posix_spawn_file_actions_adddup2(&fa, pout[1], 1);
        posix_spawn_file_actions_adddup2(&fa, pout[1], 2);
        posix_spawn_file_actions_addclose(&fa, pout[0]);
        std::vector<char*> argv{const_cast<char*>(exe.c_str())};
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        const int rc = posix_spawn(&pid, exe.c_str(), &fa, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&fa);
        close(pout[1]);
        close(pin[0]);
        in = pin[1];
        if (rc != 0) return false;
        out = pout[0];
        fcntl(out, F_SETFL, fcntl(out, F_GETFL) | O_NONBLOCK);
        return true;
    }
    void pump() {
        char buf[8192];
        for (;;) {
            const ssize_t n = read(out, buf, sizeof buf);
            if (n <= 0) break;
            buffer.append(buf, size_t(n));
        }
        size_t p;
        while ((p = buffer.find('\n')) != std::string::npos) {
            const std::string l = buffer.substr(0, p);
            buffer.erase(0, p + 1);
            if (collect) status.push_back(l);
            if (static FILE* log = std::getenv("IW2_LAG_SERVERLOG") ? std::fopen(std::getenv("IW2_LAG_SERVERLOG"), "w") : nullptr; log) {
                std::fprintf(log, "%s\n", l.c_str());
                std::fflush(log);
            }
            if (l.rfind("spread check: ", 0) == 0) {
                ++spreadFlags;
                std::printf("  server: %s\n", l.c_str());
            }
            if (l.rfind("NETTRACE ", 0) == 0) {
                const std::string kind = l.substr(9, l.find(' ', 9) - 9);
                ++trace[kind];
                if (kind == "spread") {
                    const size_t at = l.find("slot="), sp = l.find(' ', at);
                    if (at != std::string::npos && sp != std::string::npos) spreadSums[l.substr(at, sp - at)] = l.substr(sp + 1);
                    continue;
                }
                if (kind == "shot" && l.find(", held") != std::string::npos) ++shotsHeld;
                if (kind == "frame") { // IW2_NET_TRACE=2: a frame of the server that ran late (a stall of its process)
                    const auto at = l.find(" late=");
                    if (at != std::string::npos && std::atoll(l.c_str() + at + 6) > kStallMs) lateFrameMs = nowMs();
                } else if (kind != "snap" && trace[kind] <= 5) {
                    std::printf("  server: %s\n", l.c_str());
                }
            }
            const auto at = l.find(" on UDP ");
            if (!port && l.rfind("iw2server: ", 0) == 0 && at != std::string::npos) port = std::atoi(l.c_str() + at + 8);
        }
    }
    bool alive() const { return pid > 0 && kill(pid, 0) == 0; }
    void stop() {
        if (pid <= 0) return;
        kill(pid, SIGTERM);
        for (int i = 0; i < 50; ++i) {
            if (waitpid(pid, nullptr, WNOHANG) == pid) {
                pid = -1;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (pid > 0) {
            kill(pid, SIGKILL);
            waitpid(pid, nullptr, 0);
            pid = -1;
        }
        if (out >= 0) close(out);
        if (in >= 0) close(in);
        out = in = -1;
    }
};

// ---------------------------------------------------------------------------------------------------------------
// The impaired path: one relay port per client; each client gets its own upstream socket towards the server.

struct Profile {
    std::string name;
    int baseMinMs, baseMaxMs;  // one-way latency range (a slow drift between the two)
    int jitterMs;              // uniform +- on top
    double loss, reorder;      // probabilities per datagram
    double blackout = 0;       // per datagram: a stretch of 80-180 ms in this direction loses everything
    bool hold = false;         // the stretch holds the datagrams back instead (a radio that stops sending for a while)
    int darkPeriodMs = 0, darkMs = 0; // both directions held for darkMs out of every darkPeriodMs (a radio off its channel)
    // A radio that scans (measured on a Wi-Fi client, docs/spec/net.md section 10 "Client time: the even clock"): every
    // stormPeriodMs it leaves its channel stormCycles times in a row, for 100 to 158 ms each, with 17 to 40 ms on the
    // channel in between; both directions are held meanwhile. stormLink: the client whose path it is (-1: every client).
    int stormPeriodMs = 0, stormCycles = 0, stormLink = -1;
};

struct Relay {
    struct Pending {
        int64_t at;
        uint64_t order;
        bool toServer;
        size_t link;
        std::vector<uint8_t> data;
    };
    struct Link {
        net::UdpSocket front;  // the client talks to this one
        net::UdpSocket back;   // towards the server
        net::NetAddress client;
        bool haveClient = false;
    };
    Profile prof;
    std::mt19937 rng;
    net::NetAddress server;
    std::vector<std::unique_ptr<Link>> links;
    std::vector<Pending> queue;
    uint64_t order = 0;
    int64_t lastAt[2][8] = {};
    int64_t darkUntil[2] = {};
    int blackouts = 0;
    int sent = 0, lost = 0, reordered = 0;
    // The scan storms: the times off the channel, made ahead of the clock from their own generator (so they do not
    // depend on the datagrams), and how many storms began.
    std::mt19937 stormRng{4711u};
    std::deque<std::pair<int64_t, int64_t>> stormDark; // [from, to)
    int64_t stormNext = -1;
    int storms = 0;
    int64_t stormHeldUntil(size_t link, int64_t now) {
        if (prof.stormPeriodMs <= 0 || (prof.stormLink >= 0 && size_t(prof.stormLink) != link)) return 0;
        if (stormNext < 0) stormNext = now + 2500; // the first one after the clients are in
        while (stormNext <= now + 1000) {
            int64_t x = stormNext;
            for (int i = 0; i < prof.stormCycles; ++i) {
                const int64_t d = 100 + int64_t(stormRng() % 59u);
                stormDark.emplace_back(x, x + d);
                x += d + 17 + int64_t(stormRng() % 24u);
            }
            stormNext += prof.stormPeriodMs;
            ++storms;
        }
        while (!stormDark.empty() && stormDark.front().second <= now - 1000) stormDark.pop_front();
        for (const auto& d : stormDark)
            if (now >= d.first && now < d.second) return d.second;
        return 0;
    }

    Relay(const Profile& p, uint32_t seed, uint16_t serverPort) : prof(p), rng(seed) {
        server.ip = 0x7f000001;
        server.port = serverPort;
    }
    uint16_t addLink() {
        auto l = std::make_unique<Link>();
        l->front.open(0x7f000001, 0);
        l->back.open(server.ip == 0x7f000001 ? 0x7f000001 : 0, 0);
        links.push_back(std::move(l));
        return links.back()->front.localPort();
    }
    double uni() { return std::uniform_real_distribution<double>(0.0, 1.0)(rng); }
    int delay(int64_t now) {
        // The base drifts slowly between its bounds (a path whose latency changes), the jitter is per datagram.
        const double phase = 0.5 + 0.5 * std::sin(double(now) / 3000.0);
        const double base = prof.baseMinMs + (prof.baseMaxMs - prof.baseMinMs) * phase;
        return std::max(0, int(std::lround(base + (uni() * 2 - 1) * prof.jitterMs)));
    }
    void enqueue(bool toServer, size_t link, const uint8_t* d, int n, int64_t now) {
        ++sent;
        int64_t& dark = darkUntil[toServer ? 1 : 0];
        if (now >= dark && uni() < prof.blackout) {
            dark = now + 80 + int64_t(uni() * 100);
            ++blackouts;
        }
        if ((now < dark && !prof.hold) || uni() < prof.loss) {
            ++lost;
            return;
        }
        // A path is a queue: the jitter moves whole stretches of datagrams, it does not shuffle them; a reordered
        // datagram is held behind the next ones.
        int64_t& fifo = lastAt[toServer ? 1 : 0][link & 7];
        int64_t at = std::max(now + delay(now), fifo);
        if (prof.hold) at = std::max(at, dark);
        if (prof.darkPeriodMs > 0 && now % prof.darkPeriodMs < prof.darkMs) at = std::max(at, now - now % prof.darkPeriodMs + prof.darkMs);
        at = std::max(at, stormHeldUntil(link, now));
        if (uni() < prof.reorder) {
            at += 15 + int(uni() * 20);
            ++reordered;
        } else {
            fifo = at;
        }
        queue.push_back({at, order++, toServer, link, std::vector<uint8_t>(d, d + n)});
    }
    void pump(int64_t now) {
        static uint8_t buf[0x20000];
        for (size_t i = 0; i < links.size(); ++i) {
            Link& l = *links[i];
            net::NetAddress from;
            for (int n; (n = l.front.receive(buf, sizeof buf, from, 0)) > 0;) {
                l.client = from;
                l.haveClient = true;
                enqueue(true, i, buf, n, now);
            }
            for (int n; (n = l.back.receive(buf, sizeof buf, from, 0)) > 0;)
                if (from == server) enqueue(false, i, buf, n, now);
        }
        std::sort(queue.begin(), queue.end(), [](const Pending& a, const Pending& b) { return a.at != b.at ? a.at < b.at : a.order < b.order; });
        size_t k = 0;
        for (; k < queue.size() && queue[k].at <= now; ++k) {
            Pending& p = queue[k];
            Link& l = *links[p.link];
            if (p.toServer) l.back.sendTo(server, p.data.data(), int(p.data.size()));
            else if (l.haveClient) l.front.sendTo(l.client, p.data.data(), int(p.data.size()));
        }
        queue.erase(queue.begin(), queue.begin() + std::ptrdiff_t(k));
    }
};

// ---------------------------------------------------------------------------------------------------------------
// A scripted network client: menus answered, the view world for the collision and the weapon, the user command and
// the prediction as iw2view's frame does them.

const assets::XAnim* viewAnim(const fs::Vfs& vfs, const std::string& name) {
    static std::map<std::string, std::optional<assets::XAnim>> cache;
    auto [it, inserted] = cache.try_emplace(lower(name));
    if (inserted) {
        try {
            if (const auto d = vfs.read("xanim/" + lower(name))) it->second = assets::parseXAnim(*d);
        } catch (const std::exception&) {
        }
    }
    return it->second ? &*it->second : nullptr;
}

struct NetClient {
    std::string name;
    const fs::Vfs* vfs = nullptr;
    std::unique_ptr<net::GameClient> gc;
    std::unique_ptr<game::World> view;
    netgame::RemoteView rv;
    game::PlayerWeapon pweapon;
    game::PlayerState ps;
    netgame::Predictor predictor;
    int predictorGamestate = -1;
    std::tuple<int, int> loadedGamestate{0, -1};
    std::vector<std::string> menuStack;
    std::string answeredMenu;
    std::map<std::string, std::string> cvars;
    std::map<int, game::Vec> predicted;  // command time -> predicted origin after it
    float yaw = 0;
    float pitch = 0; // B with IW2_LAG_BAIM: at the middle of A's body
    int lastSnapMsg = -1;
    int lastSnapTime = 0;
    netgame::NetWeaponSelection selection;  // IW2_LAG_ASWITCH
    std::string select, written, lastServerWeapon;
    int64_t selectUntil = 0, nextPress = 0;
};

void respondMenu(NetClient& c, const std::string& response) {
    for (int k = 0; k < 64; ++k) {
        const auto cs = c.gc->configstrings.find(netgame::kMenuConfigstrings + k);
        if (cs != c.gc->configstrings.end() && !c.menuStack.empty() && cs->second == c.menuStack.back()) {
            c.gc->addReliableCommand("mr " + std::to_string(c.gc->serverId) + " " + std::to_string(k) + " " + response);
            return;
        }
    }
}

void loadLevel(NetClient& c) {
    const std::string map = net::infoValueForKey(c.gc->configstrings[0], "mapname");
    c.view = std::make_unique<game::World>(*c.vfs, map, true);
    netgame::setMantleAnims(c.view->mpMantleAnimsShared()); // the prediction climbs like the server (netgame::setMantleAnims, as the front end does)
    c.view->vm().setLoopGuardIterations(200000u);
    c.view->cvars["mapname"] = map;
    c.view->mpStartRemote();
    std::vector<std::string> menus;
    for (int i = netgame::kMenuConfigstrings; c.gc->configstrings.count(i); ++i) menus.push_back(c.gc->configstrings[i]);
    c.view->mpSetMenuNames(std::move(menus));
    c.rv = netgame::RemoteView{};
    c.ps = game::PlayerState{};
    c.menuStack.clear();
    c.predicted.clear();
    game::World* w = c.view.get();
    c.pweapon = game::PlayerWeapon{};
    c.pweapon.lookup = [w](const std::string& n) { return w->weapon(n); };
    c.pweapon.mpAnimRates = true;
    const fs::Vfs* vfs = c.vfs;
    c.pweapon.animLength = [vfs](const std::string& n) {
        const assets::XAnim* an = n.empty() ? nullptr : viewAnim(*vfs, n);
        return an && !an->looping ? an->length() : 0.0f;
    };
}

// The hit marker in a snapshot's player state: the gametype's damage feedback element, a script HUD element whose fade
// from 1 to 0 starts again with every hit the server counted (_damagefeedback.gsc:25). Returns the fade's start (server
// time); 0: the element is not there or has never faded.
int markerFadeStart(const net::ClientSnapshot& s, const std::map<int, std::string>& configstrings) {
    auto word = [&](int off) {
        int32_t v = 0;
        std::memcpy(&v, s.ps.data() + off, 4);
        return v;
    };
    for (const int base : {net::kPsArchivalHudElemsOffset, net::kPsHudElemsOffset})
        for (int i = 0; i < net::kPsHudElemCount; ++i) {
            const int at = base + i * net::kHudElemSize;
            if (at + net::kHudElemSize > int(s.ps.size()) || word(at) == 0) break; // type 0 ends the array
            const int material = word(at + 60);
            const auto cs = material > 0 ? configstrings.find(netgame::kMaterialConfigstrings + material - 1) : configstrings.end();
            if (cs != configstrings.end() && cs->second == "damage_feedback") return word(at + 40);
        }
    return 0;
}

// IW2_LAG_HITMARK: B's presses against its hit markers. A marker is a new fade start in B's snapshots; it is shown by
// the frame that reads that snapshot (RemoteView::apply puts the element into the view world in the same frame). The
// hit's sound comes as a reliable server command (`s`, the alias MP_hit_alert; _damagefeedback.gsc:32) once per hit
// the server counted and cannot be lost, so the sounds are the server's hits.
struct HitMarks {
    int presses = 0, markers = 0, sounds = 0, leftOut = 0;
    std::vector<int> delay; // press -> the frame with the marker, ms of wall time
    int64_t pressMs = -1;   // the last press; taken by the first marker after it
    bool pressSettled = false;
    int lastMsg = -1, fade = 0;
    bool haveFade = false;
};

// How far a track falls back from the furthest point it reached along the walk direction in the current leg (a
// rubber band, however many frames it is drawn over).
struct Retreat {
    int64_t leg = -1;
    float best = 0;
    float add(float along, int64_t legId) {
        if (legId != leg) {
            leg = legId;
            best = along;
            return 0;
        }
        best = std::max(best, along);
        return best - along;
    }
};

struct Stats {
    std::vector<float> predErr, selfBack, otherBack;
    int predChecks = 0;
    float walked = 0, lastX = 0;
    bool haveX = false;
    std::vector<float> serverBack;
    // A as B receives him, snapshot by snapshot (the server's track of A): the distance per snapshot while A walks.
    std::vector<float> obsStep;
    // The same walk summed over whole game frames (50 ms of snapshot time): the snapshots between the frames are stamped 16
    // or 17 ms apart for 16.67 ms of movement, so a single step scaled by its stamp span is 3 % off either way by the
    // rounding alone, and the two kinds differ by 6 %. The evenness is judged on these, each against the ones around it in
    // the same leg (obsFrameLeg: the leg's start time), not against one median of the run: the ground under A's walk
    // changes his pace along a leg (seen: 7.4 units per game frame after a turn rising to 7.8, a stretch at 7.9, one at
    // 10.8), and which stretches a run measures depends on how its legs fall on the map.
    std::vector<float> obsFrameStep;
    std::vector<int64_t> obsFrameLeg;
    float obsAccDist = 0;
    int obsAccSpan = 0;
    int clockHolds = 0, clockLeaps = 0, clockFrames = 0; // A's frames whose command time stood (under half the frame) or leapt (over twice)
    int64_t clockLastMs = 0;
    int clockLastCmd = 0;
    int obsStalls = 0, obsStallRun = 0; // runs of 2 or more snapshots in which A did not move
    // A as B draws him, frame by frame, while A walks: frames without a move and frames with a step over kDrawnJump.
    int drawnFrames = 0, drawnStands = 0, drawnJumps = 0;
    float drawnMax = 0;
    // Left out of the evenness checks: game frames of A's walk and B's drawn frames within kSettleMs after a stall of
    // the machine (a loop iteration of this process or a frame of the server more than kStallMs late).
    int obsSkipped = 0, drawnSkipped = 0, stalls = 0;
    std::vector<int> drawnLead;
    std::vector<int> seenDelay; // ms between A drawing himself at a place and B drawing him there
    int snapGaps = 0, snapGapsLong = 0; // snapshots received while measuring, those more than one frame after the previous
    int presses = 0, selectFlips = 0, serverWeaponChanges = 0; // IW2_LAG_ASWITCH
    std::vector<int> turretUse, turretFire, turretOff; // IW2_LAG_TURRET
    std::vector<int> shotAck, shotHit, shotDrawnDead; // B's press to: its snapshot with the shot, A's damage, B drawing A dead
    std::vector<int> ackDelay; // B's command sent to B's snapshot acknowledging it (ms of wall time)
    std::vector<int> hitDelay; // B's fire press to A's snapshot with less health (ms of wall time) // the newest snapshot's time minus B's drawn time
    float maxOf(const std::vector<float>& v) const { return v.empty() ? 0.0f : *std::max_element(v.begin(), v.end()); }
    int over(const std::vector<float>& v, float lim) const { return int(std::count_if(v.begin(), v.end(), [&](float x) { return x > lim; })); }
};

struct Run {
    const fs::Vfs& vfs;
    std::vector<std::unique_ptr<NetClient>> clients;
    Stats st;
    int64_t stalledMs = -1000000; // the last stall (wall time)
    void stall(int64_t now) {
        stalledMs = now;
        ++st.stalls;
    }
    bool settled(int64_t now) const { return now - stalledMs >= kSettleMs; }
    int64_t walkStartMs = 0, dirChangeMs = 0;
    float walkDir = 1;
    int64_t aSpawnMs = 0;
    int aPm = -1;
    bool haveSelf = false, haveOther = false;
    int obsLastTime = 0; // the snapshot time of obsLast
    std::deque<std::pair<int64_t, float>> selfTrail; // A's own drawn place along the walk, by wall time
    game::Vec lastSelf{}, lastOther{};
    Retreat rSelf, rOther, rServer;
    int64_t drawnLastMs = 0;
    int64_t hitPressMs = 0;
    int hitPressCmd = 0, aHealth = 0;
    int64_t aDeadMs = 0; // A's own snapshot first shows health 0
    std::map<int, int64_t> ackWait;
    int64_t turretPhaseMs = 0, useSeenMs = 0, firePressMs = 0, fireSeenMs = 0, offPressMs = 0, offSeenMs = 0; // IW2_LAG_TURRET
    std::deque<std::pair<int, int64_t>> bPresses; // B's fire presses: command time, wall time
    bool bPrevBtn = false;
    int64_t bTapNext = 0; // IW2_LAG_BTAP
    int64_t aTapNext = 0; // IW2_LAG_AFIRE
    HitMarks hit;         // IW2_LAG_HITMARK
    int bSeq = -1, shotCmd = 0;
    int64_t shotWall = 0, deathShotWall = 0, aDamageWall = 0;
    bool aDamageKilled = false; // the press of B's last fired shot; of the shot that killed A // B's command time -> wall time sent
    game::Vec obsLast{};
    int64_t obsLegOk = -1;

    explicit Run(const fs::Vfs& v) : vfs(v) {}

    void addClient(const std::string& name, uint16_t port) {
        auto c = std::make_unique<NetClient>();
        c->name = name;
        c->vfs = &vfs;
        c->gc = std::make_unique<net::GameClient>();
        c->gc->name = name;
        // IW2_LAG_SNAPS=<A>[,<B>]: the snapshots a second each client asks for (docs/debug-flags.md).
        if (const char* sn = std::getenv("IW2_LAG_SNAPS")) {
            int sa = 0, sb = 0;
            const int got = std::sscanf(sn, "%d,%d", &sa, &sb);
            if (got >= 1) c->gc->snaps = name == "lagB" && got >= 2 ? sb : sa;
        }
        c->gc->connectTimeoutMs = 30000;  // the level load of the other client holds this one's frames
        net::NetAddress a;
        // IW2_LAG_REMOTE=<host:port>: the clients go straight to that server (a real path), no relay.
        const char* remote = std::getenv("IW2_LAG_REMOTE");
        net::NetAddress::parse(remote ? std::string(remote) : "127.0.0.1:" + std::to_string(port), a, 28960);
        c->gc->connect(a, nowMs() - gStart);
        clients.push_back(std::move(c));
    }

    void serverCommands(NetClient& c) {
        for (const std::string& sc : c.gc->takeServerCommands()) {
            const auto tok = net::tokenize(sc);
            if (tok.empty() || tok[0].size() != 1) continue;
            if (tok[0][0] == 'a') ++gSelectCommands;
            if (tok[0][0] == 's' && tok.size() >= 2 && c.name == "lagB") { // a local sound: the hit's alert (HitMarks)
                const auto cs = c.gc->configstrings.find(netgame::kSoundConfigstrings - 1 + std::atoi(tok[1].c_str()));
                if (cs != c.gc->configstrings.end() && cs->second == "MP_hit_alert") ++hit.sounds;
            }
            if (tok[0][0] == 'a' && !std::getenv("IW2_LAG_OLDSELECT")) netgame::NetWeaponSelection::serverCommand(tok, c.gc->configstrings, c.select);
            if (tok[0][0] == 't' && tok.size() >= 2) {
                const auto cs = c.gc->configstrings.find(netgame::kMenuConfigstrings + std::atoi(tok[1].c_str()));
                if (cs != c.gc->configstrings.end()) c.menuStack.push_back(cs->second);
            } else if (tok[0][0] == 'u') {
                if (!c.menuStack.empty()) c.menuStack.pop_back();
                c.answeredMenu.clear();
            } else if (tok[0][0] == 'v' && tok.size() >= 3) {
                c.cvars[tok[1]] = tok[2];
                if (c.view) c.view->cvars[tok[1]] = tok[2];
            }
        }
        if (c.menuStack.empty() || c.menuStack.back() == c.answeredMenu) return;
        const std::string top = c.menuStack.back();
        c.answeredMenu = top;
        if (top.rfind("serverinfo_", 0) == 0) respondMenu(c, "close");
        else if (top.rfind("team_", 0) == 0) respondMenu(c, "autoassign");
        // IW2_LAG_BSEMI: B takes the side's self-loading rifle (a shot per tap without the bolt's wait).
        else if (top.rfind("weapon_", 0) == 0 && c.name == "lagB" && std::getenv("IW2_LAG_BSEMI"))
            respondMenu(c, top == "weapon_german" ? "g43_mp" : top == "weapon_russian" ? "SVT40_mp" : "m1garand_mp");
        // IW2_LAG_SMG: both take the side's submachine gun (many shots with a hip spread, for the spread check's run).
        else if (top.rfind("weapon_", 0) == 0 && std::getenv("IW2_LAG_SMG"))
            respondMenu(c, top == "weapon_german" ? "mp40_mp" : top == "weapon_russian" ? "ppsh_mp" : top == "weapon_british" ? "sten_mp" : "thompson_mp");
        else if (top.rfind("weapon_", 0) == 0) respondMenu(c, top == "weapon_german" ? "kar98k_mp" : top == "weapon_russian" ? "mosin_nagant_mp" : top == "weapon_british" ? "enfield_mp" : "m1garand_mp");
    }

    // One frame of client i; returns the remote player i == 1 draws for client 0 (if any).
    void frame(size_t i, float forward, bool measuring, int64_t now) {
        NetClient& c = *clients[i];
        const int64_t netNow = now - gStart;
        c.gc->poll(netNow, 0);
        if (c.gc->state() == net::ClientState::Disconnected) return;
        if (c.gc->state() >= net::ClientState::Primed &&
            (c.gc->gamestates != std::get<0>(c.loadedGamestate) || c.gc->serverId != std::get<1>(c.loadedGamestate))) {
            const bool newMap = c.gc->serverId != std::get<1>(c.loadedGamestate) || !c.view;
            c.loadedGamestate = {c.gc->gamestates, c.gc->serverId};
            if (newMap) loadLevel(c);
        }
        serverCommands(c);
        if (!c.view || c.gc->state() < net::ClientState::Primed) return;
        for (const auto& [n, val] : netgame::RemoteView::syncedDvars(c.gc->configstrings)) c.view->cvars[n] = val;
        const net::ClientSnapshot* last = c.gc->latest();
        if (last) c.rv.apply(*c.view, *last, c.gc->configstrings, c.gc->clientNum, c.view->timeMs(), nullptr);
        // B's hit marker (HitMarks): every snapshot read since the last frame, for a new fade start.
        if (i == 1 && last)
            for (const net::ClientSnapshot* sn : c.gc->snapshotsFrom(-1e18)) {
                if (!sn->valid || (hit.lastMsg >= 0 && sn->messageNum <= hit.lastMsg && hit.lastMsg - sn->messageNum < 1000)) continue;
                hit.lastMsg = sn->messageNum;
                if (netgame::RemoteView::following(*sn)) continue; // another client's elements (a killcam)
                const int fade = markerFadeStart(*sn, c.gc->configstrings);
                if (std::exchange(hit.haveFade, true) && fade == hit.fade) continue;
                hit.fade = fade;
                if (fade == 0) continue;
                ++hit.markers;
                // Timed against the press before it; not after a stall of the machine (as the evenness checks).
                if (hit.pressMs < 0 || now - hit.pressMs > 1500) continue;
                if (hit.pressSettled && stalledMs < hit.pressMs) hit.delay.push_back(int(now - hit.pressMs));
                else ++hit.leftOut;
                if (std::getenv("IW2_LAG_TRACE")) std::printf("marker t=%lld fade start %d, %lld ms after the press\n", (long long)netNow, fade, (long long)(now - hit.pressMs));
                hit.pressMs = -1;
            }
        c.view->frame();
        (void)c.view->takeMpObituaries();
        (void)c.view->takeFxEvents();
        // IW2_LAG_ASWITCH: A changes between its two slot weapons every 1.7 s as iw2view does: the selection follows
        // the player's presses, the server command `a` and the spawn (NetWeaponSelection; IW2_LAG_OLDSELECT=1: the
        // earlier rule, every snapshot weapon unlike the one drawn is a scripted change, held off for 2 s after a press
        // until the snapshot first shows the selection). Counted: presses, other selection changes, the server's weapon.
        static const bool aSwitch = std::getenv("IW2_LAG_ASWITCH") != nullptr, oldSelect = std::getenv("IW2_LAG_OLDSELECT") != nullptr;
        if (aSwitch && i == 0 && c.view->player() && last) {
            const script::Value w = c.view->player()->obj->get("$weapon");
            const std::string name = w.isString() && w.asString() != "none" ? w.asString() : std::string();
            const netgame::PsFields sf = netgame::readPs(last->ps);
            const std::string before = c.select;
            if (oldSelect) {
                const bool lag = !c.select.empty() && name != c.select && now < c.selectUntil;
                if (name == c.select) c.selectUntil = 0;
                if (!lag && name != c.written) c.select = name, c.written = name;
            } else {
                c.selection.snapshot(sf.pmType, c.gc->gamestates, name, c.view->inventory(*c.view->player()).owned, c.select);
            }
            const game::Inventory& inv = c.view->inventory(*c.view->player());
            if (measuring && sf.pmType == 0 && now >= c.nextPress && !inv.slot[1].empty() && !inv.slot[2].empty()) {
                c.nextPress = now + (std::atoi(std::getenv("IW2_LAG_ASWITCH")) > 0 ? std::atoi(std::getenv("IW2_LAG_ASWITCH")) : 1700);
                c.select = c.select == inv.slot[1] ? inv.slot[2] : inv.slot[1];
                c.selectUntil = now + 2000;
                ++st.presses;
            } else if (c.select != before && measuring && !before.empty()) {
                ++st.selectFlips;
                if (std::getenv("IW2_LAG_TRACE")) std::printf("select t=%lld %s -> %s without a press (snapshot %s)\n", (long long)(now - gStart), before.c_str(), c.select.c_str(), name.c_str());
            }
            if (name != c.lastServerWeapon && measuring) ++st.serverWeaponChanges;
            c.lastServerWeapon = name;
            if (c.pweapon.name().empty())
                if (const auto* def = c.view->weapon(c.select)) c.pweapon.equip(c.select, *def);
            game::PlayerWeapon::Input wi;
            wi.weapon = c.select;
            c.pweapon.update(0.016f, wi);
            if (c.pweapon.equipped()) c.written = c.pweapon.name();
        } else if (c.view->player()) { // The weapon in hand (only its move parameters matter here).
            const script::Value w = c.view->player()->obj->get("$weapon");
            const std::string name = w.isString() && w.asString() != "none" ? w.asString() : std::string();
            if (!name.empty() && c.pweapon.name() != name)
                if (const auto* def = c.view->weapon(name)) c.pweapon.equip(name, *def);
            game::PlayerWeapon::Input wi;
            wi.weapon = c.pweapon.name();
            c.pweapon.update(0.016f, wi);
        }
        const float fwd = c.menuStack.empty() && !std::getenv("IW2_LAG_ASTILL") ? forward : 0.0f;
        const int clientTime = c.gc->commandTime(netNow);
        int weaponByte = 0;
        const std::string cmdWeapon = aSwitch && i == 0 ? c.select : c.pweapon.name();
        for (int wi = 1; wi <= netgame::kWeaponConfigstringCount && !cmdWeapon.empty(); ++wi)
            if (netgame::weaponNameFromList(c.gc->configstrings, wi) == cmdWeapon) {
                weaponByte = wi;
                break;
            }
        static const bool bFire = std::getenv("IW2_LAG_BFIRE") != nullptr;
        // IW2_LAG_BTAP=<ms>: B taps attack in one command every that many ms instead (a press the ready weapon fires
        // in the very command, so the press times the shot).
        static const int bTap = std::getenv("IW2_LAG_BTAP") ? std::atoi(std::getenv("IW2_LAG_BTAP")) : 0;
        uint32_t btn = bFire && gFireOn && i == 1 && (netNow / 150) % 2 ? 1u : 0u;
        if (bTap > 0 && i == 1) {
            btn = 0;
            if (gFireOn && now >= bTapNext) btn = 1, bTapNext = now + bTap;
        }
        // IW2_LAG_BADS: B aims down the sights while measuring (no hip spread: the bullet goes where B aims).
        static const bool bAds = std::getenv("IW2_LAG_BADS") != nullptr;
        const uint32_t adsBtn = bAds && gFireOn && i == 1 ? game::Button::Ads : 0u;
        if (i == 1 && btn && (!hitPressMs || now - hitPressMs > 1500)) hitPressMs = now, hitPressCmd = clientTime;
        if (i == 1) {
            if (btn && !bPrevBtn) bPresses.emplace_back(clientTime, now);
            if (btn && !bPrevBtn) ++hit.presses, hit.pressMs = now, hit.pressSettled = settled(now);
            bPrevBtn = btn != 0;
            while (bPresses.size() > 64) bPresses.pop_front();
        }
        if (i == 0 && measuring) {
            const int dt = int(netNow - st.clockLastMs), dc = clientTime - st.clockLastCmd;
            if (st.clockLastMs && dt >= 4 && dt < 60) {
                ++st.clockFrames;
                if (dc * 2 < dt && dt - dc > 6) ++st.clockHolds; // a burst of snapshots takes up to 6 ms by the slow rule
                if (((dc * 2 < dt && dt - dc > 6) || dc > dt * 2 + 4) && std::getenv("IW2_LAG_TRACE")) std::printf("clock t=%lld frame %d ms, command time +%d (delta %d)\n", (long long)netNow, dt, dc, c.gc->timeDelta());
                if (dc > dt * 2 + 4) ++st.clockLeaps;
            }
        }
        if (i == 0) st.clockLastMs = netNow, st.clockLastCmd = clientTime;
        // The client's view direction c.yaw is the command plus the server's delta_angles (docs/spec/net.md section 10
        // "View angles"): the command carries the view minus the delta.
        // IW2_LAG_TURRET=<yaw>,<pitch>: A looks that way and, while measuring, uses the turret in front of it, fires
        // it for 2 s and gets off again, every 6 s. Timed: the press to A's snapshot that shows it on the turret
        // (eFlags 0x300), the attack press to the first snapshot whose viewLockMode says the turret fired, and the
        // second use press to the snapshot without the turret bits.
        uint32_t aBtn = 0;
        float aPitch = 0;
        // IW2_LAG_AFIRE=<ms>: the walking A presses attack while measuring, in one command every that many ms (0: held
        // down), so its commands carry an action (what the server's command hold does with a client that fires).
        static const char* aFire = std::getenv("IW2_LAG_AFIRE");
        if (aFire && i == 0 && gFireOn && c.menuStack.empty()) {
            const int every = std::atoi(aFire);
            if (every <= 0) aBtn = 1;
            else if (now >= aTapNext) aBtn = 1, aTapNext = now + every;
        }
        static const char* turretSpec = std::getenv("IW2_LAG_TURRET");
        if (turretSpec && i == 0) {
            float ty = 0, tp = 0;
            std::sscanf(turretSpec, "%f,%f", &ty, &tp);
            c.yaw = ty, aPitch = tp;
            if (measuring && last) {
                const netgame::PsFields tf = netgame::readPs(last->ps);
                const bool on = (tf.eFlags & 0x300) != 0;
                if (!turretPhaseMs) turretPhaseMs = now;
                const int64_t ph = now - turretPhaseMs;
                if (ph < 32) aBtn = game::Button::Activate; // use (Activate)
                if (ph >= 32 && !useSeenMs && on) {
                    useSeenMs = now;
                    st.turretUse.push_back(int(now - turretPhaseMs));
                    std::printf("turret: on the gun %lld ms after the use press\n", (long long)(now - turretPhaseMs));
                }
                if (useSeenMs && now - useSeenMs >= 1000 && now - useSeenMs < 3000) {
                    aBtn = 1; // attack
                    if (!firePressMs) firePressMs = now;
                    if (!fireSeenMs && tf.viewLockMode == 2) {
                        fireSeenMs = now;
                        st.turretFire.push_back(int(now - firePressMs));
                        std::printf("turret: fired %lld ms after the attack press\n", (long long)(now - firePressMs));
                    }
                }
                if (useSeenMs && now - useSeenMs >= 3200 && now - useSeenMs < 3232) {
                    aBtn = game::Button::Activate;
                    if (!offPressMs) offPressMs = now;
                }
                if (offPressMs && !on && !offSeenMs) {
                    offSeenMs = now;
                    st.turretOff.push_back(int(now - offPressMs));
                    std::printf("turret: off the gun %lld ms after the use press\n", (long long)(now - offPressMs));
                }
                if (ph > 6000) turretPhaseMs = 0, useSeenMs = firePressMs = fireSeenMs = offPressMs = offSeenMs = 0;
            }
        }
        net::UserCmd uc = netgame::makeUserCmd(clientTime, btn | aBtn | adsBtn, fwd, 0, i == 1 ? c.pitch : aPitch, c.yaw, weaponByte);
        if (const net::ClientSnapshot* ds = c.gc->latest()) {
            const netgame::PsFields df = netgame::readPs(ds->ps);
            for (int k = 0; k < 3; ++k) uc.angles[k] = (uc.angles[k] - df.deltaAngles[k]) & 0xffff;
        }
        c.gc->sendCommand(uc, netNow);
        if (!last) return;
        const netgame::PsFields f = netgame::readPs(last->ps);
        if (c.predictorGamestate != c.gc->gamestates) {
            c.predictorGamestate = c.gc->gamestates;
            c.predictor.reset();
        }
        const netgame::WeaponMove wm = netgame::weaponMoveOf(c.pweapon);
        // As iw2view: the own player entity (and so its body clip) stands at the drawn origin, and the prediction skips it.
        const int self = std::getenv("IW2_LAG_NOPASS") ? -1 : c.view->player() ? c.view->player()->number : -1;
        c.ps = c.predictor.predict(c.view->collision(), f, c.gc->commandsAfter(f.commandTime), &wm, netNow, self);
        {
            const game::Vec d = c.predictor.drawOrigin(netNow);
            c.view->setPlayerOrigin({d[0], d[1], d[2]}, {0.0f, c.yaw, 0.0f});
        }
        if (const net::UserCmd* lc = c.gc->lastCommand()) c.predicted[lc->serverTime] = c.ps.origin;
        while (c.predicted.size() > 512) c.predicted.erase(c.predicted.begin());
        const bool newSnap = last->messageNum != c.lastSnapMsg;
        if (newSnap && measuring) { // the server time between snapshots, both clients
            if (c.lastSnapTime > 0 && last->serverTime > c.lastSnapTime) {
                ++st.snapGaps;
                if (last->serverTime - c.lastSnapTime > 50) ++st.snapGapsLong;
            }
            c.lastSnapTime = last->serverTime;
        }
        c.lastSnapMsg = last->messageNum;

        if (i == 1 && newSnap) { // B's shots the server fired: the press of the command that fired
            int added = (f.eventSequence - bSeq) & 0xff;
            if (bSeq < 0 || added > 4) added = 0;
            for (int k = 0; k < added; ++k) {
                const int ev = f.events[(f.eventSequence - 1 - k) & 3];
                if (ev != netgame::kEvFireWeapon && ev != netgame::kEvFireWeaponLastShot) continue;
                for (auto it = bPresses.rbegin(); it != bPresses.rend(); ++it)
                    if (it->first <= f.commandTime) {
                        shotWall = it->second, shotCmd = it->first;
                        st.shotAck.push_back(int(now - it->second));
                        if (aDamageWall && std::llabs(now - aDamageWall) < 200) {
                            st.shotHit.push_back(int(aDamageWall - shotWall));
                            if (std::getenv("IW2_LAG_TRACE")) std::printf("shot hit t=%lld: A's snapshot shows the damage %lld ms after B's press (cmd %d)\n", (long long)(now - gStart), (long long)(aDamageWall - shotWall), shotCmd);
                            if (aDamageKilled) deathShotWall = shotWall;
                            aDamageWall = 0;
                        }
                        break;
                    }
            }
            bSeq = f.eventSequence;
        }
        if (i == 1 && newSnap) { // B's commands: the wall time from sending one to the snapshot that acknowledges it
            for (auto it = ackWait.begin(); it != ackWait.end() && it->first <= f.commandTime;) {
                st.ackDelay.push_back(int(now - it->second));
                it = ackWait.erase(it);
            }
        }
        if (i == 1 && measuring && (clientTime % 100) < 16 && (ackWait.empty() || ackWait.rbegin()->first < clientTime)) ackWait[clientTime] = now;
        if (i == 0 && newSnap) { // A's health against B's first fire press since the last hit (IW2_LAG_BFIRE)
            int hp = 0;
            std::memcpy(&hp, last->ps.data() + 300, 4);
            // Matched with B's shot when B reads the same server frame (B's frame may come after A's).
            if (hp < aHealth) aDamageWall = now, aDamageKilled = hp <= 0;
            if (hp < aHealth && hitPressMs) {
                st.hitDelay.push_back(int(now - hitPressMs));
                if (std::getenv("IW2_LAG_TRACE")) std::printf("hit t=%lld health %d -> %d, %lld ms after the press (cmd %d, snap %d)\n", (long long)(now - gStart), aHealth, hp, (long long)(now - hitPressMs), hitPressCmd, last->serverTime);
                hitPressMs = 0;
            }
            if (hp <= 0 && aHealth > 0) aDeadMs = now;
            aHealth = hp;
        }
        if (i == 0) {
            if (aPm != 0 && f.pmType == 0) aSpawnMs = now;
            aPm = f.pmType;
            if (newSnap && measuring && f.pmType == 0) {
                const auto it = c.predicted.find(f.commandTime);
                if (it != c.predicted.end()) {
                    const float dx = it->second[0] - f.origin[0], dy = it->second[1] - f.origin[1], dz = it->second[2] - f.origin[2];
                    const float e = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (e < 64.0f) st.predErr.push_back(e);
                    if (e > 2.0f && std::getenv("IW2_LAG_TRACE"))
                        std::printf("miss t=%lld cmd=%d along %.1f (predicted - server), vx %.0f\n", (long long)(now - gStart), f.commandTime, double(dx * walkDir), double(f.velocity[0]));
                    st.walked += std::fabs(f.origin[0] - st.lastX) < 64 ? std::fabs(f.origin[0] - st.lastX) : 0.0f;
                    if (now - dirChangeMs > 700) {
                        const float back = rServer.add(f.origin[0] * walkDir, dirChangeMs);
                        if (back > 0.01f) st.serverBack.push_back(back);
                    }
                    st.lastX = f.origin[0];
                    st.haveX = true;
                    ++st.predChecks;
                }
            }
            // The drawn origin frame to frame against the walk direction (yaw 0: +x; the walk sign flips).
            const game::Vec d = c.predictor.drawOrigin(netNow);
            if (haveSelf && measuring && now - dirChangeMs > 600) {
                const float back = rSelf.add(d[0] * walkDir, dirChangeMs);
                if (back > 0.01f) st.selfBack.push_back(back);
            }
            selfTrail.emplace_back(now, d[0] * walkDir);
            while (selfTrail.size() > 400) selfTrail.pop_front();
            lastSelf = d;
            haveSelf = true;
        } else {
            const net::ClientSnapshot *a = nullptr, *b = nullptr;
            float frac = 0;
            const double drawT = c.gc->drawTime(netNow); // docs/spec/net.md section 10 "Drawn time"
            if (!c.gc->interpolation(drawT, a, b, frac)) return;
            const int aNum = netgame::RemoteView::worldSlot(clients[0]->gc->clientNum, c.gc->clientNum);
            if (newSnap && measuring && now - dirChangeMs > 900 && clients[0]->menuStack.empty())
                for (const auto& p : netgame::RemoteView::players(*last, *last, 0.0f, c.gc->clientNum, c.gc->configstrings)) {
                    if (p.client != aNum || p.dead || p.hidden) continue;
                    // Per 50 ms of snapshot time (the snapshots between the frames are 16 or 17 ms apart).
                    const int span = last->serverTime - obsLastTime;
                    const float d = std::hypot(p.origin[0] - obsLast[0], p.origin[1] - obsLast[1]) * (span > 0 && span < 50 ? 50.0f / float(span) : 1.0f);
                    obsLastTime = last->serverTime;
                    if (obsLegOk == dirChangeMs && d < 200.0f && span > 0) {
                        st.obsAccDist += std::hypot(p.origin[0] - obsLast[0], p.origin[1] - obsLast[1]);
                        st.obsAccSpan += span;
                        if (st.obsAccSpan >= 50) {
                            if (settled(now)) {
                                st.obsFrameStep.push_back(st.obsAccDist * 50.0f / float(st.obsAccSpan));
                                st.obsFrameLeg.push_back(dirChangeMs);
                            }
                            else ++st.obsSkipped;
                            st.obsAccDist = 0;
                            st.obsAccSpan = 0;
                        }
                    } else {
                        st.obsAccDist = 0;
                        st.obsAccSpan = 0;
                    }
                    if (obsLegOk == dirChangeMs && d < 200.0f) {
                        st.obsStep.push_back(d);
                        if (d < 0.5f) {
                            if (++st.obsStallRun == 2) ++st.obsStalls;
                        } else {
                            st.obsStallRun = 0;
                        }
                        if (std::getenv("IW2_LAG_TRACE") && (d < 0.5f || d > 20.0f)) std::printf("obs t=%lld snap %d A moved %.1f\n", (long long)(now - gStart), last->serverTime, double(d));
                    } else {
                        st.obsStallRun = 0;
                    }
                    obsLegOk = dirChangeMs;
                    obsLast = {p.origin[0], p.origin[1], p.origin[2]};
                }
            if (newSnap && aDeadMs && now - aDeadMs < 2000) {
                int corpses = 0, aEt = -1;
                for (const auto& [num, es] : last->entities) {
                    int et = 0;
                    std::memcpy(&et, es.data() + 4, 4);
                    if (num == clients[0]->gc->clientNum) aEt = et;
                    if (et == 2) ++corpses;
                }
                std::string ev;
                for (const auto& [num, es] : last->entities) { int et = 0; std::memcpy(&et, es.data() + 4, 4); if (et >= 10) ev += " " + std::to_string(et); }
                std::printf("deathtrace +%lld ms snap %d: A entity type %d, bodies %d, events%s\n", (long long)(now - aDeadMs), last->serverTime, aEt, corpses, ev.c_str());
            }
            if (newSnap && aDeadMs)
                for (const auto& p : netgame::RemoteView::players(*last, *last, 0.0f, c.gc->clientNum, c.gc->configstrings))
                    if (p.client == aNum && p.dead) {
                        std::printf("death: B's snapshot %d shows A dead %lld ms after A's own snapshot showed health 0\n", last->serverTime, (long long)(now - aDeadMs));
                        aDeadMs = 0;
                    }
            if (deathShotWall) {
                bool drawnAlive = false;
                for (const auto& p : netgame::RemoteView::players(*a, *b, frac, c.gc->clientNum, c.gc->configstrings))
                    if (p.client == aNum && !p.dead && !p.hidden) drawnAlive = true;
                if (!drawnAlive) {
                    st.shotDrawnDead.push_back(int(now - deathShotWall));
                    if (std::getenv("IW2_LAG_TRACE")) std::printf("shot kill t=%lld: B draws A dead %lld ms after the press\n", (long long)(now - gStart), (long long)(now - deathShotWall));
                    deathShotWall = 0;
                }
            }
            auto drawn = netgame::RemoteView::players(*a, *b, frac, c.gc->clientNum, c.gc->configstrings);
            netgame::RemoteView::extrapolate(drawn, c.gc->pastNewestMs(drawT));
            for (const auto& p : drawn) {
                if (p.client != aNum || p.dead || p.hidden) continue;
                const game::Vec o{p.origin[0], p.origin[1], p.origin[2]};
                // B draws A one interpolation delay later: A's direction change shows up ~ a round trip later.
                if (haveOther && measuring && now - dirChangeMs > 900) {
                    const float back = rOther.add(o[0] * walkDir, dirChangeMs);
                    if (back > 0.01f) st.otherBack.push_back(back);
                    // Frame to frame (frames of a usual length only; A must be walking: no menu, not just turned, not blocked).
                    const int dt = int(now - drawnLastMs);
                    // The server has A moving (his velocity in the newest snapshot): not against a wall.
                    const bool moving = std::hypot(p.velocity[0], p.velocity[1]) > 40.0f;
                    if (clients[0]->menuStack.empty() && dt >= 4 && dt < 13 && moving && !settled(now)) {
                        ++st.drawnSkipped;
                    } else if (clients[0]->menuStack.empty() && dt >= 4 && dt < 13 && moving) {
                        const float step = std::hypot(o[0] - lastOther[0], o[1] - lastOther[1]);
                        ++st.drawnFrames;
                        if (step < 0.05f) ++st.drawnStands;
                        const float jump = kDrawnJump * float(std::max(dt, 8)) / 8.0f;
                        if (step > jump && step < 200.0f) ++st.drawnJumps;
                        if (step < 200.0f) st.drawnMax = std::max(st.drawnMax, step);
                        st.drawnLead.push_back(last->serverTime - int(drawT));
                        // How long ago A drew himself where B draws him now (the whole path: A's commands, the server,
                        // the snapshot, B's clock), on a straight leg.
                        if (now - dirChangeMs > 1500 && step > 0.3f) {
                            const float at = o[0] * walkDir;
                            for (size_t k = selfTrail.size(); k-- > 1;)
                                if (selfTrail[k - 1].second <= at && selfTrail[k].second >= at) {
                                    const float span = selfTrail[k].second - selfTrail[k - 1].second;
                                    const float f = span > 0 ? (at - selfTrail[k - 1].second) / span : 0.0f;
                                    st.seenDelay.push_back(int(now - selfTrail[k - 1].first - int64_t(f * float(selfTrail[k].first - selfTrail[k - 1].first))));
                                    break;
                                }
                        }
                        if (std::getenv("IW2_LAG_TRACE") && step > jump) std::printf("drawn t=%lld A moved %.1f in a frame of %d ms\n", (long long)netNow, double(step), dt);
                    }
                }
                drawnLastMs = now;
                lastOther = o;
                haveOther = true;
            }
        }
    }
};

// starved (optional): set when the machine stalled this process or the server during the measured stretch (Run::stall);
// the frames after a stall are left out of the evenness checks.

bool runProfile(const fs::Vfs& vfs, const std::string& mainDir, const std::string& serverExe, const Profile& prof, double seconds,
                bool* starved = nullptr, bool* unjudged = nullptr) {
    int64_t prevIter = 0, prevFrameMs = 8, lateFrameSeen = 0;
    ServerProcess server;
    setenv("IW2_NET_TRACE", "2", 1); // 2: the server's frame lines tell its stalls
    if (std::getenv("IW2_LAG_REMOTE")) {
        server.port = 28960; // not started: the clients connect to the remote server
    } else if (!server.start(serverExe, {mainDir, std::getenv("IW2_LAG_MAP") ? std::getenv("IW2_LAG_MAP") : "mp_toujane", "dm", "--port", "0", "--bots", std::getenv("IW2_LAG_BOTS") ? std::getenv("IW2_LAG_BOTS") : "0", "--maxclients", "20", "+set", "sv_snaps", std::getenv("IW2_LAG_SVSNAPS") ? std::getenv("IW2_LAG_SVSNAPS") : "60", "+set", "scr_dm_timelimit", "0",
                                  "+set", "scr_dm_scorelimit", "0"})) {
        std::cerr << "cannot start the server\n";
        return false;
    }
    const int64_t t0 = nowMs();
    while (!server.port && server.alive() && nowMs() - t0 < 120000) {
        server.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!server.port) {
        std::cerr << "the server did not start\n";
        server.stop();
        return false;
    }
    Relay relay(prof, 12345u, uint16_t(server.port));
    Run run(vfs);
    run.addClient("lagA", relay.addLink());
    const uint16_t portB = relay.addLink();
    const int64_t deadline = nowMs() + std::max<int64_t>(90000, int64_t(seconds * 1000) + 60000);
    bool ok = true, clientDropped = false;
    int64_t measureStart = 0, measureEnd = 0;
    while (nowMs() < deadline) {
        const int64_t now = nowMs();
        if (measureStart && prevIter && now - prevIter - prevFrameMs > kStallMs) run.stall(now);
        prevIter = now;
        server.pump();
        if (server.lateFrameMs != lateFrameSeen) {
            lateFrameSeen = server.lateFrameMs;
            if (measureStart) run.stall(now);
        }
        relay.pump(now);
        // B joins once A is in (one level load at a time).
        if (run.clients.size() == 1 && run.clients[0]->view) run.addClient("lagB", portB);
        const bool playing = run.clients.size() == 2 && run.aPm == 0 && run.aSpawnMs && now - run.aSpawnMs > 1500 &&
                             run.clients[1]->gc->state() == net::ClientState::Active;
        if (playing && !measureStart) {
            measureStart = now;
            run.dirChangeMs = now;
            measureEnd = now + int64_t(seconds * 1000);
        }
        // A walks along x, turning back every 2.5 s (the forward move with the yaw flipped by 180).
        if (measureStart && now - run.dirChangeMs > 2500) {
            run.walkDir = -run.walkDir;
            if (!std::getenv("IW2_LAG_TURRET")) run.clients[0]->yaw = run.walkDir > 0 ? 0.0f : 180.0f;
            run.dirChangeMs = now;
        }
        const bool measuring = measureStart && now < measureEnd;
        gFireOn = measuring;
        if (std::getenv("IW2_LAG_TRACE") && now / 1000 != (now - 8) / 1000)
            std::printf("t=%lld A state %d snaps %d gamestates %d\n", (long long)(now - t0), int(run.clients[0]->gc->state()), run.clients[0]->gc->snapshots, run.clients[0]->gc->gamestates);
        run.frame(0, measureStart ? 1.0f : 0.0f, measuring, now);
        relay.pump(nowMs());
        if (run.clients.size() == 2) {
            static const bool bWalk = std::getenv("IW2_LAG_BWALK") != nullptr;
            if (bWalk) run.clients[1]->yaw = float((now / 1500) % 4) * 90.0f;
            if (std::getenv("IW2_LAG_BAIM") && run.haveOther) { // B faces A (and walks at it with IW2_LAG_BWALK)
                const auto& me = run.clients[1]->ps.origin;
                run.clients[1]->yaw = std::atan2(run.lastOther[1] - me[1], run.lastOther[0] - me[0]) * 180.0f / float(M_PI);
                // ... at the middle of his body from B's eye (60 above its origin); a positive pitch looks down.
                run.clients[1]->pitch = -std::atan2(run.lastOther[2] + 36.0f - (me[2] + 60.0f), std::hypot(run.lastOther[0] - me[0], run.lastOther[1] - me[1])) * 180.0f / float(M_PI);
            }
            run.frame(1, bWalk && measureStart ? 1.0f : 0.0f, measuring, now);
        }
        // (The hit marker run goes on for a second without shots: the last hit's marker and its sound are on their way.)
        static const bool hitmarkRun = std::getenv("IW2_LAG_HITMARK") != nullptr;
        if (measureStart && now >= measureEnd + (hitmarkRun ? 1000 : 0)) break;
        // The server's ping of both clients (status) half way through.
        if (measureStart && !server.collect && now > measureStart + int64_t(seconds * 500)) {
            server.collect = true;
            server.command("status");
        }
        if (!std::getenv("IW2_LAG_REMOTE") && !server.alive()) break;
        bool dropped = false;
        for (auto& c : run.clients) dropped |= c->gc->state() == net::ClientState::Disconnected;
        if (dropped) {
            std::cerr << "relay " << relay.sent << " queued " << relay.queue.size() << " port " << server.port << "; a client dropped:";
            for (const auto& c : run.clients) std::cerr << " [" << c->gc->error << "]";  // the second client may not have joined yet
            std::cerr << "\n";
            ok = false, clientDropped = true;
            break;
        }
        // About 125 frames a second, the relay pumped in between.
        // Frame times of a real client: 8 ms, sometimes a slow frame, rarely a hitch (IW2_LAG_HITCH=1).
        int frameMs = 8;
        if (std::getenv("IW2_LAG_HITCH")) {
            const double r = relay.uni();
            frameMs = r < 0.01 ? 150 : r < 0.08 ? 30 : 8 + int(relay.uni() * 10);
        } else if (const char* fm = std::getenv("IW2_LAG_FRAME")) {
            frameMs = std::atoi(fm);
        }
        prevFrameMs = frameMs;
        const int64_t until = now + frameMs;
        while (nowMs() < until) {
            relay.pump(nowMs());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    server.pump();
    for (const auto& l : server.status) std::printf("  status: %s\n", l.c_str());
    for (auto& c : run.clients) c->gc->disconnect();
    for (int k = 0; k < 20; ++k) relay.pump(nowMs() + 1000);
    server.stop();
    if (!measureStart) {
        std::cerr << prof.name << ": never walked (server " << (server.alive() ? "running" : "gone") << ")\n";
        return false;
    }
    const Stats& s = run.st;
    if (starved) *starved = s.stalls > 0;
    bool notJudged = false; // an evenness check left out because of the stalls
    if (s.stalls)
        std::printf("%s: %d stalls of this process or the server over %d ms (the machine was busy); left out for %d ms after each: %d game "
                    "frames of A's walk, %d drawn frames\n",
                    prof.name.c_str(), s.stalls, int(kStallMs), int(kSettleMs), s.obsSkipped, s.drawnSkipped);
    std::printf("%s: A walked %.0f units on the server (%.0f units/s), server track step back max %.1f; %d blackouts\n", prof.name.c_str(),
                double(s.walked), double(s.walked / seconds), double(s.maxOf(s.serverBack)), relay.blackouts);
    for (const auto& [k, n] : server.trace) std::printf("  server %s: %d\n", k.c_str(), n);
    std::printf("%s: relay %d datagrams, %d lost, %d reordered; prediction checks %d, error max %.1f, over 1 unit %d, over %.0f %d; "
                "own view falls back max %.1f, over %.0f %d; other's view falls back max %.1f, over %.0f %d\n",
                prof.name.c_str(), relay.sent, relay.lost, relay.reordered, s.predChecks, double(s.maxOf(s.predErr)), s.over(s.predErr, 1.0f),
                double(kMaxSnap), s.over(s.predErr, kMaxSnap), double(s.maxOf(s.selfBack)), double(kMaxSnap), s.over(s.selfBack, kMaxSnap),
                double(s.maxOf(s.otherBack)), double(kMaxSnap), s.over(s.otherBack, kMaxSnap));
    std::printf("%s: A as B receives him: %zu snapshots, step max %.1f, over 20 units %d, stalls (2+ snapshots without a move) %d\n", prof.name.c_str(),
                s.obsStep.size(), double(s.maxOf(s.obsStep)), s.over(s.obsStep, 20.0f), s.obsStalls);
    std::printf("%s: A's command clock: %d frames, stood in %d, leapt in %d\n", prof.name.c_str(), s.clockFrames, s.clockHolds, s.clockLeaps);
    {
        if (!s.seenDelay.empty()) {
            std::vector<int> sd = s.seenDelay;
            std::sort(sd.begin(), sd.end());
            std::printf("%s: B draws A where A drew himself %d ms before (median; 10%% %d, 90%% %d, 99%% %d; %zu frames)\n", prof.name.c_str(), sd[sd.size() / 2],
                        sd[sd.size() / 10], sd[sd.size() * 9 / 10], sd[sd.size() * 99 / 100], sd.size());
        }
        std::vector<int> lead = s.drawnLead;
        std::sort(lead.begin(), lead.end());
        std::printf("%s: A as B draws him: %d frames, without a move %d, step over %.1f units %d (max %.1f); drawn time %d ms before the newest snapshot (median)\n",
                    prof.name.c_str(), s.drawnFrames, s.drawnStands, double(kDrawnJump), s.drawnJumps, double(s.drawnMax), lead.empty() ? 0 : lead[lead.size() / 2]);
    }
    std::printf("%s: snapshots: %d, %d of them more than one server frame (50 ms) after the previous one\n", prof.name.c_str(), s.snapGaps, s.snapGapsLong);
    for (const auto& c : run.clients) // the whole connection: how many came as a delta of an earlier one, how many could not be read
        std::printf("%s: %s got %d snapshots, %d of them deltas, %d dropped\n", prof.name.c_str(), c->gc->name.c_str(), c->gc->snapshots, c->gc->deltaSnapshots,
                    c->gc->droppedSnapshots);
    auto pct = [&](const char* what, std::vector<int> h) {
        if (h.empty()) return;
        std::sort(h.begin(), h.end());
        std::printf("%s: %s: %zu, median %d ms, 90%% %d ms, max %d ms\n", prof.name.c_str(), what, h.size(), h[h.size() / 2], h[h.size() * 9 / 10], h.back());
    };
    pct("A's use press to the snapshot on the turret", s.turretUse);
    pct("A's attack press to the snapshot with the turret's shot", s.turretFire);
    pct("A's use press to the snapshot off the turret", s.turretOff);
    pct("B's press to its snapshot with the shot", s.shotAck);
    pct("B's press to A's snapshot with the damage", s.shotHit);
    pct("B's press to B drawing A dead", s.shotDrawnDead);
    if (!s.ackDelay.empty()) {
        std::vector<int> h = s.ackDelay;
        std::sort(h.begin(), h.end());
        std::printf("%s: B's command to its acknowledgement: %zu, median %d ms, 90%% %d ms, max %d ms\n", prof.name.c_str(), h.size(), h[h.size() / 2], h[h.size() * 9 / 10], h.back());
    }
    if (!s.hitDelay.empty()) {
        std::vector<int> h = s.hitDelay;
        std::sort(h.begin(), h.end());
        std::printf("%s: B's fire press to A's lower health: %zu hits, median %d ms, max %d ms\n", prof.name.c_str(), h.size(), h[h.size() / 2], h.back());
    }
    // A clean path: the server sends the walking A sampled evenly (docs/spec/net.md section 10 "Player positions in a
    // snapshot"), so the steps of his walk between B's snapshots are alike; where his last command left him they differ
    // by a command (IW2_PLAYER_PLAIN=1 fails here).
    if (prof.name == "loopback") {
        std::vector<float> steps = s.obsFrameStep;
        std::sort(steps.begin(), steps.end());
        const float median = steps.empty() ? 0.0f : steps[steps.size() / 2];
        int walking = 0, uneven = 0;
        const auto& fs = s.obsFrameStep;
        for (size_t i = 0; i < fs.size(); ++i) {
            const float d = fs[i];
            if (d < 0.7f * median || d > 1.3f * median) continue;  // standing at a wall, starting, turning
            // The game frames around it in the same leg (two on each side), their median.
            std::vector<float> around;
            for (size_t j = i >= 2 ? i - 2 : 0; j <= i + 2 && j < fs.size(); ++j)
                if (j != i && s.obsFrameLeg[j] == s.obsFrameLeg[i] && fs[j] >= 0.7f * median && fs[j] <= 1.3f * median) around.push_back(fs[j]);
            if (around.size() < 2) continue;
            std::sort(around.begin(), around.end());
            const float local = (around[(around.size() - 1) / 2] + around[around.size() / 2]) * 0.5f;
            ++walking;
            if (std::fabs(d - local) > 0.06f * local) ++uneven;
        }
        std::printf("%s: A's walk in B's snapshots: %d game frames (median %.2f units), %d more than 6 %% off the ones around them\n",
                    prof.name.c_str(), walking, double(median), uneven);
        // A that spawned against a wall does not walk (the spawn point is the server's choice): nothing to judge then.
        if (median < 1.0f) std::printf("%s: A did not walk (median step %.2f): the evenness is not judged in this run\n", prof.name.c_str(), double(median));
        else if (walking < int(20 * seconds / 10.0) && s.obsSkipped > 0) {
            std::printf("%s: too few game frames of A's walk away from the machine's stalls: the evenness is not judged in this run\n", prof.name.c_str());
            notJudged = true;
        } else if (walking < int(20 * seconds / 10.0) || uneven * 20 > walking) {
            std::printf("FAIL %s: the walking A's places in B's snapshots are uneven\n", prof.name.c_str());
            ok = false;
        }
    }
    const bool drawnJudged = s.drawnFrames >= int(150 * seconds / 10.0) || s.drawnSkipped == 0;
    // Scan storms on B's path (docs/spec/net.md section 10 "Drawn time"): B draws the walking A without a step that
    // makes up for a held frame, and holds him in few frames (the dark stretches are longer than what the clock's
    // late-stretch cover and the 30 ms past the newest snapshot bridge; drawn at the clock, with the stretches counted
    // only 200 ms apart, A stood in about 15 % of the frames and leapt after each: IW2_CLOCK_STRETCHGAP=100000000
    // IW2_CLOCK_DRAWLAG=0 fails here).
    // (A's spawn decides how much of his walk is free of walls: the scan check asks for fewer frames than spike's.)
    const bool scanJudged = s.drawnFrames >= int(100 * seconds / 10.0) || s.drawnSkipped == 0;
    if (prof.name == "scan" && !scanJudged) {
        std::printf("%s: too few drawn frames away from the machine's stalls: B's drawing of A is not judged in this run\n", prof.name.c_str());
        notJudged = true;
    }
    if (prof.name == "scan" && scanJudged && s.drawnFrames < int(100 * seconds / 10.0)) {
        std::printf("FAIL %s: too few frames in which B draws the walking A\n", prof.name.c_str());
        ok = false;
    }
    if (prof.name == "scan" && scanJudged && (s.drawnJumps > int(seconds / 10.0) || s.drawnStands * 100 > s.drawnFrames * kMaxScanStandPercent)) {
        std::printf("FAIL %s: B draws A held and then moved at once in the scan storms\n", prof.name.c_str());
        ok = false;
    }
    if (prof.name == "spike" && !drawnJudged) {
        std::printf("%s: too few drawn frames away from the machine's stalls: B's drawing of A is not judged in this run\n", prof.name.c_str());
        notJudged = true;
    }
    if (prof.name == "spike" && drawnJudged && s.drawnFrames < int(150 * seconds / 10.0)) {
        std::printf("FAIL %s: too few frames in which B draws the walking A\n", prof.name.c_str());
        ok = false;
    }
    if (prof.name == "spike" && drawnJudged &&
        (s.drawnJumps > int(kMaxDrawnJumps * seconds / 10.0) || s.drawnStands * 100 > s.drawnFrames)) {
        std::printf("FAIL %s: B draws A held and then moved at once\n", prof.name.c_str());
        ok = false;
    }
    // A path that is dark at regular times: the clock must settle and run evenly (docs/spec/net.md section 10
    // "Client time: the even clock").
    if (prof.darkPeriodMs > 0 && (s.clockHolds > 0 || s.clockLeaps > 0)) {
        std::printf("FAIL %s: the command clock stood or leapt\n", prof.name.c_str());
        ok = false;
    }
    if (s.predChecks < 50) {
        std::printf("FAIL %s: too few prediction checks\n", prof.name.c_str());
        ok = false;
    }
    if (s.maxOf(s.predErr) > kMaxSnap || s.maxOf(s.serverBack) > kMaxSnap || s.maxOf(s.selfBack) > kMaxSnap || s.maxOf(s.otherBack) > kMaxSnap) {
        std::printf("FAIL %s: a position snap over %.0f units\n", prof.name.c_str(), double(kMaxSnap));
        ok = false;
    }
    if (std::getenv("IW2_LAG_ASWITCH")) {
        // The weapon run checks only the selection (the walk with weapon changes under the rate limits, often on a
        // loaded machine, is not the movement measurement above): its result replaces the others.
        ok = s.presses > 0 && gSelectCommands > 0;
        std::printf("%s: selection commands from the server: %d\n", prof.name.c_str(), gSelectCommands);
        if (!ok) std::printf("FAIL %s: no weapon change pressed or no selection command (the spawn weapon) received\n", prof.name.c_str());
    }
    if (std::getenv("IW2_LAG_HITMARK")) {
        // The hit marker run checks only the marker (docs/spec/net.md section 10 "Commands on a bursty path", actions
        // are not held): its result replaces the others.
        const HitMarks& h = run.hit;
        std::vector<int> d = h.delay;
        std::sort(d.begin(), d.end());
        const int p50 = d.empty() ? -1 : d[d.size() / 2], p90 = d.empty() ? -1 : d[std::min(d.size() - 1, d.size() * 9 / 10)];
        std::printf("%s: hit marker: %d presses, %d hits of the server (hit sounds), %d markers in B's snapshots; press to the frame with the marker: "
                    "%zu timed (%d left out after stalls), p50 %d ms, p90 %d ms, max %d ms; attack presses the server read %d, held %d\n",
                    prof.name.c_str(), h.presses, h.sounds, h.markers, d.size(), h.leftOut, p50, p90, d.empty() ? -1 : d.back(), server.trace["shot"],
                    server.shotsHeld);
        if ((!ok && !clientDropped) || notJudged) std::printf("%s: (the movement checks above are not part of the hit marker run's result)\n", prof.name.c_str());
        ok = !clientDropped, notJudged = false;
        const size_t need = size_t(seconds * 0.5); // about 1.1 hits a second on an idle machine
        if (d.size() < need && h.leftOut > 0) {
            std::printf("%s: too few hits away from the machine's stalls: the hit marker is not judged in this run\n", prof.name.c_str());
            notJudged = true;
        } else if (d.size() < need) {
            std::printf("FAIL %s: too few hits\n", prof.name.c_str());
            ok = false;
        } else if (p50 > kMaxMarkerP50 || p90 > kMaxMarkerP90) {
            std::printf("FAIL %s: the hit marker comes late after the press (limits: p50 %d ms, p90 %d ms)\n", prof.name.c_str(), kMaxMarkerP50, kMaxMarkerP90);
            ok = false;
        }
        if (server.shotsHeld > 0 || server.trace["shot"] == 0) {
            std::printf("FAIL %s: the server held a command with the attack button (or traced none)\n", prof.name.c_str());
            ok = false;
        }
        if (h.markers != h.sounds) {
            std::printf("FAIL %s: the server's hits and the markers in B's snapshots differ\n", prof.name.c_str());
            ok = false;
        }
    }
    if (s.presses > 0) {
        std::printf("%s: A's weapon: %d presses, %d selection changes without a press, %d weapon changes in the snapshots\n", prof.name.c_str(), s.presses, s.selectFlips, s.serverWeaponChanges);
        if (s.selectFlips > 0) {
            std::printf("FAIL %s: the selection changed without a press\n", prof.name.c_str());
            ok = false;
        }
    }
    // The server's spread check: these clients send the views they have, so none of them may be flagged, whatever the
    // path does to their commands (a result of every run).
    for (const auto& [slot, sums] : server.spreadSums) std::printf("%s: spread check %s: %s\n", prof.name.c_str(), slot.c_str(), sums.c_str());
    if (std::getenv("IW2_LAG_SPREAD")) {
        // The spread check's run checks only that: both clients fired enough from the hip to be judged, and neither
        // was flagged; its result replaces the others.
        int judged = 0;
        for (const auto& [slot, sums] : server.spreadSums)
            if (const size_t at = sums.find("shots="); at != std::string::npos && std::atoi(sums.c_str() + at + 6) >= 64) ++judged;
        if ((!ok && !clientDropped) || notJudged) std::printf("%s: (the movement checks above are not part of the spread check run's result)\n", prof.name.c_str());
        ok = !clientDropped, notJudged = false;
        if (judged < 2) {
            std::printf("FAIL %s: fewer than 64 counted shots of a client\n", prof.name.c_str());
            ok = false;
        }
    }
    if (server.spreadFlags > 0) {
        std::printf("FAIL %s: the server's spread check flagged a client (%d times)\n", prof.name.c_str(), server.spreadFlags);
        ok = false;
    }
    if (unjudged) *unjudged = notJudged;
    return ok;
}

} // namespace

int main() {
    const char* mainDir = std::getenv("IW2_MAIN");
    const char* serverExe = std::getenv("IW2_LAG_SERVER");
    if (!mainDir || !serverExe) {
        std::cerr << "IW2_MAIN and IW2_LAG_SERVER must be set\n";
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    // IW2_LAG_HITMARK: B taps a self-loading rifle every 400 ms, sights up, aimed at A; the server (which gets this
    // environment) keeps A alive and puts the two in sight of each other on the default map, A's walk across B's view.
    if (std::getenv("IW2_LAG_HITMARK")) {
        for (const char* on : {"IW2_LAG_BFIRE", "IW2_LAG_BAIM", "IW2_LAG_BSEMI", "IW2_LAG_BADS"}) setenv(on, "1", 0);
        setenv("IW2_LAG_BTAP", "400", 0);
        setenv("IW2_MP_DEMIGOD", "lagA", 0);
        setenv("IW2_MP_PLACE", "lagA=1234,2433,111;lagB=1000,2233,111", 0);
    }
    // IW2_LAG_SPREAD: both clients fire submachine guns from the hip the whole run, A walking and B turned at A, and
    // neither can die; the server's spread check must flag neither (docs/spec/net.md section 13 "Spread check").
    if (std::getenv("IW2_LAG_SPREAD")) {
        for (const char* on : {"IW2_LAG_BFIRE", "IW2_LAG_BAIM", "IW2_LAG_SMG"}) setenv(on, "1", 0);
        setenv("IW2_LAG_AFIRE", "0", 0);
        setenv("IW2_MP_DEMIGOD", "lagA;lagB", 0);
    }
    fs::Vfs vfs;
    vfs.mountDirectory(mainDir);
    gStart = nowMs();
    const double seconds = std::getenv("IW2_LAG_SECONDS") ? std::atof(std::getenv("IW2_LAG_SECONDS")) : 10.0;
    const std::vector<Profile> profiles = {{"loopback", 0, 0, 0, 0.0, 0.0}, {"wan", 40, 45, 10, 0.015, 0.02}, {"wifi", 1, 20, 10, 0.005, 0.0}, {"wifigood", 2, 6, 5, 0.002, 0.0}, {"wifiburst", 2, 25, 15, 0.01, 0.0, 0.004}, {"wifistall", 2, 25, 15, 0.0, 0.0, 0.004, true}, {"radio", 2, 6, 2, 0.0, 0.0, 0.0, false, 520, 220}, {"spike", 2, 4, 2, 0.0, 0.0, 0.0, false, 500, 85},
                                           {"scan", 1, 3, 1, 0.0, 0.0, 0.0, false, 0, 0, 6000, 17, 1}, {"scana", 1, 3, 1, 0.0, 0.0, 0.0, false, 0, 0, 6000, 17, 0}, {"scanboth", 1, 3, 1, 0.0, 0.0, 0.0, false, 0, 0, 6000, 17, -1},
                                           {"scanreal", 1, 3, 1, 0.0, 0.0, 0.0, false, 0, 0, 13900, 17, -1}};
    const char* only = std::getenv("IW2_LAG_PROFILE");
    // IW2_LAG_RELAY=[<server address>:]<server port>: only the relay with the profile (default wifiburst), for real
    // clients (they connect to 127.0.0.1 and the printed port); the server is local unless an address is given.
    if (const char* rp = std::getenv("IW2_LAG_RELAY")) {
        const std::string want = only ? only : "wifiburst";
        for (const Profile& p : profiles)
            if (p.name == want) {
                net::NetAddress target;
                const bool remote = std::strchr(rp, ':') != nullptr && net::NetAddress::parse(rp, target, 28960);
                Relay relay(p, 12345u, uint16_t(remote ? target.port : std::atoi(rp)));
                if (remote) relay.server = target;
                std::printf("relay %s port %u\n", p.name.c_str(), unsigned(relay.addLink()));
                std::fflush(stdout);
                const int64_t end = nowMs() + int64_t(seconds * 1000);
                while (nowMs() < end) {
                    relay.pump(nowMs());
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                std::printf("relay %d datagrams, %d lost, %d blackouts\n", relay.sent, relay.lost, relay.blackouts);
                return 0;
            }
        return 1;
    }
    bool ok = true;
    for (const Profile& p : profiles)
        if (only ? p.name == only : p.name == "loopback" || p.name == "wan" || p.name == "wifiburst" || p.name == "radio" || p.name == "spike") {
            // A run that failed or could not judge the evenness after stalls of the machine is repeated (up to 3 runs;
            // the stretches after the stalls are already left out, but a check outside the evenness may still have met
            // one); a run without stalls counts as it is, and the last of three counts as it is.
            bool good = false, starved = false, unjudged = false;
            for (int attempt = 1; attempt <= 3; ++attempt) {
                starved = unjudged = false;
                good = runProfile(vfs, mainDir, serverExe, p, seconds, &starved, &unjudged);
                if ((good && !unjudged) || !starved) break;
                std::printf("%s: run %d %s after stalls of the machine; repeating\n", p.name.c_str(), attempt, good ? "was not judged" : "failed");
            }
            ok = good && ok;
        }
    std::printf(ok ? "mplag: OK\n" : "mplag: FAILED\n");
    return ok ? 0 : 1;
}
