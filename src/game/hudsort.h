// The drawing order of script HUD elements (docs/spec/ui.md "Order of the elements"), implemented from the spec.
#pragma once

#include "script/value.h"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace iw2::game {

// An element's slot in the server's element table (hidden field `$slot`, given when it is made); an element without one
// keeps its place after those that have one.
inline int hudElemSlot(const script::Object& h) {
    const script::Value v = h.get("$slot");
    return v.isNumber() ? v.asInt() : INT32_MAX;
}

// Slot order: how the elements are listed in a player state (within each of the two multiplayer parts).
inline void hudElemsBySlot(std::vector<script::ObjectPtr>& elems) {
    std::stable_sort(elems.begin(), elems.end(), [](const auto& a, const auto& b) { return hudElemSlot(*a) < hudElemSlot(*b); });
}

// The original's C runtime sort, whose order of equal entries shows on screen: `compare` returns a negative, zero or
// positive value.
template <class T, class Compare>
void originalQsort(std::vector<T>& v, Compare compare) {
    if (v.size() < 2) return;
    std::vector<std::pair<int, int>> ranges{{0, int(v.size()) - 1}}; // first and last index
    auto at = [&](int i) -> T& { return v[size_t(i)]; };
    while (!ranges.empty()) {
        const auto [first, last] = ranges.back();
        ranges.pop_back();
        const int count = last - first + 1;
        if (count <= 8) { // by selection: the first of the greatest goes to the end
            for (int end = last; end > first; --end) {
                int greatest = first;
                for (int i = first + 1; i <= end; ++i)
                    if (compare(at(i), at(greatest)) > 0) greatest = i;
                std::swap(at(greatest), at(end));
            }
            continue;
        }
        int pivot = first + count / 2;
        auto inOrder = [&](int a, int b) {
            if (compare(at(a), at(b)) > 0) std::swap(at(a), at(b));
        };
        inOrder(first, pivot);
        inOrder(first, last);
        inOrder(pivot, last);
        int low = first, high = last;
        for (;;) {
            do ++low;
            while (low <= last && compare(at(low), at(pivot)) <= 0);
            do --high;
            while (high > pivot && compare(at(high), at(pivot)) > 0);
            if (low > high) break;
            std::swap(at(low), at(high));
            if (pivot == high) pivot = low;
        }
        while (high > first && compare(at(high), at(pivot)) == 0) --high; // the entries equal to the pivot are in place
        if (first < high) ranges.push_back({first, high});
        if (low < last) ranges.push_back({low, last});
    }
}

// Puts a client's element list (player state order: World::mpHudElemsLocal) into the order it is drawn in: by `sort`.
inline void sortHudElems(std::vector<script::ObjectPtr>& elems) {
    auto sortOf = [](const script::ObjectPtr& h) {
        const script::Value v = h->get("sort");
        return v.isNumber() ? v.asFloat() : 0.0f;
    };
    originalQsort(elems, [&](const script::ObjectPtr& a, const script::ObjectPtr& b) {
        const float d = sortOf(a) - sortOf(b);
        return d < 0.0f ? -1 : d > 0.0f ? 1 : 0;
    });
}

} // namespace iw2::game
