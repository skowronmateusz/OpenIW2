// Menu definition files (ui/*.menu, ui/*.txt menu lists; docs/spec/menus.md).
// The files are read through a small C-style preprocessor (#include, #define, #ifdef) and parsed into menus
// and items. Properties keep their raw argument tokens; the common ones are also decoded into fields.
#pragma once

#include "fs/vfs.h"

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace iw2::ui {

using Color = std::array<float, 4>;

// One command of an event script, e.g. {"open", "main_text"}.
using Command = std::vector<std::string>;
using Script = std::vector<Command>;

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    int horzAlign = 0, vertAlign = 0; // HORIZONTAL_ALIGN_* / VERTICAL_ALIGN_* (ui/menudefinition.h)
};

// Properties shared by menus and items (the "window" part of a definition).
struct Window {
    std::string name;
    std::string group;
    Rect rect;
    float originX = 0, originY = 0;
    int style = 0;  // WINDOW_STYLE_*
    int border = 0; // WINDOW_BORDER_*
    float borderSize = 1;
    bool visible = false;
    bool decoration = false;
    int ownerDraw = 0;
    int ownerDrawFlag = 0; // menu keyword ownerdrawFlag: UI_SHOW_* condition
    bool textSaveGame = false; // "textsavegame": the item shows the selected savegame's detail text (UI state +0x41e)
    Color foreColor{1, 1, 1, 1}, backColor{0, 0, 0, 0}, borderColor{0, 0, 0, 0}, outlineColor{0, 0, 0, 0};
    std::string background;
    // Every property as written (lower-case key), for the ones without a decoded field.
    std::multimap<std::string, std::vector<std::string>> props;

    const std::vector<std::string>* prop(const std::string& key) const;
};

struct Item : Window {
    int type = 0; // ITEM_TYPE_*
    std::string text;
    float textScale = 0.55f;
    int textStyle = 0, textAlign = 0, textFont = 0;
    float textAlignX = 0, textAlignY = 0;
    bool autoWrapped = false; // "autowrapped" (0x4d1f90: item flags |= 0x800000): word-wrapped to the rect width (paint 0x4cc950)
    bool wrapped = false;     // "wrapped" (0x4d1f70: |= 0x400000): lines split only at CR (paint 0x4ccc70)
    std::string dvar;
    std::string dvarTest;
    std::vector<std::string> showDvar, hideDvar, enableDvar, disableDvar;
    std::vector<std::string> focusDvar; // dvarTest values that give the item the initial focus
    // SLIDER / DECIMALFIELD: `dvarfloat "name" def min max`.
    bool hasRange = false;
    float dvarDef = 0, dvarMin = 0, dvarMax = 1;
    // MULTI: `dvarFloatList { "label" value ... }` (labels are @LOCALIZE keys).
    std::vector<std::pair<std::string, float>> floatList;
    // MULTI: `dvarStrList { "label", "value", ... }` (the dvar holds the value string; exe 0x4ca370 compares with 0x43f6d0, no match = index 0).
    std::vector<std::pair<std::string, std::string>> strList;
    std::string enumList; // `dvarEnumList "dvar"` (the dvar's domain strings come from the engine: r_mode and r_displayRefresh are filled by the renderer; MenuEnv::enumValues supplies them. TODO(spec): the strings the renderer builds)
    Script action, mouseEnter, mouseExit, onFocus, leaveFocus, accept;
    // LISTBOX (type 6, exe listbox def at item+0x2ec): `elementwidth/elementheight/elementtype/feeder/columns/doubleclick`.
    float elementWidth = 0, elementHeight = 0;
    bool notSelectable = false; // `notselectable` (0x4d1eb0: listbox def +0x108 = 1): the keys scroll instead of moving the cursor
    int elementType = 0; // LISTBOX_TEXT 0, LISTBOX_IMAGE 1
    int feeder = 0;      // FEEDER_*
    struct Column { int pos = 0, width = 0, maxChars = 0; bool hidden = false; }; // hidden: not drawn (menuhide.h)
    std::vector<Column> columns; // `columns n  pos width maxChars ...`
    Script doubleClick;
    // EDITFIELD family (types 4, 9, 16, 17): `maxchars n`, `maxPaintChars n` (0 = unlimited / default).
    int maxChars = 0, maxPaintChars = 0;
    std::vector<std::pair<std::string, Script>> execKeys; // execKey "k" / execKeyInt n
};

struct Menu : Window {
    bool fullScreen = false;
    bool popup = false;            // `popup` (0x4d16d0: flags +0xe4 |= 0x1000000): stays modal, see docs/spec/ui.md "Menu focus and mouse routing"
    bool outOfBoundsClick = false; // `outOfBoundsClick` (0x4d16f0: +0xe4 |= 0x2000000)
    Color focusColor{1, 1, 1, 1};
    std::string soundLoop;
    float blurWorld = 0;
    // Item fade parameters (menu +0x230 fadeCycle ms, +0x234 fadeClamp, +0x238 fadeAmount, +0x23c fadeInAmount): Menu_Init (0x4d0e80)
    // copies the global asset values current when the menuDef is parsed (0x1111aec..0x1111af8, set by assetGlobalDef), the menuDef
    // keywords (0x4d1760..0x4d17c0) override them.
    int fadeCycle = 0;
    float fadeClamp = 0, fadeAmount = 0, fadeInAmount = 0;
    Script onOpen, onClose, onEsc;
    std::vector<std::pair<std::string, Script>> execKeys;
    std::vector<std::unique_ptr<Item>> items;
    std::string file;
};

class MenuLibrary {
public:
    explicit MenuLibrary(const fs::Vfs& vfs) : vfs_(vfs) {}

    // Loads a menu list (e.g. "ui/menus.txt": loadMenu { "ui/main.menu" } …) and every file it names.
    // Returns false when the list itself is missing.
    bool loadList(const std::string& path);
    // Loads one .menu file; menus with a name already loaded replace the old ones.
    bool loadFile(const std::string& path);

    Menu* find(const std::string& name);
    // Drops every loaded menu (the front end swaps its menu set); pointers into the old menus become invalid.
    void clear() { menus_.clear(); errors_.clear(); warnings_.clear(); hideTrace_.clear(); fade_ = {}; }
    const std::vector<std::unique_ptr<Menu>>& menus() const { return menus_; }
    const std::vector<std::string>& errors() const { return errors_; }
    const std::vector<std::string>& warnings() const { return warnings_; }
    // One line per item or menu the hide table removed (menuhide.h); for tests and diagnostics.
    const std::vector<std::string>& hideTrace() const { return hideTrace_; }

    // Parses menu source text (with #include resolved through the VFS); exposed for tests.
    void parseSource(const std::string& source, const std::string& file);

    // Global asset fade values (assetGlobalDef fadeClamp / fadeCycle / fadeAmount / fadeInAmount), kept across files in load order.
    struct FadeAssets { float clamp = 0; int cycle = 0; float amount = 0, inAmount = 0; };

private:
    const fs::Vfs& vfs_;
    FadeAssets fade_;
    std::vector<std::unique_ptr<Menu>> menus_;
    std::vector<std::string> errors_, warnings_, hideTrace_;
    std::vector<std::string> loading_;  // files being loaded, outermost first (loadMenu loops, loadFile)

public:
    // What the preprocessor may still produce in one outermost load (docs/spec/ui.md "Menu list loops").
    struct Budget {
        size_t tokens = 4 << 20;
        size_t includeBytes = 32 << 20;  // text read by #include
        int includes = 2048;             // #include directives run
        bool reported = false;
    };

private:
    Budget budget_;
    int parseDepth_ = 0;  // parseSource calls in progress
};

// Decodes an event script from raw tokens (commands separated by ';').
Script parseScript(const std::vector<std::string>& tokens);

} // namespace iw2::ui
