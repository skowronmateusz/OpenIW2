# Multiplayer voting

Players of a multiplayer server can put a change to the vote: restart the map, go to the next map, load a map, change the
gametype, or remove a player. Evidence: VAs in the 1.3 Linux dedicated server (the game module, which the patch 1.3 MP
executable carries too) and in the patch 1.3 MP executable (the client side: commands, HUD, menus), the shipped menus and
gametype scripts cited as `file:line`. OpenIW2 additions are in the last sections and marked as such.

Implementation: `src/game/mpvote.{h,cpp}` (the rules), `src/game/mpvoteworld.cpp` (the world side), `src/netgame/worldgame.cpp`
(configstrings, the player-state bit), `src/net/svconsole.cpp`, `src/netgame/dedicated.cpp` and `apps/iw2view/client_*.cpp` (the
commands a passed vote runs; the client), `src/ui/mpvoteui.{h,cpp}` and `src/ui/mpserver.cpp` (menus, lists, HUD rows).
Tests: `mpvote` (rules), `mpvote_world` (a world with network clients), `svconsole` (the commands on the console),
`mpvotemenus` (menus, lists, HUD rows), `mpvote_e2e` (dedicated server with three network clients), `iw2viewvote_e2e`
(a server inside the game), `menuhide` (the entries are no longer hidden).

## Dvars

Registered by the game module (0x8108981, 0x8108b97, 0x8108bcb):

| Dvar | Type | Default | Meaning |
|---|---|---|---|
| `g_allowVote` | bool | 1 | voting is on |
| `g_oldVoting` | bool | 1 | the engine counts the votes; with 0 the gametype scripts are told instead (see "Script voting") |
| `g_voteAbstainWeight` | float 0..1 | 0.5 | at the end of the vote time, the part of the players who did not vote that counts against the vote |

The dedicated server's console knows the three with these defaults; the create-server screen's "allow voting" row
(`ui_mp/createserver.menu:1099`, the search-and-destroy settings page `ui_mp/settings_sw.menu:217`) edits `g_allowvote`
and shows the registered default while it is unset.

`ui_allowvote` is a mirror the gametype scripts keep: `_serversettings.gsc:17-22` copies `g_allowvote` into it at game init
(an empty `g_allowvote` becomes "1") and makes it a server-info dvar, and `_serversettings.gsc:54-59` copies a changed value
every 5 s. The client's in-game menu shows its vote entry enabled or greyed by it (`ui_mp/scriptmenus/ingame.menu:148-185`).

## Client commands

The game's client command dispatcher (0x8100e62) compares the first word without regard to case (0x80b7bf8). After `say`,
`say_team` and `score` it drops every other command of a client whose player state is in the intermission movement type
(pm_type 5, 0x8100f56), so nobody calls or casts a vote on the intermission screen (openiw2 reads it from the client's
`sessionstate`, whose value `intermission` is that movement type). `callvote` goes to 0x80ffbb2, `vote` to
0x8100960. Messages to the caller are the reliable print command `e "<text>"`; the text is a localization key, parameters
follow behind the byte 0x15. The server's flood protection (docs/spec/net.md section 4a) applies as to any client command:
a command that comes within 800 ms of the client's last one is dropped before the game sees it.

### callvote (0x80ffbb2)

Arguments 1..3 are read as up to 255 characters each. Checks in order; the first that fails answers and ends the command:

1. `g_allowVote` off: `GAME_VOTINGNOTENABLED`.
2. Only with `g_oldVoting` on:
   - a vote is running (the level's vote time is not 0): `GAME_VOTEALREADYINPROGRESS`;
   - the caller's call counter (client +0x2734) is above 2: `GAME_MAXVOTESCALLED`. Nothing in the 1.3 binary writes this
     counter, so the limit of three calls never trips; there is no other per-client limit and no cooldown;
   - the caller's team (client +0x274c) is spectator (3): `GAME_NOSPECTATORCALLVOTE`. Dead players of a team may call.
3. A `;` in any of the three arguments: `GAME_INVALIDVOTESTRING`.
4. With `g_oldVoting` off the scripts are notified (below) and the command ends.
5. Argument 1 must be one of `map_restart`, `map_rotate`, `typemap`, `map`, `g_gametype`, `kick`, `clientkick`,
   `tempBanUser`, `tempBanClient` (any case); otherwise `GAME_INVALIDVOTESTRING` and then `GAME_VOTECOMMANDSARE` with the
   literal list of the nine forms behind 0x15 (the string at 0x81590a0). openiw2's list names the forms its server
   takes, the nine and its own four, with its own names for the arguments.
6. When a passed vote still waits to be run (its run time is set), its command is run now and the wait ends.
7. The type's own checks build two texts: the **command** the server console runs when the vote passes, and the **display
   text** for the clients:

| Type | Checks | Command | Display text |
|---|---|---|---|
| `map_restart` | | `fast_restart` | `GAME_VOTE_MAPRESTART` |
| `map_rotate` | | `map_rotate` | `GAME_VOTE_NEXTMAP` |
| `map <m>` | the map file `maps/mp/<m>.d3dbsp` exists (0x8092302), else the literal print "the server doesn't have that map" | `map <m>` | `GAME_VOTE_MAP` 0x15 `<m>` |
| `g_gametype <g>` | `<g>` is a gametype of the server's list (0x81182ca), else `GAME_INVALIDGAMETYPE` | `g_gametype <g>; map_restart` | `GAME_VOTE_GAMETYPE` 0x14 `<display name of g>` |
| `typemap <g> <m>` | `<g>` as above; `<m>` exists as above; then a `<g>` equal to the running `g_gametype` and an `<m>` equal to the running `mapname` (any case) are dropped; both dropped: `GAME_TYPEMAP_NOCHANGE` | both left: `g_gametype <g>; map <m>`; only the map: `map <m>`; only the gametype: `g_gametype <g>; map_restart` | the gametype text, the map text, or both joined by 0x15 ` - ` 0x14 |
| `kick <name>`, `tempBanUser <name>` | the connected client (state 2) whose cleaned name (0x80b7e54: without `^` + digit colour codes and without characters outside 0x20..0x7e) equals `<name>` (any case); the last one in client order wins; none: `GAME_CLIENTNOTONSERVER` | `clientkick "<n>"` for `kick`, `tempBanClient "<n>"` for `tempBanUser` | `GAME_VOTE_KICK` 0x15 `(<n>)<name>` |
| `clientkick <n>`, `tempBanClient <n>` | `<n>` read as a number (a result of 0 counts only when the text is exactly `0`, the string at 0x81592dd), 0..63, connected; else `GAME_CLIENTNOTONSERVER` | as above by the first letter of the type (`t` / `T`: `tempBanClient`) | as above |

   The display name of a gametype is the name the server's gametype list holds for it (0x8118260), a localization key, hence
   the marker 0x14 in front of it; 0x15 marks literal text.
8. Everybody gets `GAME_CALLEDAVOTE` 0x15 `<caller's name>`. The vote time becomes the level time + 30000 ms, the counts
   yes 1 / no 0, every client's voted bit (player-state eFlags 0x100000) is cleared and the caller's set, and the four vote
   configstrings are written (below).

### vote (0x8100960)

With `g_oldVoting` on, in order: no vote running: `GAME_NOVOTEINPROGRESS`; the voted bit is set: `GAME_VOTEALREADYCAST`; the
team is spectator: `GAME_NOSPECTATORVOTE`. Otherwise the client gets `GAME_VOTECAST` and its voted bit is set.

The answer is read from argument 1 by three single-character tests (0x8100ad9..0x8100ae9): it is a yes when the first
character is `y`, or the second character is `Y` or `1`. Everything else is a no. So `vote yes` and `vote y` are yes;
`vote no`, `vote Yes`, `vote 1` and a bare `vote` are no. The count goes up and its configstring is written.

### Counting (0x8109adc, every server frame while `g_oldVoting` is on)

- A passed vote's command runs in the first frame whose level time is past the run time (pass time + 3000 ms). It is
  appended to the server's command buffer, so it runs like a line typed on the console.
- While a vote runs, with V = the voting clients, Y / N the counts:
  - before the vote time: it passes at once when Y >= V / 2 + 1 (integer division), fails at once when
    N > V - (V / 2 + 1), and otherwise goes on;
  - at the vote time: it passes when Y > N + ceil((V - Y - N) * `g_voteAbstainWeight`) (the right side cut to an
    integer), else it fails. The product is formed in the FPU from the integer and the float dvar and goes to the
    ceiling as a double (0x8109b7a..0x8109b88), so it is not rounded to a float first: with the weight 0.2 (stored a
    little above 1/5) five abstainers count as 2.
- Pass: everybody gets `GAME_VOTEPASSED` and the run time is set. Fail: `GAME_VOTEFAILED`. Either way the vote time is 0
  again and configstring 15 becomes the empty string (0x815a597); the other three keep their last values.
- V (0x81097e6) is the number of clients that are fully connected (state 2) and not on the spectator team. It is counted
  again whenever a client connects, begins, disconnects or changes its team field. openiw2 counts it when it is needed.

A new map or a restart starts the level's data from nothing: no vote runs, no command waits.

### Script voting (`g_oldVoting` 0)

`callvote` (after checks 1 and 3) notifies the caller's entity `call_vote` with the three arguments (0x8118562), `vote`
notifies `vote` with the text `yes` or `no` by the same character tests (0x81185aa); the engine does no counting. Four
built-in functions let a script fill the client's vote display: `setvotestring(text)` (0x8116e3a) writes configstring 16
and repeats 15, 17 and 18 from the level's own vote state, `setvotetime(time)` (0x8116ee2) writes 15 and repeats 17 and 18,
`setvoteyescount(n)` (0x8116f72) writes 17 and repeats 18, `setvotenocount(n)` (0x8116fdc) writes 18. The shipped
gametypes use none of this.

### What the commands do

The command of a passed vote is console text of the server (docs/spec/dedicated.md): `fast_restart` restarts the level in
place (docs/spec/mp.md "Fast restart"), `map_rotate` takes the next map of the rotation, `map <m>` loads a map,
`g_gametype <g>` sets the dvar so that the following `map_restart` or `map` starts that gametype, `clientkick "<n>"` drops
the client with `EXE_PLAYERKICKED`. `tempBanClient` is a kick in openiw2 (no ban list, docs/spec/dedicated.md). A server
that runs inside the game refuses to kick its own player and tells everybody `EXE_CANNOTKICKHOSTPLAYER` (MP 0x4521b3: the
client's address is the loopback type).

## Configstrings and the player-state bit

| Configstring | Content |
|---|---|
| 15 | the vote time (level time at which the vote ends) as a number; empty when no vote runs |
| 16 | the display text |
| 17 | the yes count |
| 18 | the no count |

Written at the call (0x81008a9..0x8100927), at each vote (0x8100afe, 0x8100b4b) and at the end (0x8109cc0). The voted bit
0x100000 of the player state's eFlags tells the client that it has voted; it survives a spawn (docs/spec/mp.md "Client
spawn") and the followed-view copy (docs/spec/mp-hud.md "What the killcam client draws").

## Client

- `callvote` and `vote` are command names the cgame registers without a handler of its own (MP 0x4c1d84, 0x4c1dd3: the
  entry's function field stays 0); their line goes to the server as a client command. TODO(spec): [the command executor's
  branch for an entry without a function was not read] that this registration alone forwards the line. The default
  keys are F1 `vote yes` and F2 `vote no` (`default_mp.cfg:61-62`).
- The cgame reads configstrings 15, 17 and 18 as numbers and 16 as text, at the gamestate (MP 0x4c0b00) and at each change
  (MP 0x4d0cda..0x4d0d1c). A changed display text first has every map file name of the client's arena list replaced by the
  arena's long name (MP 0x4d0b70 with 0x532d30: at each position, a case-insensitive prefix match in list order), then it
  is localized as a message of keys and literals (0x14 / 0x15). The gamestate's text is only localized; openiw2 replaces
  the map names there too. A level restart on the client clears the vote time (MP 0x4d0f85); in openiw2 the server's
  restart empties configstring 15, which clears it.
- HUD (MP 0x4cb5b0), drawn while the vote time is not 0, two rows of the text call (docs/spec/screen-placement.md) at
  x 8, baselines y 200 and 210, horizontal and vertical code 0 (the 4:3 box), scale 0.2083333 (10 / 48), style 3 (shadow),
  colour (1, 1, 0, 1):
  - row 1: `<CGAME_VOTE>(<seconds>):<display text>`, seconds = (vote time - client time) / 1000, not below 0;
  - row 2, voted bit clear: `<CGAME_YES>(<key>):<yes>, <CGAME_NO>(<key>):<no>`, where `<key>` is the name of the key bound
    to `vote yes` / `vote no` (0x5406b0), or that command text itself when no key is bound. TODO(spec): 0x5406b0 was
    not read; openiw2 shows a bound key as the key-binding rows of the options do (two keys joined by the localized "or");
  - row 2, voted bit set: `<CGAME_YES>:<yes>, <CGAME_NO>:<no>`.

### Menus (`ui_mp/scriptmenus/callvote.menu`)

The in-game menu's vote entry answers `callvote` (`ingame.menu:52`, `:164`); `_menus.gsc:134-139` closes the in-game menu
and opens `callvote`. The file defines four menus:

- `callvote` (`:13-178`): restart map and next map run `cmd callvote map_restart` / `map_rotate` (keys 1 and 2); change
  map, change gametype / map and kick player open `changemap`, `changegametype`, `kickplayer` (keys 3..5).
- `changemap` (`:180-281`): a list of `FEEDER_ALLMAPS` (4) and OK = `uiScript voteMap`.
- `changegametype` (`:283-404`): the `UI_NETGAMETYPE` (245) row, the same map list, OK = `uiScript voteTypeMap`.
- `kickplayer` (`:406-494`): a list of `FEEDER_PLAYER_LIST` (7), OK = `uiScript voteTempBan`.

uiScripts (MP 0x535364..0x535437, 0x535b87..0x535c1b); each runs a `callvote` line:

| uiScript | Line | Condition |
|---|---|---|
| `voteMap` | `callvote map <map of arena ui_currentNetMap>` | the index is an arena |
| `voteTypeMap` | `callvote typemap <name of gametype ui_netGametype> <map of arena ui_currentNetMap>` | none |
| `voteGame` | `callvote g_gametype <name of gametype ui_netGametype>` | none (no shipped menu uses it) |
| `voteKick` | `callvote kick "<name>"` | a row of the player list is selected (no shipped menu uses it) |
| `voteTempBan` | `callvote tempBanUser "<name>"` | a row of the player list is selected |

`FEEDER_PLAYER_LIST`: the list (MP 0x533020) holds, for every client number below `sv_maxclients` that the client knows a
name for (MP 0x415910: the client states of its newest snapshot), the name without colour codes (0x44a8d0; at most 31
characters) in client-number order, the own client included. It is
built again when the row count is asked and 3000 ms have passed since the last time (MP 0x5374fe). The text of any column
is the name (MP 0x5378db); selecting a row stores its index (MP 0x537c3d).

`FEEDER_ALLMAPS` and `UI_NETGAMETYPE` are the create-server screen's (docs/spec/mp-ui.md): the rows are the arenas marked
for the gametype `ui_netGametype`. The gametype row of `changegametype` names no item type, only its ownerdraw (`callvote.menu:333-353`). The item keyword
`ownerdraw` makes an item the ownerdraw type 8 (MP 0x544b50 stores the id and sets the type), and the item key handler
sends that type to the ownerdraw key handler (the type table at MP 0x53e117: type 8 -> 0x53c980 -> 0x533da0, where id
245 goes to 0x533b70). So a click on the row steps the gametype and marks its arenas, as on the create-server screen and
as the two ownerdraw rows of the server browser. The `UI_STARTMAPCINEMATIC` (255) item of `changemap` and
`changegametype` spans the whole menu (`callvote.menu:192-203`, `:295-305`) and lies under the gradient: openiw2 draws
the loading image of the selected map there, as the create-server screen's preview does in its own rect. TODO(spec):
[the draw routine of ownerdraw 255 was not read] that it draws the same image in these menus. The original marks them only in the create-server screen's `loadArenas` and when the
gametype row is clicked (the callers of MP 0x536320), so a client that never opened the create-server screen in this run
of the program finds the map lists of `changemap` and `changegametype` empty until it clicks the gametype row.
**openiw2 deviation:** opening one of the vote menus runs the selection steps of `loadArenas` first (the server's
`g_gametype` picks the gametype, its arenas are marked, the running map is selected when listed), so the lists are filled.

## OpenIW2 additions

Everything below is not in the original game. The nine original vote types behave exactly as above.

### Bots do not vote

A bot never calls a vote and never casts one, and bots are not counted among the voting clients V. Without this a server
with bots could not pass anything: with the default abstain weight one player among N bots would need 1 > ceil(N / 2).
A lone player with bots therefore passes his own vote at once (1 >= 1 / 2 + 1). The rule is the same for every vote type,
the bot votes below included.

### More vote types

Refusals are literal prints to the caller. The display text is literal English (marker 0x15), so any client shows it.

| Type | Checks | Command | Display text |
|---|---|---|---|
| `bots <n>` | `<n>` is a whole number 0..30; it differs from the number of bots now; it fits: `<n>` <= `sv_maxclients` - players (clients that are not bots) | `iw2_bots <n>` | `bots: <n>` |
| `botskill <n>` | a whole number 0..3 (docs/spec/mp-bots.md "Skill presets"); it differs from the current skill | `iw2_botskill <n>` | `bot skill: <n> (<preset name>)` |
| `weapon <class> <on\|off>` | `<class>` is `rifle`, `bolt`, `sniper`, `smg`, `mg`, `shotgun` or `grenades`; the second word is `on`, `1`, `allow` or `off`, `0`, `forbid`; the class is not already so; the list that results is a valid weapon list | `iw2_weapons <list>`, plus `; fast_restart` when a class is forbidden that is allowed now (below) | `allow <class>` / `forbid <class>` |
| `weapons <preset>` | a preset name; the list differs from the list now and is valid | `iw2_weapons <list>`, plus `; fast_restart` when a class is forbidden that is allowed now (below) | `weapons: <preset text>` |

Presets: `all` (everything; "all weapons"), `nosnipers` (everything but `sniper`; "no snipers"), `rifles` (`rifle`, `bolt`,
`grenades`; "rifles only"), `smg` (`smg`, `grenades`; "SMG only"), `nogrenades` (all six weapon classes, no grenades;
"no grenades").

The list now: a weapon class counts as allowed when at least one of its menu weapons has its `scr_allow_*` dvar not 0,
grenades when `scr_allow_fraggrenades` or `scr_allow_smokegrenades` is not 0. A valid list is what `--weapons` takes
(docs/dedicated-server.md "Weapon classes"): at least one weapon class, and every nation keeps a weapon.

Commands (server console, dedicated and in-game server; also usable by the operator):

- `iw2_bots <n>` (0..31): the number of bots to keep. Bots are removed (the newest first) or added until the number is
  reached or no slot is free (the bot limit and `sv_maxclients` hold): the dedicated server does it at once, as its
  `addtestclient`, a server inside the game one bot per server frame. The number is also what the following maps start
  with. The first bots of a map need its navigation graph (docs/spec/mp-bots.md "Cache file"): when the map has none
  cached, the server generates it at that moment and stands still for that time.
- `iw2_botskill <n>`: the skill preset of every bot on the server and of the bots added later.
- `iw2_weapons <list>`: sets `iw2_weaponclasses`, the grenade dvars and each menu weapon's `scr_allow_*` dvar at once.
  The gametype scripts do the rest as for any change of these dvars: the weapon menus follow within 5 s
  (`_weapons.gsc:223-228`), a forbidden weapon is refused at the next weapon choice, grenades are given or not from the
  next spawn (`_weapons.gsc:368-378`). On its own a player who already holds a weapon that is now forbidden would keep it
  until he chose again (the gametypes give `pers["weapon"]` to every spawn, e.g. `tdm.gsc:540-542`).
- Weapon votes that forbid something restart the round (openiw2). The command of a `weapon` or `weapons` vote is
  `iw2_weapons <list>` alone when the new list keeps every class that is allowed now (the vote only allows more, or swaps
  nothing out); when a class of the list now is missing from the new list, the vote's command is
  `iw2_weapons <list>; fast_restart`, which the server console runs in that order. The restart is the in-place
  `fast_restart` of docs/spec/mp.md "Fast restart", without persist: the clients stay connected, the level and every
  player's `pers` are built again, so each player comes back without a team and weapon and is led through the team and
  weapon menus of the gametype as after any restart (the connect path of a player without a team: serverinfo, team, then weapon menu). The menus then list the new set, a forbidden weapon
  is answered with `restricted` and the menu opens again (`tdm.gsc:1109-1121`), and the client dvars the connect sets again (`ui_allow_*`, which the weapon menus read, `_weapons.gsc:957-964`) replace the ones the client had from before the restart, so nobody keeps or can pick a forbidden
  weapon, and a player whose earlier choice is forbidden has no choice left to apply. A spectator cannot call a vote
  (`GAME_NOSPECTATORCALLVOTE`), which is the same after any restart until the player has joined again. Bots are connected
  again by the restart and answer the weapon menu at their next frame with an allowed weapon of their class preference, the
  menu's first allowed weapon when their class has none (docs/spec/mp-bots.md "Weapon classes"), so a bot never holds a
  forbidden weapon either. A vote that only allows more classes runs no restart: nobody loses anything.

### Menu entries

`callvote` gets two more entries in the look of the shipped ones, below "kick player": 6 bots, 7 weapons (keys 6 and 7).
They are appended to the parsed menu as copies of its first entry with their own text, place and script
(`voteext::addCallVoteEntries`, called by the menu parser for `callvote` of a file below `ui_mp/`); the game file is not
changed. The two menus below are openiw2's own menu text in the same look (the game's `ui/bars.menu` and gradient, the
title at 48 64, 24-high rows from 80 84, text size .35); their texts are the keys `IW2_VOTE_*` (English and Polish).

- `iw2_votebots`: the number of bots as a value row (click: one more, right click: one less, as every value row of the
  game's option pages; 0..30) with buttons -5 and +5 next to it and a vote button; below it the skill row (the four
  preset names) with its own vote button. Why not a list: the vote menus' list shows 11 rows, so 31 numbers would need
  scrolling to pick one value; the value row is a control the game's own pages use, shows the number at once and reaches
  any value in at most five clicks. On the server's own machine the rows start at the server's bot number and skill. uiScripts `iw2VoteBots` (`callvote bots <ui_iw2_vote_bots>`), `iw2VoteBotSkill`
  (`callvote botskill <ui_iw2_vote_botskill>`), `iw2VoteBotsMinus5` / `iw2VoteBotsPlus5` (the value changed by 5, kept in 0..30).
- `iw2_voteweapons`: one button per preset (`cmd callvote weapons <preset>`), then two value rows for a single class (the
  class; allow or forbid) and a vote button (`iw2VoteWeapon`: `callvote weapon <class> <on|off>`).
