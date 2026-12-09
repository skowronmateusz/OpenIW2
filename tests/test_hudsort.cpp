// The drawing order of script HUD elements (docs/spec/ui.md "Order of the elements"): elements of equal `sort` come out as
// the original's qsort leaves them, from a list in player state order (element slots; in multiplayer the archived part
// first). The expected orders of the mixed cases were measured with the original's sort routine.
#include "fs/vfs.h"
#include "game/hudsort.h"
#include "game/mphud.h"
#include "game/world.h"

#include <cstdlib>
#include <iostream>
#include <span>
#include <string>
#include <vector>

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
using game::World;
using script::Value;

// The indices in drawing order of a list whose elements have the given `sort` values.
std::vector<int> order(const std::vector<int>& sorts) {
    std::vector<script::ObjectPtr> elems;
    for (size_t i = 0; i < sorts.size(); ++i) {
        auto h = std::make_shared<script::Object>();
        h->set("x", Value(float(i)));
        h->set("sort", Value(float(sorts[i])));
        elems.push_back(std::move(h));
    }
    game::sortHudElems(elems);
    std::vector<int> out;
    for (const auto& h : elems) out.push_back(int(h->get("x").asFloat()));
    return out;
}

void algorithm() {
    CHECK(order({}) == std::vector<int>{});
    CHECK(order({0}) == (std::vector<int>{0}));
    CHECK(order({2, 1, 3}) == (std::vector<int>{1, 0, 2}));
    // Up to 8 equal elements: the second to the last, then the first. 9 and more equal ones are left as they are.
    CHECK(order({0, 0}) == (std::vector<int>{1, 0}));
    CHECK(order({0, 0, 0, 0, 0, 0, 0, 0}) == (std::vector<int>{1, 2, 3, 4, 5, 6, 7, 0}));
    CHECK(order({0, 0, 0, 0, 0, 0, 0, 0, 0}) == (std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7, 8}));
    const std::vector<std::pair<std::vector<int>, std::vector<int>>> measured = {
        {{0, 1, 2, 2, 0}, {4, 0, 1, 3, 2}},
        {{0, 1, 0, 0, 1, 1, 0, 1, 1, 2}, {6, 2, 3, 0, 5, 4, 1, 7, 8, 9}},
        {{0, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 0, 1, 1, 1, 0}, {0, 1, 2, 11, 9, 5, 6, 15, 4, 10, 3, 12, 13, 14, 8, 7}},
        {{3, 4, 1, 3, 2, 0, 2, 2, 2, 3, 1, 4, 0, 2, 1, 4, 1, 2, 4, 3, 2, 4, 0, 4, 4, 3, 3, 1, 1, 2, 4, 0, 3, 3, 1, 2},
         {5, 31, 12, 22, 2, 34, 16, 27, 14, 28, 10, 35, 4, 13, 8, 6, 7, 17, 20, 29, 32, 9, 0, 19, 3, 25, 26, 33, 23, 30, 21, 15, 11, 1, 18, 24}},
    };
    for (const auto& [sorts, expected] : measured) CHECK(order(sorts) == expected);
}

script::ObjectPtr newElem(World& w, const char* name, int owner = -1) {
    script::Thread t;
    std::vector<Value> args;
    if (owner >= 0) args.push_back(Value(w.mpClientEntity(owner)->obj));
    script::CallContext cc{w.vm(), t, Value(), std::span<Value>(args)};
    return w.vm().builtin(name)(cc).asObject();
}
void destroy(World& w, const script::ObjectPtr& h) {
    script::Thread t;
    std::vector<Value> none;
    script::CallContext cc{w.vm(), t, Value(h), std::span<Value>(none)};
    w.vm().builtin("destroy")(cc);
}
// The tags (x) of the local client's list that are above 1000: the elements this test made.
std::vector<int> mine(const World& w) {
    std::vector<int> out;
    for (const auto& h : w.mpHudElemsLocal())
        if (const Value x = h->get("x"); x.isNumber() && x.asFloat() > 1000.0f) out.push_back(int(x.asFloat()));
    return out;
}

void listOrder(fs::Vfs& vfs) {
    World w(vfs, "mp_toujane", true);
    w.mpStart("dm");
    const int me = w.mpConnect("a");
    auto make = [&](float tag, bool archived) {
        const auto h = newElem(w, "newclienthudelem", me);
        h->set("x", Value(tag));
        if (!archived) h->set("archived", Value(int32_t(0)));
        return h;
    };
    make(1001, false);
    const auto b = make(1002, true);
    make(1003, true);
    // The archived part comes first.
    CHECK(mine(w) == (std::vector<int>{1002, 1003, 1001}));
    // A new element takes the lowest free slot, so it comes where the destroyed one was.
    destroy(w, b);
    make(1004, true);
    CHECK(mine(w) == (std::vector<int>{1004, 1003, 1001}));
    // At most 31 elements of each part.
    for (int i = 0; i < 40; ++i) make(float(2000 + i), true);
    int archived = 0;
    for (const auto& h : w.mpHudElemsLocal()) archived += game::mpHudElemArchived(*h) ? 1 : 0;
    CHECK(archived == 31);
}

// The tags of a list's elements that this test made.
std::vector<int> tags(const std::vector<script::ObjectPtr>& elems) {
    std::vector<int> out;
    for (const auto& h : elems)
        if (const Value x = h->get("x"); x.isNumber() && x.asFloat() > 1000.0f) out.push_back(int(x.asFloat()));
    return out;
}

// Single player: one list in slot order, and the order it is drawn in (World::hudElemsDrawOrder, what the front end draws).
void singlePlayer(fs::Vfs& vfs) {
    World w(vfs, "moscow");
    auto make = [&](float tag, float sort) {
        const auto h = newElem(w, "newhudelem");
        h->set("x", Value(tag));
        h->set("sort", Value(sort));
        return h;
    };
    const auto a = make(1001, 0), b = make(1002, 0), c = make(1003, 0);
    destroy(w, a);
    const auto d = make(1004, 0); // takes the first one's slot
    CHECK(tags(w.mpHudElemsLocal()) == (std::vector<int>{1004, 1002, 1003}));
    CHECK(tags(w.hudElemsDrawOrder()) == (std::vector<int>{1002, 1003, 1004}));
    make(1005, -1);
    CHECK(tags(w.hudElemsDrawOrder()).front() == 1005);
    // Elements of a save made before they had a slot: slots are handed out in creation order when the next one is made.
    for (const auto& h : w.hudElems()) h->fields.erase("$slot");
    CHECK(tags(w.mpHudElemsLocal()) == (std::vector<int>{1002, 1003, 1004, 1005}));
    make(1006, 0);
    CHECK(tags(w.mpHudElemsLocal()) == (std::vector<int>{1002, 1003, 1004, 1005, 1006}));
}

// Multiplayer: the draw order is of the whole list, the archived part first, then the other.
void drawOrder(fs::Vfs& vfs) {
    World w(vfs, "mp_toujane", true);
    w.mpStart("dm");
    const int me = w.mpConnect("a");
    const auto plain = newElem(w, "newclienthudelem", me), kept = newElem(w, "newclienthudelem", me);
    plain->set("x", Value(1001.0f));
    plain->set("archived", Value(int32_t(0)));
    kept->set("x", Value(1002.0f));
    for (const auto& h : {plain, kept}) h->set("sort", Value(1000.0f)); // above every element of the gametype
    CHECK(tags(w.hudElemsDrawOrder()) == (std::vector<int>{1001, 1002})); // two equal ones come out reversed
}

} // namespace

int main() {
    algorithm();
    if (const char* main = std::getenv("IW2_MAIN")) {
        fs::Vfs vfs;
        vfs.mountDirectory(main);
        singlePlayer(vfs);
        listOrder(vfs);
        drawOrder(vfs);
    } else {
        std::cerr << "IW2_MAIN not set\n";
        ++failures;
    }
    if (failures) std::cerr << failures << " check(s) failed\n";
    else std::cout << "hudsort: ok\n";
    return failures ? 1 : 0;
}
