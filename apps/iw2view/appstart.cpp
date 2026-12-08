// The app start of iw2view: the game-folder picker and its checks, the key names, the dedicated console of a dedicated start and the
// session log header lines. Declared in appstart.h.
#include "appstart.h"

#include "view_common.h"

namespace iw2view {
using namespace iw2;

// The engine's key names (as default.cfg binds them) for SDL scancodes; both shift, ctrl and alt keys count as one.
std::string keyName(SDL_Scancode sc) {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return std::string(1, char('A' + (sc - SDL_SCANCODE_A)));
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return std::string(1, char('1' + (sc - SDL_SCANCODE_1)));
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return "F" + std::to_string(1 + (sc - SDL_SCANCODE_F1));
    switch (sc) {
    case SDL_SCANCODE_0: return "0";
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return "SHIFT";
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return "CTRL";
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return "ALT";
    case SDL_SCANCODE_SPACE: return "SPACE";
    case SDL_SCANCODE_TAB: return "TAB";
    case SDL_SCANCODE_RETURN: return "ENTER";
    case SDL_SCANCODE_ESCAPE: return "ESCAPE";
    case SDL_SCANCODE_BACKSPACE: return "BACKSPACE";
    case SDL_SCANCODE_UP: return "UPARROW";
    case SDL_SCANCODE_DOWN: return "DOWNARROW";
    case SDL_SCANCODE_LEFT: return "LEFTARROW";
    case SDL_SCANCODE_RIGHT: return "RIGHTARROW";
    case SDL_SCANCODE_INSERT: return "INS";
    case SDL_SCANCODE_DELETE: return "DEL";
    case SDL_SCANCODE_PAGEUP: return "PGUP";
    case SDL_SCANCODE_PAGEDOWN: return "PGDN";
    case SDL_SCANCODE_HOME: return "HOME";
    case SDL_SCANCODE_END: return "END";
    case SDL_SCANCODE_PAUSE: return "PAUSE";
    case SDL_SCANCODE_GRAVE: return "`";
    case SDL_SCANCODE_MINUS: return "-";
    case SDL_SCANCODE_EQUALS: return "=";
    case SDL_SCANCODE_LEFTBRACKET: return "[";
    case SDL_SCANCODE_RIGHTBRACKET: return "]";
    case SDL_SCANCODE_SEMICOLON: return ";";
    case SDL_SCANCODE_APOSTROPHE: return "'";
    case SDL_SCANCODE_COMMA: return ",";
    case SDL_SCANCODE_PERIOD: return ".";
    case SDL_SCANCODE_SLASH: return "/";
    case SDL_SCANCODE_BACKSLASH: return "\\";
    default: return std::string();
    }
}

// Start without arguments (from Finder / the .app): the `main` folder is the one remembered in <pref>/settings.cfg or chosen in a
// folder dialog, and it is checked before it is mounted (src/fs/gamedir.h). Returns false when the user quits. The session log
// (docs/logging.md) is started at the top of main, before this.
// Where profiles, saves and screenshots live for a start that gave the game folder on the command line: the app's preference
// folder when the binary runs from inside an application bundle (so a Terminal start of the app sees the same profile as a
// Finder start), else next to the game folder (a development build).
std::filesystem::path commandLineBase(const std::string& mainDir) {
    if (const char* base = SDL_GetBasePath(); base && ui::runsInAppBundle(base)) {
        if (char* pref = SDL_GetPrefPath("OpenIW2", "OpenIW2")) {
            std::filesystem::path p = pref;
            SDL_free(pref);
            return p;
        }
    }
    return std::filesystem::path(mainDir).parent_path();
}
bool appStartup(AppStart& out) {
    if (!SDL_Init(SDL_INIT_VIDEO)) { std::cerr << "SDL_Init: " << SDL_GetError() << "\n"; return false; }
    char* prefC = SDL_GetPrefPath("OpenIW2", "OpenIW2");
    if (!prefC) { std::cerr << "SDL_GetPrefPath: " << SDL_GetError() << "\n"; return false; }
    out.pref = prefC;
    SDL_free(prefC);
    const std::filesystem::path settings = out.pref / "settings.cfg";
    std::cout << "app start, preferences in " << out.pref.string() << "\n";

    std::optional<std::filesystem::path> dir = fs::readMainPath(settings);
    if (!dir && fs::checkGameDir(out.pref / "main").ok()) dir = out.pref / "main"; // a `main` folder put next to the settings
    bool explained = false;
    for (;;) {
        if (dir) {
            const fs::GameDirCheck c = fs::checkGameDir(*dir);
            if (c.ok()) {
                out.mainDir = dir->string();
                out.language = c.language;
                fs::writeMainPath(settings, *dir);
                break;
            }
            std::string text = "The folder\n" + dir->string() + "\nis not a complete Call of Duty 2 `main` folder. Missing:\n";
            for (size_t i = 0; i < c.missing.size() && i < 20; ++i) text += "  " + c.missing[i] + "\n";
            if (c.missing.size() > 20) text += "  ... and " + std::to_string(c.missing.size() - 20) + " more\n";
            text += "\nYou need your own Call of Duty 2 (PC) game files, patched to 1.3.";
            std::cerr << text << "\n";
            const SDL_MessageBoxButtonData buttons[] = {
                {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Choose Another Folder"},
                {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Quit"},
            };
            SDL_MessageBoxData mb{};
            mb.flags = SDL_MESSAGEBOX_WARNING;
            mb.title = "OpenIW2";
            mb.message = text.c_str();
            mb.numbuttons = 2;
            mb.buttons = buttons;
            int hit = 0;
            if (!SDL_ShowMessageBox(&mb, &hit) || hit != 1) return false;
            explained = true;
        }
        if (!explained) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "OpenIW2",
                                     "OpenIW2 plays Call of Duty 2 with your own game files.\n\nIn the next window, choose the `main` folder of "
                                     "your Call of Duty 2 (PC) installation, patched to 1.3. It contains iw_00.iwd ... iw_15.iwd and the "
                                     "localized_<language>_iw00.iwd ... files. OpenIW2 remembers the folder.",
                                     nullptr);
            explained = true;
        }
        struct Pick { bool done = false; std::optional<std::filesystem::path> path; } pick;
        SDL_ShowOpenFolderDialog(
            [](void* user, const char* const* list, int) {
                auto* p = static_cast<Pick*>(user);
                if (list && list[0]) p->path = std::filesystem::path(list[0]);
                p->done = true;
            },
            &pick, nullptr, dir ? dir->string().c_str() : nullptr, false);
        while (!pick.done) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {}
            SDL_Delay(10);
        }
        if (!pick.path) return false; // cancelled
        dir = pick.path;
    }
    std::cout << "game folder: " << out.mainDir << ", language " << out.language << "\n";
    if (const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay())) out.width = uint32_t(m->w), out.height = uint32_t(m->h);
    return true;
}

// The dedicated server's console window (docs/spec/mp-ui.md "Dedicated start"): the original shows its Win32 console
// (log above, command line below) once the client is down; openiw2 draws a window of its own with SDL's renderer: the
// log (standard output, which still goes to the terminal too), the command line with history (up / down), page up /
// down and the wheel to scroll. Closing the window queues "quit" (as the console window's close does while
// "dedicated" is set, MP 0x468532). Without a display the server runs on without it.
int runDedicatedConsole(iw2::fs::Vfs& vfs, iw2::netgame::DedicatedSettings settings) {
    settings.readStdin = isatty(0) != 0; // the stdin console only from a terminal (a Finder start has /dev/null)
    iw2::netgame::StdoutTee tee;
    iw2::netgame::ConsoleView view;
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    if (SDL_Init(SDL_INIT_VIDEO)) {
        win = SDL_CreateWindow("OpenIW2 Dedicated Server", 900, 560, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (win) ren = SDL_CreateRenderer(win, nullptr);
        if (!ren) {
            if (win) SDL_DestroyWindow(win);
            win = nullptr;
            SDL_Quit();
        }
    }
    if (!win) std::cerr << "dedicated server: no console window (" << SDL_GetError() << "), log on stdout only\n";
    else {
        SDL_StartTextInput(win);
        tee.start();
    }
    uint64_t lastDraw = 0;
    settings.frontEnd = [&]() {
        std::vector<std::string> out;
        if (!win) return out;
        view.append(tee.take());
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) out.push_back("quit");
            else if (e.type == SDL_EVENT_TEXT_INPUT) view.insert(e.text.text);
            else if (e.type == SDL_EVENT_MOUSE_WHEEL) view.scroll(int(e.wheel.y * 3));
            else if (e.type == SDL_EVENT_KEY_DOWN) {
                switch (e.key.key) {
                case SDLK_RETURN: case SDLK_KP_ENTER: if (auto c = view.enter()) out.push_back(*c); break;
                case SDLK_BACKSPACE: view.backspace(); break;
                case SDLK_DELETE: view.del(); break;
                case SDLK_LEFT: view.left(); break;
                case SDLK_RIGHT: view.right(); break;
                case SDLK_HOME: view.home(); break;
                case SDLK_END: view.end(); break;
                case SDLK_UP: view.historyUp(); break;
                case SDLK_DOWN: view.historyDown(); break;
                case SDLK_PAGEUP: view.scroll(10); break;
                case SDLK_PAGEDOWN: view.scroll(-10); break;
                default: break;
                }
            }
        }
        const uint64_t now = SDL_GetTicks();
        if (now - lastDraw < 33) return out;
        lastDraw = now;
        int pw = 0, ph = 0;
        SDL_GetCurrentRenderOutputSize(ren, &pw, &ph);
        const float scale = std::max(2.0f, std::round(SDL_GetWindowPixelDensity(win) * 1.5f));
        SDL_SetRenderScale(ren, scale, scale);
        const float w = float(pw) / scale, h = float(ph) / scale, lineH = 10.0f, pad = 4.0f;
        SDL_SetRenderDrawColor(ren, 16, 16, 16, 255);
        SDL_RenderClear(ren);
        const float inputY = h - lineH - pad;
        const size_t rows = size_t(std::max(1.0f, (inputY - 2 * pad) / lineH));
        auto plain = [](const std::string& t) { // without ^N colour codes
            std::string r;
            for (size_t i = 0; i < t.size(); ++i) {
                if (t[i] == '^' && i + 1 < t.size() && t[i + 1] >= '0' && t[i + 1] <= '9') { ++i; continue; }
                r += t[i];
            }
            return r;
        };
        SDL_SetRenderDrawColor(ren, 210, 210, 210, 255);
        float y = pad;
        for (const auto& l : view.visible(rows)) {
            SDL_RenderDebugText(ren, pad, y, plain(l).c_str());
            y += lineH;
        }
        SDL_SetRenderDrawColor(ren, 70, 70, 70, 255);
        SDL_RenderLine(ren, 0, inputY - pad / 2, w, inputY - pad / 2);
        SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
        SDL_RenderDebugText(ren, pad, inputY, ("]" + view.input()).c_str());
        if ((now / 500) % 2 == 0) SDL_RenderDebugText(ren, pad + 8.0f * float(view.cursor() + 1), inputY + 1, "_");
        // debug: IW2_CONSOLE_SHOT=<file.bmp> writes the console window once, 3 s after it opened (docs/debug-flags.md)
        static const char* shotFile = std::getenv("IW2_CONSOLE_SHOT");
        static const uint64_t opened = now;
        if (shotFile && now - opened > 3000) {
            if (SDL_Surface* sf = SDL_RenderReadPixels(ren, nullptr)) {
                SDL_SaveBMP(sf, shotFile);
                SDL_DestroySurface(sf);
            }
            shotFile = nullptr;
        }
        SDL_RenderPresent(ren);
        return out;
    };
    const int rc = iw2::netgame::runDedicated(vfs, settings);
    tee.stop();
    if (win) {
        SDL_StopTextInput(win);
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
    }
    return rc;
}

// The session log (docs/logging.md): openiw2-<time>.log for an app-bundle start of a 0.x version or on request (IW2_LOG=1,
// --cvar iw2_log=1); a trace= line of <pref>/settings.cfg switches traces on before any flag is read.
void startClientLog(int argc, char** argv) {
    std::string traceText;
    if (log::programLogWanted(argc, argv))
        if (char* pref = SDL_GetPrefPath("OpenIW2", "OpenIW2")) {
            traceText = log::traceLineOf(std::filesystem::path(pref) / "settings.cfg");
            SDL_free(pref);
        }
    log::startProgramLog(argc, argv, "openiw2", "openiw2", {"OpenIW2-", "iw2view-"}, traceText);
}
// The display line of the log header, once the window exists.
void logDisplay(SDL_Window* window, const std::string& language) {
    if (!log::captureActive()) return;
    std::ostringstream d;
    if (const SDL_DisplayMode* m = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window)))
        d << "desktop " << m->w << "x" << m->h << " @" << m->refresh_rate << " Hz, density " << m->pixel_density;
    int w = 0, h = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(window, &w, &h);
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    d << ", window " << w << "x" << h << " (" << pw << "x" << ph << " pixels)";
    log::headerLine("display", d.str());
    std::string locales;
    int n = 0;
    if (SDL_Locale** l = SDL_GetPreferredLocales(&n)) {
        for (int i = 0; i < n && i < 3; ++i)
            locales += std::string(i ? ", " : "") + l[i]->language + (l[i]->country ? std::string("_") + l[i]->country : std::string());
        SDL_free(l);
    }
    log::headerLine("language", "game " + (language.empty() ? std::string("(from the game files)") : language) + ", system " + (locales.empty() ? std::string("unknown") : locales));
}

// The "cvars:" line of the log header (docs/logging.md "Header"): the archived cvars of a loaded profile that differ from their
// registered default (or have none known), and the key bindings' count. The profile's name is not written.
void logProfileCvars(const char* what, const std::map<std::string, std::string>& cvars, size_t binds) {
    if (!log::captureActive()) return;
    std::string changed;
    int n = 0;
    for (const auto& [k, v] : cvars)
        if (ui::isArchivedCvar(k) && v != ui::registeredDefault(k))
            changed += (n++ ? " " : "") + k + "=" + (k.find("assword") != std::string::npos ? std::string("***") : v);
    log::headerLine("cvars", std::string(what) + ", " + std::to_string(binds) + " binds, " + std::to_string(n) + " archived cvars: " + changed);
}

} // namespace iw2view
