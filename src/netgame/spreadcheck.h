// The server's check of a network client's shots against its own view commands (docs/spec/net.md section 13 "Spread
// check"): the spread point of a shot comes from a seed the client can work out before it fires, so a modified client
// could turn its view against the coming point, or pick a command time whose point lies near the middle. Both leave a
// trace in what the server already has: the points of the client's shots and the views its commands carried. The check
// only counts; it changes nothing a client gets and takes no time on the shot's way.
#pragma once

#include <array>
#include <cstdint>

namespace iw2::netgame {

// The first point of a spread sequence on the unit disc, as the bullet code draws it (World::fireWeaponShot): x along
// the gun's right, y along its up; `radius` is its distance from the middle, 0 to 1, taken from the middle of the
// sequence's step (so its mean over all seeds is one half).
struct SpreadPoint {
    float x = 0, y = 0, radius = 0;
};
SpreadPoint spreadDiscPoint(int64_t seed);

// What the point turns the bullet by against the view it is fired along, degrees: {pitch, yaw across the view}. A point
// to the right lowers the yaw, a point above the middle lowers the pitch.
std::array<float, 2> spreadTurn(const SpreadPoint& p, float spreadDeg);

class SpreadCheck {
public:
    // The four tests. Radius: how the points' distances from the middle are spread, against the even spread from 0
    // to 1 they have by chance. The other three are sums that compare the direction of the point with a turn of the
    // view before the shot: Step the turn of the last command before it, Lead the turn of the last kLeadMs, Burst the
    // turn since the shot before (not more than kBurstMs back).
    enum Test { Radius, Step, Lead, Burst, kTests };
    static const char* name(int test);

    static constexpr int kWindow = 128;        // the newest shots a test is also kept for
    static constexpr int kMinShots = 16;       // no verdict on fewer
    static constexpr float kFlagZ = 7.0f;      // a sum this many of its standard deviations out is flagged (the radius
                                               // test: a gap of its two spreads as unlikely as that)
    static constexpr int kRadiusSteps = 32;    // the radius test compares the two spreads at this many steps
    static constexpr float kMinSpreadDeg = 0.1f;  // a shot with less spread has nothing to gain: not counted
    static constexpr float kMinTurnDeg = 0.02f;   // a turn smaller than this has no direction
    static constexpr int kLeadMs = 100, kBurstMs = 300;

    // The view a command left (the view the next command's shot is fired along), with the command's time.
    void view(int commandTime, float pitch, float yaw);
    // A shot of the command with that time, fired along the last view() with that seed and spread angle. Returns the
    // test that flagged the client with this shot (its sums start again), -1 for none.
    int shot(int commandTime, int64_t seed, float spreadDeg);

    struct Stat {
        int n = 0, nAll = 0;      // shots counted: in the window, since the last flag
        // The sum over its standard deviation: of the window, of all. The radius test: twice the root of the count
        // times the largest gap between the part of the points within a distance and that distance (never negative),
        // which chance takes past z about as rarely as it takes a sum.
        float z = 0, zAll = 0;
    };
    Stat stat(int test) const;
    int shots() const { return shots_; }   // shots counted (with a spread worth checking)
    int flags() const { return flags_; }
    // The values the last flag was raised on.
    Stat flagged() const { return flagged_; }

private:
    struct Tally {
        std::array<float, kWindow> x{}, var{};
        int count = 0;            // values in the ring (up to kWindow), next slot = total % kWindow
        int total = 0;
        double sum = 0, varSum = 0;
        void add(float value, float variance);
        Stat stat() const;
        void clear() { *this = Tally{}; }
    };
    struct Radii {
        std::array<uint8_t, kWindow> step{};
        std::array<int, kRadiusSteps> window{}, all{};
        int count = 0, total = 0;
        void add(float radius);
        Stat stat() const;
        void clear() { *this = Radii{}; }
    };
    struct View {
        int time = 0;
        float pitch = 0, yaw = 0;
    };
    static std::array<float, 2> turn(const View& to, const View& from);
    static constexpr int kTrail = 96, kTrailStepMs = 5;
    std::array<Tally, kTests> tallies_{};  // the three turn sums (the radius has its own)
    Radii radii_{};
    View last_{}, prev_{};
    int views_ = 0;                       // views since the history last started (0, 1, 2 = both of the above hold)
    std::array<View, kTrail> trail_{};    // older views, one every kTrailStepMs at most
    int trailCount_ = 0, trailNext_ = 0;
    View shotView_{};
    int shotTime_ = 0;
    bool haveShot_ = false;
    int shots_ = 0, flags_ = 0;
    Stat flagged_{};
};

} // namespace iw2::netgame
