// The 1.3 game's name tables raise an error when a table is full (docs/spec/net.md section 11, "Configstrings of
// the 1.3 gamestate"): openiw2 reports it once per name and gives index -1.
#include <iostream>
#include <string>
#include <vector>

#include "netgame/worldgame.h"

using namespace iw2;

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)
}  // namespace

int main() {
    netgame::ConfigstringRange r(846, 2);
    std::vector<std::string> errors;
    r.onError = [&](const std::string& t) { errors.push_back(t); };
    CHECK(r.index("a") == 0 && r.index("b") == 1);
    CHECK(r.index("a") == 0 && errors.empty());           // a known name still resolves when full
    CHECK(r.index("c") == -1);
    CHECK(errors.size() == 1 && errors[0] == "G_FindConfigstringIndex: overflow (846): 'c'");
    CHECK(r.index("c") == -1 && errors.size() == 1);      // reported once per name
    CHECK(r.index("d") == -1 && errors.size() == 2);
    CHECK(r.names().size() == 2);
    r.clear();                                            // a new level starts empty and reports again
    CHECK(r.index("x") == 0 && r.index("y") == 1 && r.index("c") == -1 && errors.size() == 3);
    return failures ? 1 : 0;
}
