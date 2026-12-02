// Multiplayer chat and quick messages (docs/spec/mp-chat.md): name and text cleaning, the client chat buffer (wrap,
// colour carry, height, fade), the chat bindings, and with the game files (IW2_MAIN) the say rules (markers, team
// filter, dead chat, log lines) and the quick message scripts (sayTeam with a localized QUICKMESSAGE string, the 2 s
// spam delay, spectators ignored).

#include "game/clientinput.h"
#include "game/mpchat.h"
#include "game/world.h"
#include "assets/font.h"
#include "game/textmessage.h"
#include "net/oob.h"
#include "netgame/remoteview.h"
#include "util/codepage.h"

#include <cstdlib>
#include <iostream>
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

using iw2::game::MpChatBuffer;
using iw2::game::World;

void run(World& w, int frames) {
    for (int i = 0; i < frames; ++i) w.frame();
}
// Chat commands each client received since the last call.
std::vector<std::pair<int, std::string>> takeChat(World& w) {
    auto v = w.mpState().chat;
    const_cast<iw2::game::MpState&>(w.mpState()).chat.clear();
    return v;
}
int countFor(const std::vector<std::pair<int, std::string>>& v, int client) {
    int n = 0;
    for (const auto& [c, t] : v) n += c == client;
    return n;
}

} // namespace

int main() {
    using namespace iw2::game;
    // Quick message gate (0x4c1680): the player state's pm_flags 0x800000, not a script field (a network client has none).
    CHECK(mpQuickMessageAllowedPs(0x800000, 0));         // playing, as the server sends it
    CHECK(mpQuickMessageAllowedPs(0x800002, 0));         // crouched
    CHECK(!mpQuickMessageAllowedPs(0x1000000, 4));       // spectator
    CHECK(!mpQuickMessageAllowedPs(0, 5));               // intermission
    CHECK(mpQuickMessageAllowedPs(0, 6));                // dead, not following
    CHECK(!mpQuickMessageAllowedPs(0x400000, 6));        // killcam view
    CHECK(!mpQuickMessageAllowedPs(0, 0));               // no snapshot flags
    CHECK(mpQuickMessageAllowedSession(0) && mpQuickMessageAllowedSession(1));
    // Compass ping (pingPlayer): the flag holds until the stored time; a client slot re-arms only once expired, then blinks
    // in 250 ms halves.
    CHECK(mpPingFlag(4000, 3999) && !mpPingFlag(4000, 4000));
    CHECK(mpCompassPingRearm(0, 1000, true) == 4000);
    CHECK(mpCompassPingRearm(4000, 2000, true) == 4000);   // still running: kept
    CHECK(mpCompassPingRearm(4000, 4000, true) == 7000);   // run out while flagged: again
    CHECK(mpCompassPingRearm(4000, 5000, false) == 4000);  // not flagged: untouched
    CHECK(!mpCompassPingBlinkOn(4000, 1000));  // 3000 left: 0 in the period -> plain arrow
    CHECK(mpCompassPingBlinkOn(4000, 1250));   // 2750 left: 250 -> chat arrow
    CHECK(mpCompassPingBlinkOn(4000, 1001));   // 2999 left: 499
    CHECK(!mpCompassPingBlinkOn(4000, 1251));  // 2749 left: 249
    CHECK(!mpCompassPingBlinkOn(4000, 4000) && !mpCompassPingBlinkOn(4000, 4300)); // over
    CHECK(!mpQuickMessageAllowedSession(2) && !mpQuickMessageAllowedSession(3));
    // Cleaning (0x44a8d0, 0x4fe010).
    CHECK(mpCleanString("^1Red^7 Guy\x01!") == "Red Guy!");
    CHECK(mpCleanString("a^^1b") == "a^b"); // "^^" is not a colour code: the first '^' is kept, then "^1" is dropped
    CHECK(mpCleanName("   ^0Bob") == "Bob");
    CHECK(mpCleanName("^1Red^7Guy") == "^1Red^7Guy");
    CHECK(mpCleanName("a     b") == "a   b");
    CHECK(mpCleanName("") == "UnnamedPlayer");
    CHECK(mpCleanName("^1^2") == "UnnamedPlayer");
    CHECK(mpCleanName(std::string(40, 'x')).size() == 31);
    CHECK(mpChatReceived(std::string("a\x19") + "b") == "ab");
    CHECK(mpChatReceived(std::string(200, 'y')).size() == 149);

    // Chat history (OpenIW2 addition): wrapping like the chat buffer, capacity, scroll clamp, the view.
    {
        const std::string longMsg = "^8" + std::string(60, 'a') + " " + std::string(60, 'b');
        const auto w = mpChatWrap(longMsg);
        CHECK(w.size() == 2 && w[1].rfind("^8", 0) == 0); // the colour carries into the second line
        MpChatBuffer cb;
        cb.add(longMsg, 0, 8, 12000);
        const auto fr = cb.frame(0, 8, 12000);
        CHECK(fr.size() == w.size() && fr[0].text == w[1] && fr[1].text == w[0]); // the buffer uses the same wrap
        MpChatHistory h;
        CHECK(h.size() == 0 && h.view().empty() && h.maxScroll() == 0);
        h.scrollBy(5);
        CHECK(h.scroll() == 0);
        for (int i = 0; i < 4; ++i) h.add("^7line " + std::to_string(i));
        CHECK(h.view().size() == 4 && h.view().back().text == "^7line 3" && h.view().back().code == 7);
        h.scrollBy(3); // fewer lines than the panel shows: nothing to scroll
        CHECK(h.scroll() == 0);
        for (int i = 4; i < 70; ++i) h.add("line " + std::to_string(i));
        CHECK(h.size() == MpChatHistory::kCapacity); // the oldest are dropped
        auto v = h.view();
        CHECK(int(v.size()) == MpChatHistory::kVisible && v.back().text == "line 69" && v.front().text == "line " + std::to_string(70 - MpChatHistory::kVisible) && v.front().code == -1);
        h.scrollBy(3);
        v = h.view();
        CHECK(h.scroll() == 3 && v.back().text == "line 66" && v.front().text == "line " + std::to_string(67 - MpChatHistory::kVisible));
        h.scrollBy(1000);
        CHECK(h.scroll() == MpChatHistory::kCapacity - MpChatHistory::kVisible);
        CHECK(h.view().front().text == "line 20" && h.view().back().text == "line " + std::to_string(19 + MpChatHistory::kVisible));
        { // the window: fixed height for kVisible rows, header above, the field inside (defaults 5,150 and field baseline 160)
            const MpChatPanelRect r = mpChatPanelRect(5.0f, 150.0f, mpChatFieldBaseline(126.0f, 0.2083f));
            CHECK(r.x0 < 5.0f && r.x1 > r.x0 && r.y0 == 150.0f - 10.0f * MpChatHistory::kVisible - 14.0f && r.y1 > 150.0f + 10.0f);
            CHECK(r.y0 >= 50.0f); // clear of the score block at the top left
        }
        h.scrollBy(-1000);
        CHECK(h.scroll() == 0);
        h.scrollBy(10);
        h.resetScroll();
        CHECK(h.scroll() == 0);
        h.add(longMsg); // a long message is two lines
        CHECK(h.view().back().text == w[1]);
        h.clear();
        CHECK(h.size() == 0 && h.view().empty());
    }

    // Chat buffer (0x4d0e10 / 0x4c7760).
    {
        MpChatBuffer b;
        b.add("^8Player^7: ^7hi", 1000, 8, 12000);
        auto lines = b.frame(1000, 8, 12000);
        CHECK(lines.size() == 1 && lines[0].text == "^8Player^7: ^7hi" && lines[0].code == 8 && lines[0].alpha == 1.0f);
        // Fade over the last 200 ms; an expired line is dropped.
        lines = b.frame(1000 + 12000 - 100, 8, 12000);
        CHECK(lines.size() == 1 && lines[0].alpha > 0.49f && lines[0].alpha < 0.51f);
        CHECK(b.frame(1000 + 12001, 8, 12000).empty());
        // Wrap at 90 visible characters at the last space (dropped); the next line carries the last colour.
        std::string longMsg = "^5" + std::string(85, 'a') + " " + std::string(20, 'b');
        b.add(longMsg, 20000, 8, 12000);
        lines = b.frame(20000, 8, 12000);
        CHECK(lines.size() == 2);
        if (lines.size() == 2) {
            CHECK(lines[1].text == "^5" + std::string(85, 'a'));
            CHECK(lines[0].text == "^5" + std::string(20, 'b'));
        }
        // No space: the break is at 90 characters.
        b.add(std::string(100, 'c'), 21000, 8, 12000);
        lines = b.frame(21000, 8, 12000);
        CHECK(lines.size() == 4 && lines[1].text == std::string(90, 'c') && lines[0].text == "^7" + std::string(10, 'c'));
        // cg_chatHeight limits the lines; 0 clears.
        MpChatBuffer h;
        for (int i = 0; i < 5; ++i) h.add("line" + std::to_string(i), 100, 3, 12000);
        lines = h.frame(100, 3, 12000);
        CHECK(lines.size() == 3 && lines[0].text == "line4" && lines[2].text == "line2");
        h.add("x", 100, 0, 12000);
        CHECK(h.frame(100, 3, 12000).empty());
    }

    // Bindings (default_mp.cfg:54-56).
    {
        ClientInput in;
        in.loadConfig("unbindall\nbind t \"chatmodepublic\"\nbind y \"chatmodeteam\"\nbind v \"mp_QuickMessage\"\n");
        for (const char* k : {"T", "Y", "V"}) in.key(k, true), in.key(k, false);
        const auto cmds = in.takeConsoleCommands();
        CHECK(cmds.size() == 3 && cmds[0] == "chatmodepublic" && cmds[1] == "chatmodeteam" && cmds[2] == "mp_quickmessage");
    }

    // Layout (0x4c7760, 0x4caf70): with the default positions (chat 150, say 126) the newest history line is the rect
    // 140..150, older ones 10 higher each, and the field baseline is 126 + 24 + the scaled font height, below the history.
    {
        using iw2::game::mpChatFieldBaseline;
        using iw2::game::mpChatLineTop;
        CHECK(mpChatLineTop(150.0f, 0) == 140.0f && mpChatLineTop(150.0f, 1) == 130.0f && mpChatLineTop(150.0f, 7) == 70.0f);
        // The field adds the font-normalized text height (48 * 0.2083 = 10 for every font), not a font's pixel height times the
        // scale (normalFont 16 * 0.2083 = 3.3 put the field over the newest history line).
        const float field = mpChatFieldBaseline(126.0f, 0.2083333f);
        CHECK(field > 159.99f && field < 160.01f);
        CHECK(iw2::game::mpTextHeight(0.2083333f) > 9.99f && iw2::game::mpTextHeight(0.2083333f) < 10.01f);
        // The field's glyphs (one text height above its baseline) stay below the newest history line (bottom at 150).
        CHECK(field - iw2::game::mpTextHeight(0.2083333f) >= mpChatLineTop(150.0f, 0) + 10.0f - 0.01f);
        for (int i = 0; i < 8; ++i) CHECK(field > mpChatLineTop(150.0f, i) + 10.0f); // no history line reaches the field
    }

    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "IW2_MAIN not set, skipped\n";
        return failures ? 1 : 0;
    }
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    World w(vfs, "mp_toujane", true);
    w.mpStart("dm");
    const int c0 = w.mpConnect("^1Local");
    w.mpBegin(c0);
    run(w, 2); // one connect per frame (the gametype's connect loop)
    const int c1 = w.mpConnect("Second");
    w.mpBegin(c1);
    run(w, 2);
    const int c2 = w.mpConnect("Third");
    w.mpBegin(c2);
    run(w, 2);
    CHECK(w.mpState().clients[size_t(c0)].name == "^1Local");
    w.takeClientCommands();

    // Spectators (all three before joining): the marker, no team colour; spectators hear each other.
    w.mpSay(c1, 0, "\x15" "hello");
    auto chat = takeChat(w);
    CHECK(chat.size() == 3);
    CHECK(countFor(chat, c1) == 1 && countFor(chat, c0) == 1 && countFor(chat, c2) == 1); // the sender gets his own line once, no local echo
    CHECK(!chat.empty() && chat[0].second == "h \x15" "\x15" "(\x14" "GAME_SPECTATOR\x15" ")Second^7: ^7\x15" "hello");
    // The local client gets the server command.
    bool local = false;
    for (const auto& c : w.takeClientCommands()) local |= c.name == "h" && c.arg.find("Second^7: ") != std::string::npos;
    CHECK(local);
    CHECK(!w.mpState().log.empty() && w.mpState().log.back() == "say;0;1;Second;\x15" "hello\n");

    // Join (dm: autoassign and a weapon); client 1 closes its server info menu first.
    w.mpAutoJoin(c0);
    w.mpMenuResponse(c1, "serverinfo_dm", "close");
    run(w, 1);

    w.mpAutoJoin(c1);
    run(w, 2);
    auto* p0 = w.mpClientEntity(c0);
    auto* p1 = w.mpClientEntity(c1);
    CHECK(p0->obj->get("sessionstate").toString() == "playing");
    CHECK(p1->obj->get("sessionstate").toString() == "playing");
    takeChat(w);

    // Team say from a dm player (team "none"): falls back to all; the name is cleaned (no "^1").
    w.mpSay(c0, 1, "\x15" "team?");
    chat = takeChat(w);
    CHECK(chat.size() == 3 && chat[0].second == "h \x15" "\x15" "Local^7: ^7\x15" "team?");
    CHECK(w.mpState().log.back().rfind("say;0;0;Local;", 0) == 0);

    // A spectator is not heard by players unless g_deadChat.
    w.mpSay(c2, 0, "\x15" "from the stands");
    chat = takeChat(w);
    CHECK(chat.size() == 1 && countFor(chat, c2) == 1);
    w.cvars["g_deadChat"] = "1";
    w.mpSay(c2, 0, "\x15" "again");
    CHECK(takeChat(w).size() == 3);
    w.cvars["g_deadChat"] = "0";

    // Team sides: put c0 / c1 on teams by their fields; team say reaches only the same team and is coloured.
    p0->obj->set("sessionteam", iw2::script::Value("axis"));
    p1->obj->set("sessionteam", iw2::script::Value("allies"));
    w.mpSay(c0, 1, "\x15" "axis only");
    chat = takeChat(w);
    CHECK(chat.size() == 1 && chat[0].first == c0 && chat[0].second == "i \x15" "\x15" "^9(\x14" "GAME_AXIS\x15" ")Local^7: ^5\x15" "axis only");
    CHECK(w.mpState().log.back().rfind("sayteam;0;0;Local;", 0) == 0);
    w.mpSay(c1, 0, "\x15" "allies");
    chat = takeChat(w);
    CHECK(!chat.empty() && chat[0].second == "h \x15" "\x15" "^8Second^7: ^7\x15" "allies");
    // Dead marker.
    p1->obj->set("sessionstate", iw2::script::Value("dead"));
    w.mpSay(c1, 0, "\x15" "ugh");
    chat = takeChat(w);
    CHECK(chat.size() == 2 && chat[0].first == c1 && chat[0].second == "h \x15" "\x15" "^8(\x14" "GAME_DEAD\x15" ")Second^7: ^7\x15" "ugh");
    CHECK(countFor(chat, c0) == 0);
    p1->obj->set("sessionstate", iw2::script::Value("playing"));

    // Quick messages (_quickmessages.gsc): dm sets level.QuickMessageToAll, so sayAll with the localized string (0x14
    // marker) reaches everybody; a second one within 2 s is ignored.
    run(w, 1);
    takeChat(w);
    w.mpMenuResponse(c0, "quickcommands", "1");
    run(w, 1);
    chat = takeChat(w);
    CHECK(chat.size() == 3 && chat[0].second == "h \x15" "\x15" "^9Local^7: ^7\x14" "QUICKMESSAGE_FOLLOW_ME");
    CHECK(p0->obj->get("headicon").toString() == "talkingicon");
    w.mpMenuResponse(c0, "quickresponses", "1");
    run(w, 1);
    CHECK(takeChat(w).empty());
    run(w, 45); // > 2 s
    w.mpMenuResponse(c0, "quickresponses", "1");
    run(w, 1);
    CHECK(takeChat(w).size() == 3);
    CHECK(w.mpState().clients[size_t(c0)].pingEndMs == 0); // QuickMessageToAll (dm): sayAll, no pingPlayer
    // Without QuickMessageToAll the message goes to the team and pings the speaker on the team's compasses
    // (_quickmessages.gsc:737-748): the flag for 3 s from the call.
    w.vm().level()->set("quickmessagetoall", iw2::script::Value(int32_t(0)));
    run(w, 45);
    takeChat(w);
    w.mpMenuResponse(c0, "quickcommands", "2");
    run(w, 1);
    CHECK(takeChat(w).size() == 1); // c0 alone on axis
    {
        const int64_t end = w.mpState().clients[size_t(c0)].pingEndMs;
        CHECK(end > w.timeMs() && end <= w.timeMs() + kMpPingMs);
        CHECK(mpPingFlag(end, w.timeMs()));
        run(w, 151); // > 3 s
        CHECK(!mpPingFlag(end, w.timeMs()));
    }
    w.vm().level()->set("quickmessagetoall", iw2::script::Value(int32_t(1)));
    // A spectator's quick message is ignored.
    w.mpMenuResponse(c2, "quickstatements", "1");
    run(w, 1);
    CHECK(takeChat(w).empty());

    // Polish letters (Windows-1250 single bytes, as in the localized strings and the fonts): typed, sent, delivered, drawn.
    {
        const std::string utf8 = "\xc4\x85\xc4\x99\xc5\x82\xc3\xb3\xc5\x9b\xc5\xbc\xc5\xba\xc4\x87\xc5\x84"
                                 "\xc4\x84\xc4\x98\xc5\x81\xc3\x93\xc5\x9a\xc5\xbb\xc5\xb9\xc4\x86\xc5\x83";
        const std::string cp = "\xb9\xea\xb3\xf3\x9c\xbf\x9f\xe6\xf1" "\xa5\xca\xa3\xd3\x8c\xaf\x8f\xc6\xd1";
        CHECK(iw2::util::codePageForLanguage("polish") == 1250);
        CHECK(iw2::util::utf8ToCodePage(utf8, 1250) == cp); // typing (UTF-8 from the keyboard to one byte each)
        CHECK(iw2::util::codePageToUtf8(cp, 1250) == utf8);  // and back
        CHECK(iw2::util::utf8ToCodePage("abc \xd0\x96 \xe4\xb8\xad", 1250) == "abc  ");  // characters not in the page are dropped
        CHECK(iw2::util::utf8ToCodePage("\xc3\xa4", 1252) == "\xe4");
        // Send: the client command carries the bytes unchanged (the server takes the rest of the line, worldgame.cpp).
        const std::string cmd = iw2::netgame::sayCommand(false, "Za" + cp + "!");
        CHECK(cmd == "say \x15" "Za" + cp + "!");
        const auto tok = std::vector<std::string>{"say", cmd.substr(4)};
        takeChat(w);
        w.mpSay(c1, 0, tok[1]);
        auto pl = takeChat(w);
        CHECK(pl.size() == 3 && countFor(pl, c1) == 1);
        CHECK(!pl.empty() && pl[0].second.find("Za" + cp + "!") != std::string::npos);
        // Receive: the client localizes (0x15 segments stay), cuts and adds it to the chat lines with the bytes intact.
        MpChatBuffer cb;
        if (!pl.empty()) {
            const std::string arg = pl[0].second.substr(2); // after "h "
            const auto none = [](const std::string&) -> const std::string* { return nullptr; };
            cb.add(iw2::game::mpChatReceived(iw2::game::localizeTextMessage(arg, none)), 1000, 8, 12000);
            const auto lines = cb.frame(1000, 8, 12000);
            CHECK(lines.size() == 1 && lines[0].text.find("Za" + cp + "!") != std::string::npos);
        }
        // A name with Polish letters: the user info keeps them, the chat line's name part loses them (0x44a8d0).
        CHECK(iw2::game::mpCleanName("Zo" "\xb3" "\xe6") == "Zo" "\xb3" "\xe6");
        CHECK(iw2::game::mpCleanString("Zo" "\xb3" "\xe6" "^1x") == "Zox");
        // Drawing: the polish fonts have a glyph for each of these bytes.
        for (const char* name : {"smallFont", "normalFont", "consoleFont"}) {
            auto d = vfs.read(std::string("fonts/polish/") + name);
            if (!d) d = vfs.read(std::string("Fonts/polish/") + name);
            CHECK(d.has_value());
            if (!d) continue;
            const auto font = iw2::assets::parseFont(*d);
            for (unsigned char c : cp) CHECK(font.find(c) != nullptr && font.find(c)->dx > 0);
        }
    }
    for (const auto& e : w.vm().errors()) std::cerr << "script error: " << e << "\n";
    CHECK(w.vm().errors().empty());

    if (failures) std::cerr << failures << " failures\n";
    return failures ? 1 : 0;
}
