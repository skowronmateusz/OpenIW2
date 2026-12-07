// Implemented from the spec (docs/spec/net.md section 13 "Spread check").
#include "netgame/spreadcheck.h"

#include <algorithm>
#include <cmath>

namespace iw2::netgame {

SpreadPoint spreadDiscPoint(int64_t seed) {
    // The shot's own sequence (section 13 "Shot direction and spread"): the angle around the disc first, then the radius.
    uint32_t s = uint32_t(seed);
    const auto next = [&] {
        s = s * 0x343fd + 0x269ec3;
        return int(s >> 0x11 & 0x7fff);
    };
    const float angle = float(next()) * 0.010986328125f * 0.01745329238474369f;
    const int step = next();
    const float radius = float(step) * 3.0517578125e-05f;
    return {std::cos(angle) * radius, std::sin(angle) * radius, (float(step) + 0.5f) * 3.0517578125e-05f};
}

std::array<float, 2> spreadTurn(const SpreadPoint& p, float spreadDeg) {
    const float t = std::tan(spreadDeg * 0.01745329238474369f);
    const float deg = 180.0f / float(M_PI);
    return {-std::atan(p.y * t) * deg, -std::atan(p.x * t) * deg};
}

const char* SpreadCheck::name(int test) {
    switch (test) {
    case Radius: return "radius";
    case Step: return "step";
    case Lead: return "lead";
    case Burst: return "burst";
    default: return "none";
    }
}

void SpreadCheck::Tally::add(float value, float variance) {
    const size_t at = size_t(total % kWindow);
    x[at] = value;
    var[at] = variance;
    ++total;
    count = total < kWindow ? total : kWindow;
    sum += double(value);
    varSum += double(variance);
}

SpreadCheck::Stat SpreadCheck::Tally::stat() const {
    Stat s;
    s.n = count;
    s.nAll = total;
    double ws = 0, wv = 0;
    for (int i = 0; i < count; ++i) {
        ws += double(x[size_t(i)]);
        wv += double(var[size_t(i)]);
    }
    s.z = wv > 0 ? float(ws / std::sqrt(wv)) : 0.0f;
    s.zAll = varSum > 0 ? float(sum / std::sqrt(varSum)) : 0.0f;
    return s;
}

void SpreadCheck::Radii::add(float radius) {
    const int at = total % kWindow;
    if (total >= kWindow) --window[step[size_t(at)]];
    const int s = std::clamp(int(radius * float(kRadiusSteps)), 0, kRadiusSteps - 1);
    step[size_t(at)] = uint8_t(s);
    ++window[size_t(s)];
    ++all[size_t(s)];
    ++total;
    count = total < kWindow ? total : kWindow;
}

SpreadCheck::Stat SpreadCheck::Radii::stat() const {
    // The largest gap, at the steps' edges, between the part of the points within a distance and the distance itself.
    const auto gap = [](const std::array<int, kRadiusSteps>& counts, int n) {
        if (n <= 0) return 0.0f;
        float widest = 0;
        int within = 0;
        for (int i = 0; i + 1 < kRadiusSteps; ++i) {
            within += counts[size_t(i)];
            widest = std::max(widest, std::fabs(float(within) / float(n) - float(i + 1) / float(kRadiusSteps)));
        }
        return 2.0f * std::sqrt(float(n)) * widest;
    };
    Stat s;
    s.n = count;
    s.nAll = total;
    s.z = gap(window, count);
    s.zAll = gap(all, total);
    return s;
}

std::array<float, 2> SpreadCheck::turn(const View& to, const View& from) {
    float yaw = std::fmod(to.yaw - from.yaw, 360.0f);
    if (yaw > 180.0f) yaw -= 360.0f;
    if (yaw < -180.0f) yaw += 360.0f;
    return {to.pitch - from.pitch, yaw * std::cos(to.pitch * float(M_PI) / 180.0f)};
}

void SpreadCheck::view(int commandTime, float pitch, float yaw) {
    // Command times that start again (a new map's clock, a restart): the history starts again with them.
    if (views_ > 0 && commandTime <= last_.time) {
        views_ = 0;
        trailCount_ = trailNext_ = 0;
        haveShot_ = false;
    }
    if (views_ > 0) {
        prev_ = last_;
        if (trailCount_ == 0 || last_.time - trail_[size_t((trailNext_ + kTrail - 1) % kTrail)].time >= kTrailStepMs) {
            trail_[size_t(trailNext_)] = last_;
            trailNext_ = (trailNext_ + 1) % kTrail;
            if (trailCount_ < kTrail) ++trailCount_;
        }
    }
    last_ = {commandTime, pitch, yaw};
    if (views_ < 2) ++views_;
}

int SpreadCheck::shot(int commandTime, int64_t seed, float spreadDeg) {
    if (views_ == 0 || spreadDeg < kMinSpreadDeg) return -1;
    ++shots_;
    const SpreadPoint p = spreadDiscPoint(seed);
    radii_.add(p.radius);
    const std::array<float, 2> o = spreadTurn(p, spreadDeg);
    const float ol = std::sqrt(o[0] * o[0] + o[1] * o[1]);
    // The cosine of the angle between the point's turn and the opposite of the view's turn: 1 when the view went
    // exactly against the point. A view that turned further than the point could account for says less: its cosine
    // counts by the part of the turn the point's size is.
    const auto against = [&](int test, const View& from) {
        const std::array<float, 2> v = turn(last_, from);
        const float vl = std::sqrt(v[0] * v[0] + v[1] * v[1]);
        if (vl < kMinTurnDeg) return;
        const float weight = std::min(1.0f, ol / vl);
        tallies_[size_t(test)].add(-(v[0] * o[0] + v[1] * o[1]) / (vl * ol) * weight, 0.5f * weight * weight);
    };
    if (ol > 0) {
        if (views_ >= 2) against(Step, prev_);
        // The newest kept view at least kLeadMs before the one the shot is fired along.
        for (int i = 1; i <= trailCount_; ++i) {
            const View& t = trail_[size_t((trailNext_ + kTrail - i) % kTrail)];
            if (last_.time - t.time < kLeadMs) continue;
            if (last_.time - t.time <= 4 * kLeadMs) against(Lead, t);
            break;
        }
        if (haveShot_ && commandTime > shotTime_ && commandTime - shotTime_ <= kBurstMs) against(Burst, shotView_);
    }
    shotView_ = last_;
    shotTime_ = commandTime;
    haveShot_ = true;
    // A view that turns with the point is no gain: only the turn against it counts (the radius test has no sign).
    for (int t = 0; t < kTests; ++t) {
        const Stat s = stat(t);
        if ((s.n >= kMinShots && s.z >= kFlagZ) || (s.nAll >= kMinShots && s.zAll >= kFlagZ)) {
            flagged_ = s;
            ++flags_;
            if (t == Radius) radii_.clear();
            else tallies_[size_t(t)].clear();
            return t;
        }
    }
    return -1;
}

SpreadCheck::Stat SpreadCheck::stat(int test) const {
    if (test == Radius) return radii_.stat();
    return test > Radius && test < kTests ? tallies_[size_t(test)].stat() : Stat{};
}

} // namespace iw2::netgame
