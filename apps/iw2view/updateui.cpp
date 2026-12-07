#include "updateui.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>

#include "updatefetch.h"
#include "ui/updatecheck.h"

// "Check for updates" (README "Play", src/ui/updatecheck.h): the request runs on a thread of its own, never blocking the start or a
// frame; the main loop picks the result up (updatePoll) and shows the dialog at the menu, never during a match. Cancel only closes
// the dialog: nothing is remembered, so the next start asks again while a newer version exists.
struct UpdateJob {
    std::atomic<int> state{0}; // 0 idle, 1 running, 2 result ready
    bool manual = false;       // started by the options button (answers "latest" and errors too); shown at the menu like the automatic one
    iw2::ui::UpdateResult result;
    bool autoStarted = false;  // the automatic check runs once per start
};
static UpdateJob& g_update = *new UpdateJob; // never destroyed: the detached thread may still run at exit
static void updateStart(bool manual) {
    if (g_update.state.load() == 1) {
        if (manual) g_update.manual = true; // the automatic check is in flight: the button still gets its answer
        return;
    }
    g_update.manual = manual;
    g_update.state = 1;
    std::thread([] {
        // IW2_UPDATE_FAKE_BODY (docs/debug-flags.md): that text stands in for the server's answer, for tests and screenshots.
        const char* fake = std::getenv("IW2_UPDATE_FAKE_BODY");
        const iw2::ui::HttpGet get = [fake](const std::string& url, const std::string& ua, double t) {
            if (fake) return iw2::ui::HttpResponse{200, fake};
            return iw2::httpGetNative(url, ua, t);
        };
        g_update.result = iw2::ui::checkForUpdate(IW2_VERSION, get);
        g_update.state = 2;
    }).detach();
}
// Shows the result when it is due. `atMenu`: no level is up. An automatic result waits for the menu and shows only a newer version;
// a manual one shows every answer.
static void updatePoll(bool atMenu) {
    if (g_update.state.load() != 2 || !atMenu) return;
    const iw2::ui::UpdateResult r = g_update.result;
    const bool manual = g_update.manual;
    g_update.state = 0;
    if (r.status == iw2::ui::UpdateStatus::Error) std::cerr << "update check: " << r.error << "\n";
    if (r.status != iw2::ui::UpdateStatus::Newer && !manual) return;
    std::string text;
    SDL_MessageBoxData mb{};
    mb.title = "OpenIW2";
    const SDL_MessageBoxButtonData two[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Download"},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
    };
    const SDL_MessageBoxButtonData ok[] = {{SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "OK"}};
    if (r.status == iw2::ui::UpdateStatus::Newer) {
        text = "New version " + r.version + " is available";
        mb.flags = SDL_MESSAGEBOX_INFORMATION;
        mb.numbuttons = 2, mb.buttons = two;
    } else {
        text = r.status == iw2::ui::UpdateStatus::UpToDate ? "You have the latest version" : "Could not check for updates: " + r.error;
        mb.flags = r.status == iw2::ui::UpdateStatus::UpToDate ? SDL_MESSAGEBOX_INFORMATION : SDL_MESSAGEBOX_WARNING;
        mb.numbuttons = 1, mb.buttons = ok;
    }
    mb.message = text.c_str();
    int hit = 0;
    if (SDL_ShowMessageBox(&mb, &hit) && hit == 1 && r.status == iw2::ui::UpdateStatus::Newer && !SDL_OpenURL(iw2::ui::kReleasesPageUrl))
        std::cerr << "update check: cannot open the browser: " << SDL_GetError() << "\n";
}

bool updateCommand(const std::string& c) {
    if (c == iw2::ui::kCheckUpdateCommand) updateStart(true);
    else if (c == iw2::ui::kWebsiteCommand) {
        if (!SDL_OpenURL(iw2::ui::kProjectUrl)) std::cerr << "iw2_website: cannot open the browser: " << SDL_GetError() << "\n";
    } else return false;
    return true;
}

void updateFrame(bool appStart, const std::string& autoCvar, bool atMenu) {
    if (appStart && !g_update.autoStarted && std::atoi(autoCvar.c_str()) != 0) {
        g_update.autoStarted = true;
        updateStart(false);
    }
    updatePoll(atMenu);
}
