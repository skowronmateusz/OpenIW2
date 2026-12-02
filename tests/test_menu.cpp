// Tests for the .menu preprocessor and parser using synthetic files. Set IW2_MAIN to a game main directory to
// also load the shipped single-player menu lists.

#include <algorithm>
#include <unistd.h>
#include <string>
#include "ui/menu.h"

#include <filesystem>
#include <fstream>
#include <iostream>

namespace {

int failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

void write(const std::filesystem::path& p, const std::string& text) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p) << text;
}

} // namespace

int main() {
    const auto dir = std::filesystem::temp_directory_path() / ("iw2_test_menu_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    write(dir / "ui/defs.h", "#define SIZE 160\n#define COLOR .5 .25 1 1 // comment\n#define HORIZONTAL_ALIGN_LEFT 1\n");
    write(dir / "ui/list.txt", "{\n loadMenu { \"ui/a.menu\" }\n}\n");
    write(dir / "ui/a.menu", R"(#include "ui/defs.h"
#ifdef MISSING
#define SIZE 1
#endif
{
	assetGlobalDef { fadeClamp 1.0 }
	menuDef
	{
		name "Compass"
		fullScreen 0
		rect -20 -140 SIZE SIZE HORIZONTAL_ALIGN_LEFT 3
		onOpen
		{
			open bg; setdvar ui_x "1";
		}
		/* block
		   comment */
		itemDef
		{
			name "face"
			rect 0 0 SIZE SIZE
			forecolor COLOR
			background "gfx/hud/x.tga"
			ownerdraw 84
			visible 1
			decoration
			dvartest "sv_running"
			showDvar { "1" }
			action { play "mouse_click"; close main; }
		}
		itemDef
		{
			name "lst"
			type 6
			rect 24 150 319 200
			elementwidth 120
			elementheight 14
			elementtype 0
			feeder 16
			columns 2  2 65 22
			           162 40 21
			doubleclick { play "mouse_click"; open x; }
			maxchars 14
			maxPaintChars 9
		}
	}
}
)");
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(dir);
    iw2::ui::MenuLibrary lib(vfs);
    CHECK(lib.loadList("ui/list.txt"));
    for (const auto& e : lib.errors()) std::cerr << "menu error: " << e << "\n";
    CHECK(lib.errors().empty());
    const iw2::ui::Menu* m = lib.find("compass");
    CHECK(m != nullptr);
    if (m) {
        CHECK(m->rect.x == -20 && m->rect.y == -140 && m->rect.w == 160 && m->rect.h == 160);
        CHECK(m->rect.horzAlign == 1 && m->rect.vertAlign == 3);
        CHECK(m->onOpen.size() == 2);
        CHECK(m->onOpen.size() == 2 && m->onOpen[1] == (iw2::ui::Command{"setdvar", "ui_x", "1"}));
        CHECK(m->items.size() == 2);
        if (m->items.size() == 2) {
            const auto& l = *m->items[1];
            CHECK(l.type == 6 && l.feeder == 16 && l.elementWidth == 120 && l.elementHeight == 14 && l.elementType == 0);
            CHECK(l.columns.size() == 2 && l.columns[0].pos == 2 && l.columns[0].width == 65 && l.columns[0].maxChars == 22);
            CHECK(l.columns.size() == 2 && l.columns[1].pos == 162 && l.columns[1].width == 40 && l.columns[1].maxChars == 21);
            CHECK(l.doubleClick.size() == 2 && l.maxChars == 14 && l.maxPaintChars == 9);
        }
        if (!m->items.empty()) {
            const auto& it = *m->items[0];
            CHECK(it.name == "face");
            CHECK(it.foreColor[0] == 0.5f && it.foreColor[1] == 0.25f && it.foreColor[3] == 1.0f);
            CHECK(it.background == "gfx/hud/x.tga");
            CHECK(it.ownerDraw == 84 && it.visible && it.decoration);
            CHECK(it.dvarTest == "sv_running" && it.showDvar == std::vector<std::string>{"1"});
            CHECK(it.action.size() == 2 && it.action[1] == (iw2::ui::Command{"close", "main"}));
        }
    }
    std::filesystem::remove_all(dir);

    if (const char* main = std::getenv("IW2_MAIN")) {
        iw2::fs::Vfs game;
        game.mountDirectory(main);
        iw2::ui::MenuLibrary sp(game);
        CHECK(sp.loadList("ui/menus.txt"));
        CHECK(sp.loadList("ui/hud.txt"));
        CHECK(sp.loadList("ui/ingame.txt"));
        // ui/menus.txt names ui/rec_restart.menu, which the game files do not contain: a warning, not an error.
        for (const auto& e : sp.errors()) std::cerr << "menu error: " << e << "\n";
        CHECK(sp.errors().empty());
        CHECK(std::find(sp.warnings().begin(), sp.warnings().end(), "menu file not found: ui/rec_restart.menu") != sp.warnings().end());
        CHECK(sp.find("main") && sp.find("Compass") && sp.find("objectiveinfo") && sp.find("pregame"));
        std::cout << sp.menus().size() << " shipped menus\n";
        // ui_mp/joinserver.menu writes one listbox column per line: all 11 must be read (server list text columns).
        iw2::ui::MenuLibrary mp(game);
        CHECK(mp.loadList("ui_mp/menus.txt"));
        const iw2::ui::Menu* js = mp.find("joinserver");
        CHECK(js != nullptr);
        bool found = false;
        if (js)
            for (const auto& it : js->items)
                if (it->type == 6 && it->feeder == 2) {
                    found = true;
                    CHECK(it->columns.size() == 11);
                    CHECK(it->columns.size() == 11 && it->columns[2].pos == 41 && it->columns[2].maxChars == 22 && it->columns[10].pos == 566);
                }
        CHECK(found);
    }
    {
        // A menu list that names itself (directly, and through a second file) loads once and stops with a menu error
        // (docs/spec/ui.md "Menu list loops"); found by fuzzing (tests/fuzz/fuzz_menu.cpp), it never returned before.
        const auto loopDir = std::filesystem::temp_directory_path() / ("iw2_test_menuloop_" + std::to_string(::getpid()));
        std::filesystem::remove_all(loopDir);
        write(loopDir / "ui/self.txt", "{\n loadMenu { \"ui/self.txt\" }\n loadMenu { \"ui/b.menu\" }\n}\n");
        write(loopDir / "ui/b.menu", "{\n loadMenu { \"ui/self.txt\" }\n menuDef { name \"loopmenu\" }\n}\n");
        iw2::fs::Vfs loopVfs;
        loopVfs.mountDirectory(loopDir);
        iw2::ui::MenuLibrary loopLib(loopVfs);
        CHECK(loopLib.loadList("ui/self.txt"));
        CHECK(loopLib.find("loopmenu") != nullptr);
        CHECK(loopLib.errors().size() == 2);
        for (const auto& e : loopLib.errors()) CHECK(e.find("loadMenu loop") != std::string::npos);

        // Macros that multiply each other, and a file that includes itself twice, end with a menu error (the same section).
        std::string bomb = "#define A0 x x\n";
        for (int i = 1; i < 30; ++i) bomb += "#define A" + std::to_string(i) + " A" + std::to_string(i - 1) + " A" + std::to_string(i - 1) + "\n";
        bomb += "{ menuDef { name bomb } }\nA29\n";
        iw2::ui::MenuLibrary bombLib(loopVfs);
        bombLib.parseSource(bomb, "ui/bomb.menu");
        CHECK(bombLib.find("bomb") != nullptr);
        CHECK(bombLib.errors().size() == 1 && bombLib.errors()[0].find("tokens") != std::string::npos);
        write(loopDir / "ui/twice.h", "#include \"ui/twice.h\"\n#include \"ui/twice.h\"\n");
        iw2::fs::Vfs loopVfs2;
        loopVfs2.mountDirectory(loopDir);
        iw2::ui::MenuLibrary twiceLib(loopVfs2);
        twiceLib.parseSource("#include \"ui/twice.h\"\n{ menuDef { name twice } }\n", "ui/twice.menu");
        CHECK(twiceLib.find("twice") != nullptr);
        bool tooMany = false;
        for (const auto& e : twiceLib.errors()) tooMany = tooMany || e.find("too much #include text") != std::string::npos;
        CHECK(tooMany);  // 4096 includes, well before 2^16
        std::filesystem::remove_all(loopDir);
    }
    if (failures) std::cerr << failures << " failure(s)\n";
    return failures ? 1 : 0;
}
