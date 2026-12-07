#include "ui/menurun.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace iw2::ui {

namespace {

std::string lowerStr(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Console command text run by "execnow". "toggle <bool cvar>" is 0x433b80 -> 0x433a10: a bool flips, an int cvar
// without a range (min <= 0, max >= 1) goes 0 -> 1 and anything else -> 0. Every other text goes to env.exec (the console).
void execConsole(const std::string& text, MenuEnv& env) {
    std::istringstream in(text);
    std::string cmd, arg;
    in >> cmd >> arg;
    if (lowerStr(cmd) == "toggle" && !arg.empty()) {
        const std::string v = env.getCvar(arg);
        env.setCvar(arg, v.empty() || std::atof(v.c_str()) == 0.0 ? "1" : "0");
    } else if (env.exec) {
        env.exec(text);
    }
}

// "uiScript update <dvar>" (handler 0x4c5118): for ui_mousePitch the bool decides the sign of the cvar m_pitch:
// true -> -0.022 (0xbcb43958), false -> +0.022 (0x3cb43958).
//
// The handler (0x4c5010) compares the argument with ui_SetName, ui_GetName, ui_mousePitch and ui_savegameListAutosave in that
// order and returns silently for anything else (no error is printed). ui_GetName (0x4c5091) copies the dvar "name" into
// "ui_Name" (an empty string when "name" is missing); ui_SetName (0x4c5029) copies "ui_Name" into "name".
// ui_savegameListAutosave (0x4c5164 -> 0x4c4960 with "autosave" or 0) refreshes the save list: iw2view rebuilds the list
// about once a second and reads the dvar then (refreshSaves), so only the instant refresh at the toggle is missing.
void uiScriptUpdate(const std::string& name, MenuEnv& env) {
    const std::string lname = lowerStr(name);
    if (lname == "ui_setname") { env.setCvar("name", env.getCvar("ui_Name")); return; }
    if (lname == "ui_getname") { env.setCvar("ui_Name", env.getCvar("name")); return; }
    if (lname != "ui_mousepitch") return;
    const std::string v = env.getCvar("ui_mousePitch");
    const bool on = !v.empty() && std::atof(v.c_str()) != 0.0;
    env.setCvar("m_pitch", on ? "-0.022" : "0.022");
}

} // namespace

std::string registeredDefault(const std::string& n) {
    static const char* const names[] = {"mis_none", "mis_01", "mis_02", "mis_03", "mis_04", "mis_05", "mis_06", "mis_07", "mis_08", "mis_09", "mis_10"};
    for (const char* k : names)
        if (n == k) return "0";
    if (n == "mis_difficulty") return std::string(50, '0'); // string default at 0x581aa0 (registered ~0x4d05a3)
    // Dvars the exe registers at startup with a default (register calls 0x431f60 bool / 0x432020 float; arguments name, default,
    // [min, max], flags): the client block at 0x40e270..0x40e620, snd_volume at 0x4449d6, monkeytoy at 0x4037ba.
    static const std::pair<const char*, const char*> defaults[] = {
        {"ai_corpseCount", "20"},   // deliberate deviation, the exe registers 5 (0x4d8889); src/game/corpses.h
        {"cg_drawCrosshair", "1"},  // 0x40e400
        {"g_gameskill", "1"},       // 0x446b3e (int 0..3, flags 0x1064)
        {"cg_subtitles", "1"},      // 0x40e418
        {"cg_subtitleMinTime", "3"},          // 0x4a1ea6 (float 0..FLT_MAX)
        {"cg_subtitleWidthStandard", "80"},   // 0x4a1e.. (int 20..256)
        {"cg_subtitleWidthWidescreen", "80"}, // 0x4a1e.. (int 20..256)
        {"cg_subtitlePosX", "120"}, {"cg_subtitlePosY", "400"}, {"cg_subtitleCharHeight", "12"}, // 0xf48cf0 / 0xf48cf4 / 0x1040c78
        {"cg_drawpaused", "1"},     // 0x4a1d47 (bool, flags 0x1000; 0x1040c4c, the gate of the objective ownerdraws and message fades)
        {"con_subtitleScale", "1"}, // 0x403f43 (float 0..FLT_MAX)
        {"cg_blood", "1"},          // 0x40e5f9
        {"ui_multiplayer", "0"},    // 0x4c63a3 (bool, default 0, flags 0x1040); menu rows test it, e.g. the corpse count row
        {"cg_hudGrenadeIconInScope", "0"}, // 0x4a1622 (bool, flags 0x1001, archive), read by the grenade icon loop 0x4be210
        {"cg_drawHealth", "0"},     // 0x4a125d (bool, flags 0x1080; gates the health bar ownerdraws 0x4a8800 / 0x4a8ab0)
        {"iw2_cheats", "0"},        // openiw2 option (src/ui/iw2options.h): single-player cheats, off by default
        {"iw2_showFps", "0"},       // openiw2 option: the frame counter, off by default
        {"iw2_checkUpdates", "1"},  // openiw2 option (src/ui/updatecheck.h): the check for a new version at start, on by default
        {"iw2_hitMarker", "0"},     // openiw2 option (src/game/hitmarker.h), off by default; not a dvar of the shipped game
        // openiw2 enhanced rendering (docs/render-enhanced.md "Presets"): off, the medium preset's values (game::enhPresetOptions),
        // the taste options (grade, motion blur, DOF, HDR output) their own defaults
        {"r_enhanced", "0"}, {"r_enhPreset", "1"}, {"r_enhSunShadows", "2"}, {"r_enhWorldShadows", "1"}, {"r_enhAO", "1"},
        {"r_enhContactShadows", "1"}, {"r_enhTAA", "1"}, {"r_enhGGX", "1"}, {"r_enhSSR", "1"}, {"r_enhLightShadows", "1"},
        {"r_enhMapLightSpec", "1"}, {"r_enhProbes", "1"}, {"r_enhMetalFX", "1"}, {"r_enhRenderScale", "0.5"}, {"r_enhOutputScale", "1"}, {"r_enhDynRes", "0"}, {"r_enhRTReflections", "1"},
        {"r_enhRTShadows", "1"}, {"r_enhRTContactAO", "1"}, {"r_enhRTLightShadows", "1"}, {"r_enhRTBeyondView", "1"}, {"r_enhPlayerShadow", "1"},
        {"r_enhRTGI", "0"}, {"r_enhVolumetric", "0"}, {"r_enhBloom", "1"}, {"r_enhAutoExposure", "1"}, {"r_enhGrade", "0"},
        {"r_enhMotionBlur", "0"}, {"r_enhDOF", "0"}, {"r_enhEdr", "1"}, {"r_enhRebake", "0"},
        {"monkeytoy", "1"},         // 0x4037ba
        {"cl_freelook", "1"},       // 0x40e2e0
        {"m_filter", "0"},          // 0x40e3c0 (bool, flags 0x1001)
        {"m_forward", "0.25"}, {"m_side", "0.25"}, // 0x40e39f.. (float, flags 0x1001)
        {"cl_yawspeed", "140"}, {"cl_pitchspeed", "140"}, // 0x40e2.. (float, flags 0x1001)
        {"cl_anglespeedkey", "1.5"}, // (float 0..FLT_MAX, flags 0x1000)
        {"cl_mouseAccel", "0"},     // 0x40e2c3 (float 0..100)
        {"cl_showmouserate", "0"},  // 0x40e2f9
        {"r_inGameVideo", "1"},     // 0x40e311
        {"sensitivity", "5"},       // 0x40e2a3 (float 0.01..100)
        {"m_pitch", "0.022"},       // 0x40e337 (float -1..1)
        {"snd_volume", "1"},        // 0x4449d6 (float 0..1)
        // Renderer DLL (gfx_d3d_x86_s.dll) registrations, 0x1000abb6..0x1000bafc: int/bool defaults pushed before the name; enum defaults are
        // an index into the domain table (r_textureMode: nearest, linear, bilinear, trilinear, anisotropic -> 2; r_rendererPreference:
        // none, dx9, dx7 -> 0; r_aspectRatio: auto, standard, wide 16:10, wide 16:9 -> 0).
        {"r_picmip", "0"}, {"r_picmip_bump", "0"}, {"r_picmip_spec", "0"}, {"r_picmip_manual", "0"},
        {"r_texturemode", "bilinear"}, {"r_aspectratio", "auto"}, {"r_rendererpreference", "none"},
        {"r_zfeather", "1"}, {"r_depthprepassmodels", "0"}, // flags 0x2000 (not archived), gfx 0x1000b4.. (pushed before the names)
        // r_swapinterval: deliberate deviation, the DLL registers 0 (flags 0x2021, gfx 0x1000b1d1). With 0 and com_maxfps 0 (the exe's
        // default, 0x42df14: int 0..1000) the original draws as fast as it can; openiw2 starts with vsync instead.
        {"r_swapinterval", "1"}, {"r_aasamples", "4"}, /* deliberate deviation, docs/spec/material.md "Multisampling" */ {"r_dlightlimit", "4"}, {"r_gamma", "1"}, {"r_ignorehwgamma", "0"}, // bool default 0 (gfx 0x1000abc0): the brightness slider shows
    };
    for (const auto& [k, v] : defaults)
        if (lowerStr(n) == lowerStr(k)) return v;
    return {};
}

void initUiCvars(MenuEnv& env) {
    // 0x4c30db: ui_mousePitch = m_pitch < 0 (a missing cvar counts as not inverted).
    const std::string p = env.getCvar("m_pitch");
    env.setCvar("ui_mousePitch", !p.empty() && std::atof(p.c_str()) < 0.0 ? "1" : "0");
}

// uiScript openMenuOnDvar / openMenuOnDvarNot / closeMenuOnDvar / closeMenuOnDvarNot <dvar> <value> <menu>
// (exe 0x4c52d0 parses the three arguments, 0x4c53a0 opens, 0x4c5430 closes): the dvar string is compared with the value
// (case-insensitive, 0x43f6d0); the "Not" variants act when they differ. The exe reads the dvar string with 0x4314b0, which gives
// "" for an unknown dvar (no error is printed in the open/close path 0x4c53a0 / 0x4c5430).
static bool menuOnDvar(const std::string& cmd, const std::string& dvar, const std::string& value, const std::string& menu, MenuEnv& env) {
    const bool open = cmd == "openmenuondvar" || cmd == "openmenuondvarnot";
    const bool close = cmd == "closemenuondvar" || cmd == "closemenuondvarnot";
    if (!open && !close) return false;
    const bool wantEqual = cmd == "openmenuondvar" || cmd == "closemenuondvar";
    const bool equal = lowerStr(env.getCvar ? env.getCvar(dvar) : std::string()) == lowerStr(value);
    if (equal == wantEqual) {
        if (open && env.open) env.open(menu);
        if (close && env.close) env.close(menu);
    }
    return true;
}

void runScript(const Script& script, const std::string& menuName, MenuEnv& env) {
    for (const Command& cmd : script) {
        if (cmd.empty()) continue;
        const std::string name = lowerStr(cmd[0]);
        if (name == "play" && cmd.size() > 1) { if (env.play) env.play(cmd[1]); }
        else if (name == "ingameclose") {
            // SP 0x4c8320 / MP 0x53b170: only in a game (SP: dvar cl_paused non-zero; MP: client connection state 8, the
            // active state) and with a menu name token (0x4c7ef0); in the front end the command does nothing. The SP handler then
            // runs UI_SetActiveMenu(0): cl_paused 0 and every menu closed (docs/spec/ui.md "ESC at the front end"); the MP handler
            // closes the named menu (0x53acd0; docs/spec/mp-ui.md), and the game unpauses once no menu is left (the caller's job).
            const bool inGame = env.ingameActive ? env.ingameActive()
                                                 : std::atoi(env.getCvar ? env.getCvar("cl_paused").c_str() : "0") != 0;
            if (!inGame || cmd.size() < 2) continue;
            if (env.multiplayer && env.multiplayer()) {
                if (env.close) env.close(cmd[1]);
            } else {
                env.setCvar("cl_paused", "0");
                if (env.closeAll) env.closeAll();
            }
        } else if (name == "ingameopen" && cmd.size() > 1) { // UI_SetActiveMenu(2): cl_paused 1, open the menu
            env.setCvar("cl_paused", "1");
            if (env.open) env.open(cmd[1]);
        }
        else if (name == "open" && cmd.size() > 1) { if (env.open) env.open(cmd[1]); }
        else if (name == "setfocus" && cmd.size() > 1) { if (env.setFocus) env.setFocus(cmd[1]); }
        else if (name == "setfocusbydvar" && cmd.size() > 1) { if (env.setFocusByDvar) env.setFocusByDvar(cmd[1]); }
        else if ((name == "savegameshow" || name == "savegamehide") && cmd.size() > 1) {
            // exe 0x4c8fb0/0x4c8fd0 -> 0x4c8f20: valid = the file named by dvar sv_lastSaveGame opens with header word 0x99 (0x4e06e0);
            // the item is shown iff valid == (1 for savegameshow, 0 for savegamehide), hidden otherwise.
            const bool has = env.savegameExists && env.savegameExists();
            if (env.showItem) env.showItem(cmd[1], name == "savegameshow" ? has : !has);
        } else if (name == "restarthide") {
            // The exe has no "restarthide" menu command or string (CoD2SP_s.exe): the line is not a known menu command and does nothing here.
        }
        else if ((name == "show" || name == "hide") && cmd.size() > 1) { if (env.showItem) env.showItem(cmd[1], name == "show"); }
        else if ((name == "execnow" || name == "exec") && cmd.size() > 1) execConsole(cmd[1], env);
        else if (name == "uiscript" && cmd.size() > 4 && menuOnDvar(lowerStr(cmd[1]), cmd[2], cmd[3], cmd[4], env)) {}
        else if (name == "uiscript" && cmd.size() > 2 && lowerStr(cmd[1]) == "update") uiScriptUpdate(cmd[2], env);
        else if (name == "uiscript" && cmd.size() > 1) { if (env.uiScript) env.uiScript(lowerStr(cmd[1]), Command(cmd.begin() + 2, cmd.end())); }
        else if (name == "scriptmenuresponse" && cmd.size() > 1) { if (env.scriptMenuResponse) env.scriptMenuResponse(menuName, cmd[1]); }
        else if (name == "close" && cmd.size() > 1) { if (env.close) env.close(cmd[1]); }
        // MP menu commands openForGameType / closeForGameType (MP exe 0x53af80 / 0x53b020): the argument is a format string filled
        // with the value of the running item's dvar (e.g. "settings_%s" with ui_netGametypeName), then that menu is opened / closed.
        else if ((name == "openforgametype" || name == "closeforgametype") && cmd.size() > 1) {
            const std::string v = env.itemDvar.empty() || !env.getCvar ? std::string() : env.getCvar(env.itemDvar);
            std::string menu = cmd[1];
            if (const size_t p = menu.find("%s"); p != std::string::npos) menu.replace(p, 2, v);
            if (name == "openforgametype") { if (env.open) env.open(menu); }
            else if (env.close) env.close(menu);
        }
        else if (name == "setdvar" && cmd.size() > 2) env.setCvar(cmd[1], cmd[2]);
        // Menu command table 0x5a4de8 (name, handler pairs): fadein 0x4c8150 / fadeout 0x4c81a0, setitemcolor 0x4c7ba0,
        // execOnDvarIntValue 0x4c8d00 (0x4c8bb0 with the int compare 0x4c8c70: the dvar's int value equal to the argument queues the
        // console text), nextlevel 0x4c8e10 (jumps to 0x4d9f00, the same as the console command).
        else if ((name == "fadein" || name == "fadeout") && cmd.size() > 1) { if (env.fadeItem) env.fadeItem(cmd[1], name == "fadeout"); }
        else if (name == "setitemcolor" && cmd.size() > 6) {
            if (env.setItemColor)
                env.setItemColor(cmd[1], lowerStr(cmd[2]), Color{float(std::atof(cmd[3].c_str())), float(std::atof(cmd[4].c_str())),
                                                                 float(std::atof(cmd[5].c_str())), float(std::atof(cmd[6].c_str()))});
        }
        else if ((name == "execondvarintvalue" || name == "execondvarstringvalue" || name == "execondvarfloatvalue" ||
                  name == "execnowondvarintvalue" || name == "execnowondvarstringvalue" || name == "execnowondvarfloatvalue") &&
                 cmd.size() > 3) {
            // 0x4c8ce0..0x4c8d80 all enter 0x4c8bb0(queueMode, compare): dvar name, value and console text, then the text runs when
            // compare(dvar string, value) holds. Compares: string 0x4c8c50 (case-insensitive equal), int 0x4c8c70 (atoi equal),
            // float 0x4c8ca0 (|atof(a) - atof(b)| < 1e-5, constant 0x592124). The "now" variants only pass queue mode 0 instead of 2.
            const std::string v = env.getCvar ? env.getCvar(cmd[1]) : std::string();
            const bool isInt = name.find("int") != std::string::npos, isFloat = name.find("float") != std::string::npos;
            bool match;
            if (isInt) match = std::atoi(v.c_str()) == std::atoi(cmd[2].c_str());
            else if (isFloat) match = std::fabs(std::atof(v.c_str()) - std::atof(cmd[2].c_str())) < 1e-5;
            else match = lowerStr(v) == lowerStr(cmd[2]);
            if (match && env.exec) env.exec(cmd[3]);
        }
        else if (name == "nextlevel") { if (env.exec) env.exec("nextlevel"); }
        // transition (0x4c8560) and orbit (0x4c8790) are in the command table but no shipped .menu uses them (checked over all ui*/ menus).
    }
}

const Item* itemAt(const Menu& menu, float x, float y) {
    for (const auto& it : menu.items) {
        if (it->type != 1 || it->decoration || !it->visible) continue; // ITEM_TYPE_BUTTON = 1
        const float ix = menu.rect.x + it->rect.x, iy = menu.rect.y + it->rect.y;
        if (x >= ix && x < ix + it->rect.w && y >= iy && y < iy + it->rect.h) return it.get();
    }
    return nullptr;
}

std::string keyBindingLabel(const std::vector<std::string>& keys, const std::function<const std::string*(const std::string&)>& find) {
    const auto name = [&](const std::string& k) {
        const std::string* t = find ? find(k) : nullptr;
        return t ? *t : k;
    };
    if (keys.empty()) return name("KEY_UNBOUND");
    std::string out = name(keys[0]);
    if (keys.size() > 1) out += " " + name("KEY_OR") + " " + name(keys[1]);
    return out;
}

} // namespace iw2::ui
