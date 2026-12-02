// Menu engine details from the spec (docs/spec/mp-ui.md "Menu list loops"/value column): text-rect hit of type-0 items
// (SP 0x4d0170 / 0x4cc170), centred edit value placement (0x4cc170), text editing takes every key (MP 0x5345b0).

#include "ui/frontend.h"

#include <iostream>
#include <map>
#include <string>

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)
} // namespace

int main() {
    using namespace iw2;
    fs::Vfs vfs;
    ui::MenuLibrary lib(vfs);
    lib.parseSource("{\n"
                    "menuDef {\n  name \"m\"\n  fullscreen 0\n  rect 0 0 640 480\n  visible 1\n"
                    "  itemDef { name lbl\n type 0\n text \"HELLO\"\n rect 100 100 200 40\n textalign 0\n textalignx 0\n textaligny 20\n visible 1 }\n"
                    "  itemDef { name rlbl\n type 0\n text \"HELLO\"\n rect 300 200 100 40\n textalign 2\n textalignx 100\n textaligny 20\n visible 1 }\n"
                    "  itemDef { name box\n type 1\n text \"HELLO\"\n rect 100 300 200 40\n textalign 0\n visible 1 }\n"
                    "  itemDef { name ed\n type 4\n text \"NAME\"\n dvar \"nm\"\n rect 100 400 300 20\n textalign 1\n textalignx 100\n textaligny 10\n visible 1 }\n"
                    "}\n}\n",
                    "test.menu");
    std::map<std::string, std::string> cv;
    ui::MenuEnv env;
    env.getCvar = [&](const std::string& n) { return cv[n]; };
    env.setCvar = [&](const std::string& n, const std::string& v) { cv[n] = v; };
    // Text width: 10 per character; height 12.
    env.textWidth = [](const ui::Item& it) { return 10.0f * float(it.text.size()); };
    ui::MenuStack st(lib, env);
    CHECK(st.open("m"));
    const ui::Menu* m = st.top();
    CHECK(m != nullptr);
    // Without textHeight: full rect (type-0 item with text).
    CHECK(st.overActiveItem(*m, 250.0f, 110.0f));
    env.textHeight = [](const ui::Item&) { return 12.0f; };
    // Type 0 with text: left-aligned label "HELLO" is 50 wide, baseline y 100 + 20, top = 120 - 12 = 108.
    CHECK(st.overActiveItem(*m, 120.0f, 112.0f));   // inside the text rect
    CHECK(!st.overActiveItem(*m, 250.0f, 112.0f));  // inside the item rect but right of the text
    CHECK(!st.overActiveItem(*m, 120.0f, 102.0f));  // above the text rect
    // Right-aligned: x = 300 + 100 - 50 = 350 .. 400, y 208 .. 220.
    CHECK(st.overActiveItem(*m, 360.0f, 212.0f));
    CHECK(!st.overActiveItem(*m, 310.0f, 212.0f));
    // A type-1 item keeps its full rect.
    CHECK(st.overActiveItem(*m, 290.0f, 310.0f));

    // Centred edit item: label "NAME" (40) plus the value "abcdef" (60) are centred together: start = x - 100 / 2, value at
    // start + 40 + 8. x = 0 + 100 + 100 = 200.
    const ui::Item* ed = nullptr;
    for (const auto& it : m->items)
        if (it->name == "ed") ed = it.get();
    CHECK(ed != nullptr);
    cv["nm"] = "abcdef";
    CHECK(st.valueTextX(*m, *ed) == 200.0f - 50.0f + 40.0f + 8.0f);
    cv["nm"] = "";
    CHECK(st.valueTextX(*m, *ed) == 200.0f - 20.0f + 40.0f + 8.0f);

    // Editing takes every key although the menu is not fullscreen.
    CHECK(!st.takesAllKeys());
    CHECK(st.click(150.0f, 405.0f));
    CHECK(st.editItem() == ed);
    CHECK(st.takesAllKeys());
    st.key(ui::MenuStack::Key::Escape);
    CHECK(!st.takesAllKeys());
    if (failures) std::cerr << failures << " failures\n";
    return failures ? 1 : 0;
}
