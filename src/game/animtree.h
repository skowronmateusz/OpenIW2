// Animation trees (animtrees/<name>.atr) and per-entity blending state (docs/spec/animtree.md).
#pragma once

#include "assets/xanim.h"
#include "fs/vfs.h"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace iw2::game {

struct AnimNode {
    std::string name;          // lower case
    int parent = -1;
    std::vector<int> children;
    std::string sync;          // "loopsync", "nonloopsync" or empty
    bool complete = false;     // ": complete …"
    // Runtime sync flags (0x479260 / 0x479120): 1 loop synced, 2 nonloop synced (a blend node with the modifier and
    // every blend node below it), 4 the synced node that carries the modifier (the top of the synced subtree).
    int syncFlags = 0;
    // The leaf's xanim, resolved once by AnimState::nodeAnim (the library's result for a name never changes).
    mutable const assets::XAnim* xanim = nullptr;
    mutable const void* xanimLib = nullptr; // the AnimLibrary that resolved it
};

class AnimTree {
public:
    // Parses the .atr text. Node 0 is the implicit "root".
    AnimTree(std::string name, std::string_view text);

    const std::string& name() const { return name_; }
    const std::vector<AnimNode>& nodes() const { return nodes_; }
    int find(const std::string& name) const; // -1 if absent

private:
    void markSync(int n, int type);

    std::string name_;
    std::vector<AnimNode> nodes_;
    std::unordered_map<std::string, int> index_;
};

// Loads trees and animations from the game data, with caching.
class AnimLibrary {
public:
    explicit AnimLibrary(const fs::Vfs& vfs) : vfs_(vfs) {}
    const AnimTree* tree(const std::string& name);
    const assets::XAnim* anim(const std::string& name); // nullptr for blend nodes without an xanim file
    const assets::XAnim* animUncached(const std::string& name);

private:
    const fs::Vfs& vfs_;
    std::map<std::string, std::unique_ptr<AnimTree>> trees_;
    std::map<std::string, std::unique_ptr<assets::XAnim>> anims_;
    std::map<std::string, bool> missing_;
    std::unordered_map<std::string, const assets::XAnim*> memo_; // exact name (any case) -> result; anims_ nodes are stable
};

// One node's state (the exe's 0x28-byte entries at 0xa0a200: +0xc time, +0x10 old time, +0x14 / +0x16 cycle and
// old cycle, +0x18 blend time left, +0x1c goal weight, +0x20 weight, +0x24 rate, +0x4 notify name).
struct AnimNodeState {
    float weight = 0, goalWeight = 0, blendLeft = 0; // blendLeft: seconds left to reach goalWeight
    float time = 0;                                   // normalized 0..1
    float oldTime = 0;                                // the time at the start of this frame's time update
    int cycle = 0, oldCycle = 0;                      // loops completed (time wraps)
    float rate = 1;
    bool ended = false;
    std::string notify;                               // flagged: notify name for notetracks
    int noteSource = 0; // state +0 (0x4790c5): a flagged synced blend node's notetrack leaf (0x478e90), 0 for none
};

// Root motion of the weighted animations over the last time update (0x478550 → 0x477b80).
struct AnimDelta {
    float weight = 0;              // summed weight of the animations with delta tracks
    std::array<float, 3> trans{};  // translation, xy rotated into the frame of the new-time rotation (0x4758f0)
    std::array<float, 2> rot{};    // weighted relative yaw quaternion (z, w) from the old to the new time (0x475a0b..0x475a35); yaw: 0x423900
};

// Per-entity animation state on one tree.
class AnimState {
public:
    AnimState(const AnimTree& tree, AnimLibrary& lib);

    struct SetArgs {
        float weight = 1.0f;
        float blendTime = 0.2f;
        float rate = 1.0f;
        bool knob = false;    // zero the node's siblings
        int knobAllRoot = -1; // also knob every ancestor up to this node
        bool restart = false;
        std::string notify;   // flagged variants
    };
    // Applies one of the setanim* calls to node `n`.
    void set(int n, const SetArgs& a);
    void clear(int n, float blendTime);
    // 0x4789a0: clear (0x478940) every child of the node.
    void clearChildren(int n, float blendTime);
    // The looping flag of a leaf's animation (xanim +2). TODO(spec): a blend node's flag is bit 0 of its entry word +0x10 (read at 0x53b7d6;
    // the word is written by the blend node constructor 0x475090 from a 16-bit field of the builder's parse record, call at 0x4531b4;
    // where the .atr file sets it is not traced).
    bool looping(int n) const;
    void restart(int n);

    // Advances time; `onNote(notifyName, noteName)` is called for crossed notetracks and "end".
    void update(float dt, const std::function<void(const std::string&, const std::string&)>& onNote, bool notes = true);

    // 0x4796c0 / 0x478db0 / 0x478e10: the whole per-node state (the exe copies each 0x28-byte entry) is saved and put back.
    using Snapshot = std::vector<AnimNodeState>;
    Snapshot snapshot() const { return nodes_; }
    void restore(const Snapshot& s) { nodes_ = s; }

    // 0x478220 (a time update only, 0x476490: it steps from each node's old time, which the weight update 0x476960 sets; calling it
    // twice without updateWeights repeats the same step): with `toNotetrack` false an update of dt without notetrack callbacks (0x476490 with the callback flag 0); with
    // it true the fraction of dt up to the first notetrack (0x476c80) shortens the update to fraction * dt + 0.001 when that does
    // not exceed dt, notetracks reported, and the result is true when it stopped there.
    bool updateTruncated(float dt, bool toNotetrack, const std::function<void(const std::string&, const std::string&)>& onNote);
    // 0x476c80 for the whole tree: the fraction (0..1) of dt after which the first notetrack is crossed, 1 when there is none.
    float noteFraction(float dt);
    // 0x476960 (via 0x447ec0): the weight update alone.
    void updateWeights(float dt) {
        bool alive = false, playing = false;
        updateWeight(0, 0.0f, 0, dt, true, alive, playing);
    }

    float time(int n) const { return nodes_[size_t(n)].time; }
    float weight(int n) const { return nodes_[size_t(n)].weight; }
    // Debug (fire-rate monitor): how many times a node with a notify name was set whose animation (the leaf, or a synced blend
    // node's note source) has a "fire" notetrack, i.e. a shooting animation the animscripts wait on; not saved.
    int fireAnimStarts = 0;
    const AnimTree& tree() const { return tree_; }

    // Savegame: the per-node playback state (one entry per tree node).
    const std::vector<AnimNodeState>& nodeStates() const { return nodes_; }
    std::vector<AnimNodeState>& nodeStates() { return nodes_; }

    // Debug: active nodes with weight, goal, time, rate and notify name.
    std::string debugString() const;

    // Translation of the delta tracks between the old and new time of every weighted leaf (0x478550). With
    // `goalWeights` the goal weights pick and weigh the animations instead of the current ones (actor byte +0x220).
    AnimDelta delta(bool goalWeights) const;
    // Delta of a node at its current time (0x4785d0 → 0x477b80 with tree bytes +6 and +7 set): leaves sample their delta
    // tracks at the current time (0x475aa0), blend nodes combine their children by goal weight as delta() does; the
    // yaw quaternion (z, w), (0, 1) without rotation, and the translation.
    void nodeDelta(int n, float& qz, float& qw, std::array<float, 3>& trans) const;
    // 0x478020: the node has played through (its time reached 1, went back or completed a cycle since the last
    // update), or has no state.
    bool playedThrough(int n) const;

    // Blended local pose for a skeleton.
    assets::XPose pose(const assets::XModelParts& parts) const;
    // The pose with one more animation mixed in like a sibling of the whole tree: per bone (1 x tree + weight x overlay) /
    // (1 + weight); bones the overlay does not name keep the tree's pose (docs/spec/facial.md "OpenIW2 extra: MP talking faces").
    assets::XPose poseWithOverlay(const assets::XModelParts& parts, const assets::XAnim& overlay, float frame, float weight) const;

private:
    void setWeight(int n, float goal, float blendTime);
    void clearNode(int n, float blendTime);
    void knobSiblings(int n, float goal, float blendTime);
    using NoteFn = std::function<void(const std::string&, const std::string&)>;
    void updateWeight(int n, float inheritedTime, int inheritedCycle, float dt, bool parentActive, bool& alive, bool& playing);
    void resetSubtree(int n);
    float syncFreq(int n) const;
    void updateTime(int n, float dt, bool notes, const NoteFn& onNote);
    void syncTo(int n, const AnimNodeState& top, bool notes, const NoteFn& onNote);
    void advanceLeaf(int n, float to, int toCycle, bool notes, const NoteFn& onNote, const assets::XAnim* anim = nullptr);
public:
    // 0x478e90: the leaf itself, or under a blend node the source of the child with the largest goal weight (> 0, first on a
    // tie, children without a source skipped); 0 when there is none.
    int noteSourceOf(int n) const;
private:
    float probeStep_ = 0; // the step of the node being advanced (0x475de0 divides by it)
    void deltaNode(int n, float weight, bool first, bool nested, bool goalWeights, bool absolute, AnimDelta& out) const;
    void calc(int n, float weight, assets::AnimAccum& acc, bool top, const assets::XModelParts& parts) const;

    const AnimTree& tree_;
    AnimLibrary& lib_;
    std::vector<AnimNodeState> nodes_;
    const assets::XAnim* nodeAnim(int n) const;
    float* probe_ = nullptr; // noteFraction: receives the smallest fraction of a crossed notetrack
};

// The anim state an entity is drawn with (cgame 0x4afb70: every client frame the DObj anim time advances by the frame time, weights
// first, 0x476960 then 0x476490): the state before the last server frame advanced by `lerpFrac` of one 50 ms server frame
// (cg.time = server time - 50 + lerpFrac * 50). No notetrack is reported; those fired in the server frame.
inline AnimState clientAnimState(const AnimState& beforeServerFrame, float lerpFrac) {
    AnimState s(beforeServerFrame);
    s.update(lerpFrac * 0.05f, [](const std::string&, const std::string&) {});
    return s;
}

// The same for a body whose animation the server frame changed in its weights (a gunner on a turret: the pose function sets the
// mix of the turret animations at every server frame, and a change of the turret animation switches the whole mix at once):
// the weights go from the state before the server frame to the state after it by `lerpFrac`, so that the drawn body is where the
// next frame starts from (the weights that clientAnimState moves towards the goals of the frame before are not the weights the
// server frame ended with, and the body stepped by the difference when the next frame started). A node that starts in the frame
// (no weight before) plays from its start to the time it has after the frame.
inline AnimState clientAnimStateBetween(const AnimState& beforeServerFrame, const AnimState& afterServerFrame, float lerpFrac) {
    AnimState s = clientAnimState(beforeServerFrame, lerpFrac);
    auto& ns = s.nodeStates();
    const auto& b = beforeServerFrame.nodeStates();
    const auto& a = afterServerFrame.nodeStates();
    for (size_t k = 0; k < ns.size() && k < b.size() && k < a.size(); ++k) {
        ns[k].weight = b[k].weight + (a[k].weight - b[k].weight) * lerpFrac;
        if (b[k].weight == 0.0f && a[k].weight > 0.0f) ns[k].time = a[k].time * lerpFrac;
    }
    return s;
}

} // namespace iw2::game
