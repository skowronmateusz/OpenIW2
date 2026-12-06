// A client's commands on a bursty path (docs/spec/net.md section 10, "Commands on a bursty path"; openiw2, no 1.3
// counterpart): while the command packets keep arriving in late stretches, the accepted commands wait in a queue and
// the server runs them on an even schedule before each game frame, held back by the size of the late stretches. A
// command that carries an action never waits ("Actions are not held" in the same section).
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <vector>

#include "net/delaywindow.h"
#include "net/delta.h"

namespace iw2::net {

class CommandPlayout {
public:
    DelayWindow window;
    int referenceMs = 500;     // a packet is late against the least delayed one of this long before it
    int maxHoldMs = 100;       // the hold never exceeds this (the others see the player's movement that much later)
    int riseDivisor = 2;       // the hold rises by at most 1 / riseDivisor of the real time that passes
    int fallDivisor = 10;      // and falls by at most 1 / fallDivisor of it
    size_t maxQueue = 64;      // more waiting commands than this run at the next frame whatever their time (a 1.3 client keeps 128)
    // Actions are not held: a command that carries one runs on arrival, behind the waiting commands, and nothing waits
    // for actionTailMs after the last such command. Negative: such a command waits like any other (the rule before).
    static constexpr int kActionTailMs = 300;
    int actionTailMs = kActionTailMs;

    // The buttons of an action: attack 0x1, melee 0x4, use 0x8, use / reload 0x20 and the two grenade buttons 0x10000
    // and 0x20000 (docs/spec/net.md section 6; read by the server's weapon step and its use test).
    static constexpr int32_t kActionButtons = 0x1 | 0x4 | 0x8 | 0x20 | 0x10000 | 0x20000;
    // A command with one of those buttons down, the first one after it (a held grenade leaves the hand on the
    // release) and one that asks for another weapon than the command before it.
    static bool isAction(const UserCmd& cmd, const UserCmd& prev) {
        return ((cmd.buttons | prev.buttons) & kActionButtons) != 0 || cmd.weapon != prev.weapon;
    }

    void clear() { *this = CommandPlayout{}; }

    // A command packet arrived at nowMs; newestTime is the time of its newest command.
    void packet(int64_t nowMs, int newestTime) {
        if (baseMs_ < 0) baseMs_ = nowMs;
        // A client's command time is any 32-bit value: the offset is kept within +-2^28 ms (about three days), so the
        // window's differences of offsets never overflow; real offsets are a few seconds at most.
        constexpr int64_t kLimit = int64_t(1) << 28;
        window.add(nowMs, static_cast<int>(std::clamp<int64_t>(int64_t(newestTime) - rel(nowMs), -kLimit, kLimit)));
    }
    // A command accepted from a packet that arrived at nowMs. true: it waits for its turn (due). false: it runs now,
    // after the commands put into `first` (the waiting ones, in order, when cmd carries an action; none otherwise).
    // Nothing of the playout is touched after the call, so the caller may run them whatever they do to the client.
    bool accept(const UserCmd& cmd, int64_t nowMs, std::vector<UserCmd>& first) {
        first.clear();
        const bool action = actionTailMs >= 0 && isAction(cmd, last_);
        last_ = cmd;
        if (action) {
            first.assign(queue_.begin(), queue_.end());
            queue_.clear();
            // The hold starts again from nothing (left where it was, the first command after the tail would wait
            // that long at once and the player would stand for the others) and comes back only for packets that
            // arrive late from now on (on a path that has become even it would rise by what the window remembers,
            // only to be thrown away by the next action as a step of the player).
            hold_ = 0, restUp_ = restDown_ = 0;
            actionMs_ = nowMs;
            offUntilMs_ = nowMs + actionTailMs;
            return false;
        }
        if (hold_ > 0 || !queue_.empty() || (bursty_ && nowMs >= offUntilMs_)) {
            queue_.push_back(cmd);
            return true;
        }
        return false;
    }
    // The commands wait (push) instead of running on arrival: the path is bursty (as of the last frame), or the hold
    // of a path that was has not run down yet. (Without the actions: accept is the whole rule.)
    bool holding() const { return hold_ > 0 || !queue_.empty() || bursty_; }
    void push(const UserCmd& cmd) { queue_.push_back(cmd); }

    // Before the game frame at frameMs (real time): moves the hold and returns the commands to run now, in the order
    // they were accepted.
    std::vector<UserCmd> due(int64_t frameMs) {
        std::vector<UserCmd> out;
        const int dt = lastFrameMs_ < 0 ? 0 : static_cast<int>(std::clamp<int64_t>(frameMs - lastFrameMs_, 0, 200));
        lastFrameMs_ = frameMs;
        window.expire(frameMs);
        if (window.empty()) {  // no command packet for the whole window: nothing to schedule against
            hold_ = 0, restUp_ = restDown_ = 0;
            bursty_ = false;
            return flush();
        }
        const DelayWindow::Stats st = window.stats(frameMs, referenceMs, actionMs_);
        bursty_ = st.bursty;
        const int best = st.reference;
        // Nothing is held in the tail of an action, and after it the hold is as large as the packets that came late
        // since (a bursty window holds late packets, so without an action the two figures are one).
        const int target = bursty_ && frameMs >= offUntilMs_ ? std::min(actionMs_ == INT64_MIN ? st.lateness : st.lateAfter, maxHoldMs) : 0;
        if (target > hold_) {
            restUp_ += dt;
            hold_ = std::min(target, hold_ + restUp_ / riseDivisor);
            restUp_ %= riseDivisor;
        } else if (target < hold_) {
            restDown_ += dt;
            hold_ = std::max(target, hold_ - restDown_ / fallDivisor);
            restDown_ %= fallDivisor;
        }
        // A command of time c on the least delayed path arrives at c - best; it is due hold_ later.
        const int64_t limit = static_cast<int64_t>(rel(frameMs)) + best - hold_;
        while (!queue_.empty() && (queue_.front().serverTime <= limit || queue_.size() > maxQueue)) {
            out.push_back(queue_.front());
            queue_.pop_front();
        }
        return out;
    }
    // Every waiting command (a jump of the server's time).
    std::vector<UserCmd> flush() {
        std::vector<UserCmd> out(queue_.begin(), queue_.end());
        queue_.clear();
        return out;
    }
    void reset() {
        hold_ = 0, restUp_ = restDown_ = 0;
        bursty_ = false;
        actionMs_ = offUntilMs_ = INT64_MIN;
        window.clear();
    }

    int holdMs() const { return hold_; }
    size_t waiting() const { return queue_.size(); }

private:
    int rel(int64_t ms) const { return static_cast<int>(ms - baseMs_); }
    std::deque<UserCmd> queue_;
    int64_t baseMs_ = -1;       // real time of the first packet: the window's offsets stay small
    int64_t lastFrameMs_ = -1;
    int hold_ = 0;
    bool bursty_ = false;       // the window at the last frame
    int restUp_ = 0, restDown_ = 0;  // real ms not yet turned into a change of the hold
    UserCmd last_;                      // the last command accepted (the buttons and the weapon an action is told by)
    int64_t actionMs_ = INT64_MIN;      // the arrival of the last command with an action
    int64_t offUntilMs_ = INT64_MIN;    // the end of its tail
};

} // namespace iw2::net
