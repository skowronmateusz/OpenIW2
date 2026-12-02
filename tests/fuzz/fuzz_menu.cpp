// Fuzz target: .menu parsing (docs/spec/ui.md): the preprocessor (#include through the VFS, #define, #ifdef), menuDef
// and itemDef blocks and their scripts, then opening every parsed menu and moving the focus. The input is the menu
// file; it is also on the VFS as ui/fuzz.menu and ui/menus.txt so an include of itself or a menu list is reachable.
#include "fs/vfs.h"
#include "fuzz.h"
#include "tempdir.h"
#include "ui/frontend.h"
#include "ui/menu.h"

#include <map>
#include <stdexcept>

using namespace iw2;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x20000) return 0;
    const std::string text(reinterpret_cast<const char*>(data), size);
    fuzz::writeTree(std::map<std::string, std::string>{{"ui/fuzz.menu", text}, {"ui/menus.txt", text}});
    fs::Vfs vfs;
    vfs.mountDirectory(fuzz::tempDir());
    ui::MenuLibrary lib(vfs);
    try {
        lib.parseSource(text, "ui/fuzz.menu");
        lib.loadList("ui/menus.txt");
    } catch (const std::exception&) {
        return 0;
    }
    std::map<std::string, std::string> cvars;
    ui::MenuEnv env;
    env.getCvar = [&](const std::string& n) { auto it = cvars.find(n); return it == cvars.end() ? std::string() : it->second; };
    env.setCvar = [&](const std::string& n, const std::string& v) { if (cvars.size() < 256) cvars[n] = v; };
    ui::MenuStack stack(lib, env);
    std::vector<std::string> names;
    for (const auto& m : lib.menus()) names.push_back(m->name);
    for (size_t i = 0; i < names.size() && i < 8; ++i) {
        stack.open(names[i]);
        for (int k = 0; k < 4; ++k) stack.key(ui::MenuStack::Key::Down);
        stack.key(ui::MenuStack::Key::Enter);
        stack.mouseMove(320, 240);
        stack.click(320, 240);
        stack.release();
    }
    stack.closeAll();
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    return {
        "#define W 100\n#define CHOICE(n, t) itemDef { name n text t rect 0 n W 20 type 1 visible 1 action { play \"x\"; } }\n"
        "{\n  menuDef {\n    name \"main\"\n    rect 0 0 640 480\n    fullscreen 1\n    focuscolor 1 1 1 1\n"
        "    onOpen { setdvar ui_x 1; show a }\n"
        "    itemDef { name \"a\" text \"@MENU_X\" rect 10 10 W 20 type ITEM_TYPE_BUTTON visible 1\n"
        "      onFocus { hide b; show a } action { open other; close main } }\n"
        "    itemDef { name \"b\" type ITEM_TYPE_EDITFIELD dvar \"ui_x\" rect 10 40 W 20 visible when(dvarint(ui_x) == 1) }\n"
        "    CHOICE(60, \"one\")\n  }\n"
        "  menuDef { name other rect 0 0 100 100 itemDef { type ITEM_TYPE_LISTBOX feeder 2 rect 0 0 50 50 visible 1 } }\n}\n",
        "{\n loadMenu { \"ui/fuzz.menu\" }\n}\n#include \"ui/fuzz.menu\"\n",
        "#ifdef X\n{ menuDef { name x } }\n#else\n{ assetGlobalDef { fadeClamp 1.0 fadeCycle 1 } }\n#endif\n",
    };
}
