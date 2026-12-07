// The update check of the app (README "Play", src/ui/updatecheck.h): the request on a thread of its own, the dialog, the commands of
// the OpenIW2 options page. Cancel only closes the dialog: nothing is remembered.
#pragma once
#include <string>

// Handles the commands iw2_checkupdate (check now, answer shown at once) and iw2_website; false for any other command.
bool updateCommand(const std::string& cmd);
// Once per frame: in the app start (`appStart`) with the option `autoCvar` not "0" the check starts once; a result is shown when due.
// `atMenu`: no level is up; an automatic result waits for it and shows only a newer version.
void updateFrame(bool appStart, const std::string& autoCvar, bool atMenu);
