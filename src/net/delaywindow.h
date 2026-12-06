// The arrival delays of a stream of time-stamped messages over the last stretch of real time (docs/spec/net.md
// section 10, "Commands on a bursty path"): the command
// packets on the server. openiw2, no 1.3 counterpart.
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <utility>

namespace iw2::net {

class DelayWindow {
public:
    int windowMs = 1500;
    int spreadMs = 40; // a message this much later than the window's least delayed one is late
    int gapMs = 200;   // late messages this far apart are separate stretches
    // ... and so are late messages this far apart with a message that was not late between them (what a radio held
    // back while it was off its channel arrives at once and the last of it is not late; its next stay off the channel
    // is another stretch, however soon it follows; docs/spec/net.md section 10 "Client time: the even clock").
    int stretchGapMs = 50;
    int orderStretches = 3; // that many of those make a path that keeps delivering late (two of the gapMs kind do)

    void clear() { offsets_.clear(); }
    // offset = the message's own time - its receive time: only differences count, a lower value is a later message.
    void add(int64_t nowMs, int offset) {
        expire(nowMs);
        offsets_.emplace_back(nowMs, offset);
    }
    void expire(int64_t nowMs) {
        while (!offsets_.empty() && offsets_.front().first < nowMs - windowMs) offsets_.pop_front();
    }
    bool empty() const { return offsets_.empty(); }
    // The least and the most delayed message of the window.
    int best() const {
        int b = INT32_MIN;
        for (const auto& o : offsets_) b = std::max(b, o.second);
        return b;
    }
    int worst() const {
        int w = INT32_MAX;
        for (const auto& o : offsets_) w = std::min(w, o.second);
        return w;
    }
    // A path that keeps delivering late: the window holds two separate stretches of late messages gapMs apart, or
    // orderStretches of them told apart by order. A single late burst (or ordinary jitter below spreadMs) is not one.
    bool bursty() const {
        if (windowMs <= 0 || offsets_.empty()) return false;
        const int limit = best() - spreadMs;
        int apart = 0, inOrder = 0;
        int64_t lastLate = INT64_MIN / 2;
        bool inTimeSince = false;
        for (const auto& o : offsets_)
            if (o.second < limit) {
                if (o.first - lastLate >= gapMs) ++apart, ++inOrder;
                else if (inTimeSince && o.first - lastLate >= stretchGapMs) ++inOrder;
                lastLate = o.first;
                inTimeSince = false;
            } else {
                inTimeSince = true;
            }
        return apart >= 2 || inOrder >= orderStretches;
    }

    // The same against a moving reference, for a sender whose own clock is adjusted while it runs (a client's command
    // times follow its clock, which slides by tens of milliseconds over seconds): a message is compared with the
    // least delayed one of the referenceMs before it, so a slow slide of the offsets is not a delay.
    struct Stats {
        bool bursty = false; // two separate stretches of late messages
        int lateness = 0;    // the largest delay of a message against its reference
        int lateAfter = 0;   // the same of the late messages received after afterMs only
        int reference = 0;   // the least delayed offset of the last referenceMs before atMs
    };
    Stats stats(int64_t atMs, int referenceMs, int64_t afterMs = INT64_MIN) const {
        Stats st;
        if (offsets_.empty()) return st;
        std::deque<std::pair<int64_t, int>> lead; // candidates for the reference: offsets falling towards the back
        int apart = 0, inOrder = 0;
        int64_t lastLate = INT64_MIN / 2;
        bool inTimeSince = false;
        for (const auto& o : offsets_) {
            while (!lead.empty() && lead.front().first <= o.first - referenceMs) lead.pop_front();
            while (!lead.empty() && lead.back().second <= o.second) lead.pop_back();
            lead.push_back(o);
            const int late = lead.front().second - o.second;
            st.lateness = std::max(st.lateness, late);
            if (late > spreadMs) {
                if (o.first > afterMs) st.lateAfter = std::max(st.lateAfter, late);
                if (o.first - lastLate >= gapMs) ++apart, ++inOrder;
                else if (inTimeSince && o.first - lastLate >= stretchGapMs) ++inOrder;
                lastLate = o.first;
                inTimeSince = false;
            } else {
                inTimeSince = true;
            }
        }
        while (lead.size() > 1 && lead.front().first <= atMs - referenceMs) lead.pop_front();
        st.reference = lead.front().second;
        st.bursty = windowMs > 0 && (apart >= 2 || inOrder >= orderStretches);
        return st;
    }

private:
    std::deque<std::pair<int64_t, int>> offsets_; // (real time, offset)
};

} // namespace iw2::net
