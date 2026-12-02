# Multiplayer scoreboard

The scores list the MP client draws while `+scores` is held and during intermission. There is no menu file for it:
the client code draws it. Evidence: VAs in the patch 1.3 MP executable (client) and in the 1.3 Linux dedicated
server (server), the shipped `default_mp.cfg`, `maps/mp/gametypes/_scoreboard.gsc` and the localized strings
(`localizedstrings/cgame.str`). Implementation: `src/game/mpscoreboard.cpp` (order, command, parse, layout),
`World::mpScoresCommand` (`src/game/mpspectate.cpp`), iw2view (drawing), iw2server (the request).
Tests: `tests/test_mpspectate.cpp`.

## Request and server command

- The client asks with the client command `score`: when `+scores` goes down (0x4c14b0) and while the scoreboard is
  drawn (0x4dabf0), at most once every 2000 ms. A fresh `+scores` press also clears the client's list and the scroll
  position.
  The 2000 ms are level time, which starts again with every map (the client game starts anew), so the first
  scoreboard of a new map asks at once and shows nothing of the previous map's list. TODO(spec): the address where the
  client game clears its request time at a level start.
- The server answers with the reliable server command `b` (0x80fdf08):
  `b <count> <axis score> <allies score>` followed, for each listed client, by ` <client> <score> <ping> <deaths>
  <status icon>`. At most 64 clients, and the per-client part stops before it would pass 1024 bytes. A client that is
  still connecting gets the ping -1. The status icon is the index of the client's `statusicon` among the precached
  status icons (`precacheStatusIcon`, `dm.gsc:79-80`), 0 for none.
- Order (the sorted client list built at 0x81097e6, qsort with the compare at 0x810968e): connecting clients come
  last; after the others come the spectators (session team spectator), among themselves by client number; the rest by
  score, higher first, and on equal score by deaths, fewer first. Equal clients have no defined order (qsort); this
  port keeps the slot order.

## Client copy (0x4d02b0)

The count is capped at 64. The axis score and the allies score are kept for the team banners. For each row a client
number outside 0..63 becomes 0; a status icon 1..8 selects the icon material, anything else none. The row's team is
not in the command: it is read from the client's info (team number, docs/spec/mp-hud.md: 0 none, 1 axis, 2 allies,
3 spectator; a client slot not in use counts as 0). Per team the client counts the rows and averages their pings
(integer division; 0 when no rows or when the summed ping is not above 0).

The client info of a network game is the client state list of the snapshots (docs/spec/net.md), which holds every
connected client, also one whose entity is not in the snapshot (out of view, e.g. the listen host's own player); the
row client numbers are the server's. Implemented: iw2view reads the name and team of a row from that list
(`netgame::RemoteView::clientInfo`), and the title's gametype from the server info's `g_gametype`.

## Status icon (the dogtag of a dead player)

The engine has no "dead" field of its own for the list: the icon is the game script's `statusicon` of the client. The
gametypes (dm, tdm, sd, ctf, hq) precache `hud_status_dead` as status icon 1 and `hud_status_connecting` as icon 2
(`dm.gsc:79-80`, `tdm.gsc:79-80`, `sd.gsc:129-130`, `ctf.gsc:92-93`, `hq.gsc:123-124`), set `statusicon` to the dead icon
in the death callback together with session state "dead" (`dm.gsc:317`, `sd.gsc:569`), and clear it when the player
spawns (`dm.gsc:405`, `sd.gsc:723`) or becomes a spectator by team (`dm.gsc:461`). The icon therefore stays through
the whole wait: the killcam and the respawn delay of dm and tdm, and in sd the rest of the round (a dead player stays
dead until the round ends, the round start clears it by spawning). Spectators by team have none. Bots, the listen host
and network clients are all the same here: it is a per-client script field, read by the score command (above) for
every client slot in use, so the row of a dead player carries the index of the dead icon until it respawns.

The row code (0x4da210) draws the 13 x 13 icon in the first column from the material of the icon index. The client has
no script state: a network client learns the icon names only from the server's configstrings, where icon i (1..8) sits
at index 22 + i (precacheStatusIcon order). TODO(spec): the client address that registers them.

Server side (VAs in the 1.3 Linux dedicated server): `precacheStatusIcon` (0x81134dc) compares the name with config
strings 23..30; a name already there gets a console message only (no script error). Otherwise the first empty one of
them takes it; with all 8 in use it is the script error "Too many player status icons precached. Max allowed is 8".
Setting the `statusicon` field (lookup 0x81135d2, from 0x80f8169) maps the empty string to 0 and a precached name to
its 1-based index; any other name is the script error "Status icon '<name>' was not precached". openiw2 raises the
precache error; the field keeps the name and an unknown name scores as 0 (no field setter hook in the port), and the
duplicate's console message is not printed.

Implemented: `World::mpScoresCommand` (the index from the script field), `netgame::RemoteView::statusIconMaterial`
(the configstring lookup, used by iw2view for a network game instead of the local world's table, which is empty there:
the remote world runs no scripts, so a network client got no dogtag, in any gametype). Tests: `tests/test_mpdm.cpp`
(dead, killcam, respawn clears), `tests/test_mpnetdmview.cpp` (a network client's scores command and its material).

## Visibility

- `+scores` shows it, `-scores` hides it and stamps the release time; after the release it fades out over 100 ms.
  Nothing is drawn while `cl_paused` is set.
- During intermission (the local player state's pm_type 5) the 2D pass of the client draws only the scoreboard, at
  full alpha (0x4cbca0 -> 0x4cb810): no HUD, no crosshair, no script HUD elements. Before it, unless a fullScreen menu is
  open, the same function sends ESC to the UI three times, which closes the in-game menu (docs/spec/mp-ui.md "Escape at
  intermission"); the UI paints what is still open after the cgame pass, over the scoreboard.
- Scrolling (0x4c6b30, called by the key event handler at 0x40b9aa while a level runs, before the key's binding): on a
  key press while the scoreboard is shown (the flag that `+scores` sets and `-scores` clears, 0x4c14ec / 0x4c149e, and
  that the intermission draw sets, 0x4cb848), key numbers 0xce, 0xa4 and 0xb8 (MWHEELUP, PGUP, KP_PGUP of the key-name
  table at 0x59a0e0) move the first drawn line up by `cg_scoreboardScrollStep` lines when it is above 0, not below 0;
  0xcd, 0xa3 and 0xbe (MWHEELDOWN, PGDN, KP_PGDN) move it down by the step (0x4dacd0) when the last drawn list had a
  line that did not fit (the flag the banner and row code set, cleared at the list start 0x4da99b), at most to the row
  count of the last scores command minus one. Either way the key is taken and its binding does not run; other keys
  and releases go on as usual. The list then pulls a position past the last line back (below). With 64 clients
  (fewer than 30 rows fit) this is the only way to see the rest. Implemented: `game::mpScoreboardScrollKey`, called by
  iw2view for key presses and the wheel (tests/test_mpspectate.cpp).

Dvars (registered at 0x4bee8e..0x4bef7b): `cg_scoreboardScrollStep` 3 (1..8), `cg_scoreboardBannerHeight` 24 (1..100),
`cg_scoreboardItemHeight` 18 (1..100; the drawing code uses a fixed row height of 12 and does not read it).

## Layout

All positions are in the 640x480 screen; text positions are baselines. White means (1, 1, 1) with the scoreboard alpha.

Frame (0x4d95a0):
- backdrop: rectangle (120, 22, 400 x 430), black with alpha x 0.8;
- six lines, white with alpha x 0.1 (rectangles of 0x4d8e10): (123, 25, 394 x 2), (123, 447, 394 x 2),
  (123, 27, 2 x 420), (515, 27, 2 x 420), (125, 51, 390 x 1), (125, 432, 390 x 1);
- header left (0x4d8fa0): the gametype's display name (the localized name from `maps/mp/gametypes/<g_gametype>.txt`)
  at x 129, scale 0.41, baseline 51 - (24 - text height) / 2;
- header right (0x4d90b0): the map name, right-aligned so that it ends 4 units before x 511. Its scale starts at 0.41
  and drops by 0.025 while the two header texts measured at that scale, plus 4, are wider than 386 (not below 0.075).
  the map name is looked up by 0x532cd0: the `longname` of the `mp/*.arena` block whose `map` matches (compared without case), else the
  name itself (the same as the server browser, docs/spec/mp-ui.md);
- footer (0x4d9360): the server's host name at x 129 and on the right the server address (`ip:port`) or the
  localized `CGAME_LISTENSERVER` for a listen server, the same 386 rule with scales from 0.2 down in steps of 0.01,
  baseline 447 - (14 - text height) / 2.

List (0x4da980):
- The objective text (`cg_objectiveText`, 0x4d95f0) starts the list at y 52 when present: 4 units down, then lines
  wrapped at 374 units with scale 0.24, 12 units each (baseline + 10.08), and a white separator line (alpha x 0.1)
  at (125, y + 2, 390 x 1); the list continues 3 units below it.
- The needed height (0x4d9d60) is 10, plus two banners and 8 when the axis or allies have rows, plus banner + 4 for
  the team "none" and for the spectators, plus 12 per row. When it does not fit above y 432 the list width is 374 and
  a scroll bar is drawn; otherwise the width is 382.
- Column headers (0x4d9c10): 4 units below, scale 0.3, baseline + 11.76, the block is 14 high.
- Columns (table 0x59e628), from x 129, each a fraction of the list width: status icon 0.05, voice 0.05, name 0.47,
  score 0.13 (`CGAME_SB_SCORE`, right-aligned), deaths 0.13 (`CGAME_SB_DEATHS`, right-aligned), ping 0.17
  (`CGAME_SB_PING`, right-aligned). Right-aligned texts end at the column's right edge.
- Blocks: when the axis or allies have rows, the team with the higher score first (axis on top when its score is
  higher, allies when theirs is); on equal scores the block order of the previous frame stays (initially allies
  first, 0x5ddad0). Each block is its banner and its rows; 4 units between the two team blocks and after them. Then
  the team "none" (DM players) and last the spectators.
- Lines and the scroll position: banners and rows count as lines. Lines before the scroll position are counted and
  not drawn (and take no space); a line that would end below y 432 ends the list. After drawing, a scroll position
  past the last line is pulled back to it.

Banner (0x4d9ec0), `cg_scoreboardBannerHeight` high, the list width wide at x 129, white, material from the dvar
`g_ScoresBanner_None` / `_Axis` / `_Allies` / `_Spectators` (client defaults `mpflag_none`, `mpflag_german`,
`mpflag_american`, `mpflag_spectator`; `_scoreboard.gsc:9-34` sets them per map). Text at x 133, baseline
y + height x 0.84, scale 0.32, in the team colour (docs/spec/mp-hud.md, white for none and spectators):
- team none: the player count only, `CGAME_SB_PLAYER` for one row, else `CGAME_SB_PLAYERS` (`&&1` = the count);
- axis / allies: the team name (localized value of `g_TeamName_Axis` / `g_TeamName_Allies`) and the count in brackets;
  in the score column the team score and in the ping column the team's average ping, right-aligned, same scale;
- spectators: `CGAME_SPECTATORS` and the count in brackets.

Row (0x4da210), 12 high:
- the local client's row has a white rectangle with alpha x 0.2 behind it; otherwise every second row of a block
  (the second, fourth, ...) has the `black` material with alpha x 0.15;
- status icon: 13 x 13 at the column's left, white;
- voice: `voice_on` / `voice_off` 13 x 13 while the client talks or is muted. TODO(spec): no voice chat in this port;
- name, score, deaths, ping as text at scale 0.22, baseline + 10.08; a text wider than its column is shrunk in steps of
  0.02 until it fits, and below 0.16 it loses the shadow. Spectators show no score and no deaths.

Scroll bar (0x4da770): a track at x 505 from the list top down to y 431 (8 wide, `black`, alpha x 0.5); a thumb at
x 506, 6 wide, white with alpha x 0.25, its top and length proportional to the scroll position and the drawn lines
over all lines; with lines above, `hudscoreboardscroll_uparrow` (521, top) and `hudscoreboardscroll_upkey`
(521, top + 18); with lines below, `hudscoreboardscroll_downkey` (521, 397) and `hudscoreboardscroll_downarrow`
(521, 415), all 16 x 16.

The text height of the header baselines is the font's pixel height times the normalised scale, truncated (0x68a318, 0x68a310, 0x57f114:
docs/spec/screen-placement.md), and the font is chosen by scale times the window scale against ui_smallFont / ui_bigFont /
ui_extraBigFont (0.25 / 0.4 / 0.55). TODO(spec): the colour of the black backdrop's material.
