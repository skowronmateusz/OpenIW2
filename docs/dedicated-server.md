# Running a dedicated server

`iw2server` is OpenIW2's multiplayer server without a window. It lives inside the app, next to the game:

```bash
/Applications/OpenIW2.app/Contents/MacOS/iw2server <path to main> mp_toujane tdm \
    --bots 6 --bot-skill 1 --maxclients 20 --weapons bolt,sniper,grenades --scorelimit 50
```

`<path to main>` is the `main` folder of your own copy of the game (the folder with the `iw_*.iwd` files). The server
loads the map, adds the bots, prints `iw2server: mp_toujane tdm on UDP 28960` and waits for players. Stop it with
Ctrl+C or the `quit` command.

There is no CD key check, no PunkBuster and no Activision master server: players find the server on the local
network or join it by address.

```
iw2server <main-dir> [<map> [<gametype>]] [options] [+command args ...]
```

Options go before the first `+command`; everything after a `+command` belongs to it.
Options on the command line win over `server.cfg`. A wrong option prints an error and the usage text and exits with
code 2, so nothing starts half configured.

## Options

| Option | Type | Default | Valid values |
|---|---|---|---|
| `<main-dir>` | folder | (required) | the `main` folder with the `.iwd` files |
| `<map>` | name | none | a map of the table below. Without a map, `+map_rotate` (or `+map <name>`) must load one |
| `<gametype>` | name | `dm` | `dm`, `tdm`, `sd`, `ctf`, `hq`. Only after a map |
| `--port N` | whole number | 28960 | 0..65535 (0 picks a free port). Also `+set net_port N` |
| `--maxclients N` | whole number | 8 | 1..64, as in the original game. Players and bots share these slots. Also `+set sv_maxclients N`; a change while a map runs waits for the next map, see [Player slots](#player-slots) |
| `--bots N` | whole number | 0 | 0..31. Added on every map, as many as the slots allow |
| `--bot-skill N` | whole number | 1 | 0..3, see [Bots](#bots) |
| `--weapons LIST` | list | everything allowed | `rifle`, `bolt`, `sniper`, `smg`, `mg`, `shotgun`, `grenades`, `all`, comma separated. See [Weapon classes](#weapon-classes) |
| `--scorelimit N` | whole number | 50 dm, 300 tdm, 10 sd, 5 ctf, 600 hq | 0..100000, 0 = no limit. See [Score and time limits](#score-and-time-limits) |
| `--timelimit MIN` | number | 30 (sd: 0) | 0..1440 minutes, decimals allowed (7.5), 0 = no limit |
| `--roundlimit N` | whole number | 0 | 0..1000, only for `sd`, 0 = no limit |
| `--cvar name=value` | text | none | sets a cvar before the first map. Can be repeated |
| `--seconds N` | whole number | run until quit | 0..31536000. Stops the server after N seconds |
| `--no-console` | flag | off | do not read commands from the terminal (for a server started by another program) |
| `--help` | flag | | prints the usage and exits |
| `+command args` | console command | none | run at start-up in order, for example `+exec server.cfg +map_rotate` |

The defaults for the limits are those of the game's own default configuration, which the server runs first.
Exit codes: 0 after `quit`, Ctrl+C or the end of `--seconds`; 1 when the port cannot be bound or no map could be
loaded; 2 for a wrong command line.

## Maps and gametypes

All 15 maps run in all five gametypes. A map named without a gametype starts as `dm`.

| Map | Name | Allies | Axis |
|---|---|---|---|
| `mp_breakout` | Villers-Bocage, France | British | German |
| `mp_brecourt` | Brecourt, France | American | German |
| `mp_burgundy` | Burgundy, France | American | German |
| `mp_carentan` | Carentan, France | American | German |
| `mp_dawnville` | St. Mere Eglise, France | American | German |
| `mp_decoy` | El Alamein, Egypt | British | German |
| `mp_downtown` | Moscow, Russia | Russian | German |
| `mp_farmhouse` | Beltot, France | American | German |
| `mp_harbor` | Rostov, Russia | Russian | German |
| `mp_leningrad` | Leningrad, Russia | Russian | German |
| `mp_matmata` | Matmata, Tunisia | British | German |
| `mp_railyard` | Stalingrad, Russia | Russian | German |
| `mp_rhine` | Wallendar, Germany | American | German |
| `mp_toujane` | Toujane, Tunisia | British | German |
| `mp_trainstation` | Caen, France | American | German |

| Gametype | Name | What is played |
|---|---|---|
| `dm` | Deathmatch | every player for themselves |
| `tdm` | Team Deathmatch | two teams, kills count for the team |
| `sd` | Search and Destroy | rounds, one life per round, the attackers plant a bomb, the defenders stop them |
| `ctf` | Capture the Flag | take the enemy flag to your own |
| `hq` | Headquarters | hold the radio that moves around the map |

## Score and time limits

A match ends when a limit is reached (then the next map of the rotation follows, or the same map again without a
rotation). `0` switches that limit off for every gametype.

| Gametype | What `--scorelimit` counts | Who wins on reaching it |
|---|---|---|
| `dm` | the kills of one player (a suicide or a self-inflicted death costs a point) | the first player to reach it |
| `tdm` | the kills of a team (a team kill takes a point from the killer, not from the team) | the first team to reach it |
| `sd` | the rounds a team has won | the first team to reach it |
| `ctf` | the flags a team has captured | the first team to reach it |
| `hq` | the seconds a team has held the radio (one point per second while the radio is held and the team has a player) | the first team to reach it |

- `--timelimit` is in minutes of play on the map. When it runs out the best player or team wins. In `sd` the time is
  added up over the rounds of the map and checked at the end of each round, so a round is never cut short.
- `--roundlimit` exists only in `sd`: the map ends after that many rounds have been played, whatever the score. It is
  refused for another gametype given on the command line and ignored for the other gametypes of a rotation.
- The limits apply to the gametype of every map the server loads, including the following maps of a rotation.
  For a mixed rotation put the limits of each gametype into `server.cfg` instead
  (`set scr_tdm_scorelimit 100`, `set scr_dm_timelimit 15`, ...; the cvar names are `scr_<gametype>_scorelimit`,
  `scr_<gametype>_timelimit` and `scr_sd_roundlimit`). Other settings of `sd` in the default configuration:
  `scr_sd_roundlength` (minutes per round), `scr_sd_graceperiod`, `scr_sd_bombtimer`.
- A value given with `--scorelimit` or `--timelimit` wins over `server.cfg`.

## Bots

Bots are an OpenIW2 addition: the original game has none. At most 31 bots are on a server at once, whatever
`--maxclients` is (1..64 as in the original). They count against `--maxclients`; a human who joins
needs a free slot, so keep a few free (`--maxclients 20 --bots 6`, or `--maxclients 64 --bots 31` for a big game). Bots obey the weapon list, play the objectives of
the gametype and use the navigation graph of the map.

| `--bot-skill` | Name | Notices and reacts in | Aim | Sight | Also |
|---|---|---|---|---|---|
| 0 | recruit | about 1 s | unsteady, slow to turn, hits about 1 shot in 9 | short | never takes cover |
| 1 | regular | about 0.7 s | fair, about 1 in 6 | medium | takes cover when badly hurt |
| 2 | hardened | about 0.5 s | good, about 1 in 4 | long | checks corners, reloads behind cover |
| 3 | veteran | about 0.3 s | steady and quick, about 1 in 3 | very long | checks corners, reloads behind cover |

The default is 1 (regular), on the command line and on the Bots & weapons page of the game's menu. Details of the
presets are in `docs/spec/mp-bots.md`.

Bots are made to play like people, not like machines:

- They see what a player's screen would show: nothing behind them or far to the side, and through a scope only what
  is in the scope. An enemy at the edge of the view or far away takes longer to notice. Gunfire and running steps
  tell them roughly where somebody is, and a hit roughly where it came from; they turn to look. Smoke hides you.
- Their aim moves like a hand on a mouse: it swings to the target, overshoots a little and settles, trails a running
  target, and is thrown off by recoil and by being hit. Their bullets go where they point, with the weapon's own
  spread; nothing decides in advance whether a shot hits.
- They reload under fire and when it is quiet, change to their other weapon when one is empty, hit with the rifle
  butt at arm's length, pick up better weapons and ammunition from the ground (walking to the weapon and pressing
  use, as you do), throw grenades and smoke, and get on the mounted machine guns that overlook the fight, leaving them
  when flanked or when nothing happens.
- Bots of one skill are not all alike: each has its own reaction, steadiness and boldness.
- They talk: in their nation's voices they warn of grenades, call "frag out", "reloading" and "cover me", confirm
  kills and report a man down. The cvar `bot_chatter` (read every frame) sets it: 0 none, 1 (the default) what the bots
  do and what comes at them, 2 also enemy call-outs with a compass direction. Chatter changes nothing in the game
  itself; spec in `docs/spec/mp-bots.md` ("Battle chatter").

**Navigation graph.** The first time a map is loaded with bots, the server generates the graph the bots walk on. That
takes between a few seconds and about 40 seconds depending on the map. It is made on a background thread: the server
keeps running and answering players, and the bots (from `--bots` or from a bot vote) join one per frame once the graph is
ready. A map change while it is being made does not wait for it; the thread finishes and writes the cache file. The graph is cached in `~/Library/Caches/openiw2/nav` (one `.nav` file per map and gametype family,
because the spawn points differ) and the next start takes about two seconds. Set `IW2_NAV_CACHE` to use another
folder; delete the folder to make the graphs again.

## Weapon classes

`--weapons` lists the weapon classes that players and bots may choose from the weapon menu. Without the option
everything is allowed. Exactly the listed classes are allowed, so `--weapons bolt,sniper,grenades` means
bolt-action rifles and sniper rifles, plus frag and smoke grenades, and nothing else. Pistols are given to everybody
whatever the list says. The list is not case sensitive; commas or spaces separate the classes.

| Class | Meaning | American | British | Russian | German |
|---|---|---|---|---|---|
| `rifle` | semi-automatic rifles | M1A1 Carbine, M1 Garand | M1 Garand | SVT-40 | G43 |
| `bolt` | bolt-action rifles without a scope | | Lee-Enfield | Mosin-Nagant | Kar98k |
| `sniper` | scoped rifles | Springfield | Lee-Enfield (scoped) | Mosin-Nagant (sniper) | Kar98k (sniper) |
| `smg` | submachine guns | Thompson, Grease Gun | Sten, Thompson | PPS-42, PPSh-41 | MP40 |
| `mg` | automatic rifles and light machine guns | BAR | Bren | | MP44 |
| `shotgun` | the shotgun | yes | yes | yes | yes |
| `grenades` | frag and smoke grenades | all | all | all | all |

(`smg` is what the game calls machine pistols; `mg` is what the Bots & weapons page calls automatic rifles / MG.)

A player of a nation needs at least one weapon to pick, otherwise they could not join the game. So a list is refused
(with a message, before the server starts) when

- it names no weapon class: `grenades` alone, `none`, or an empty list;
- it contains an unknown name; or
- a nation would have no weapon at all. The table shows where that can happen: the Americans have no `bolt` weapon
  and the Russians have no `mg` weapon, so `--weapons bolt` (nothing for the Americans) and `--weapons mg`
  (nothing for the Russians) are refused, naming the nation. `--weapons bolt,sniper,grenades` works for all four
  nations because every nation has a sniper rifle.

The Bots & weapons page of the game's menu follows the same rules: it has a Bolt-action rifles switch and does not
start a server with only grenades or with nothing allowed; it shows a message instead.

## server.cfg

`+exec server.cfg` reads the file from the main folder, the folder you pass as `<path to main>` (next to the `.iwd`
files): `<path to main>/server.cfg`. `exec` without an extension adds `.cfg`, and a file that is not found prints
`couldn't exec <file>` and the server goes on. The server always runs the game's own default configuration first, so a
setting in your file replaces the default.

A working example (`<path to main>/server.cfg`):

```
// Name shown in the server list
set sv_hostname "Toujane night"
// Remote console: without a password rcon is off
set rcon_password "change-me"
// Optional game password for players
set g_password ""
// The maps in order; the list starts over at the end
set sv_mapRotation "gametype tdm map mp_toujane map mp_carentan gametype dm map mp_leningrad"
set scr_friendlyfire 0
set scr_killcam 1
set scr_tdm_scorelimit 100
set scr_dm_timelimit 15
```

Start it with:

```bash
/Applications/OpenIW2.app/Contents/MacOS/iw2server <path to main> --maxclients 20 --bots 4 \
    --bot-skill 2 --weapons all +exec server.cfg +map_rotate
```

`+map_rotate` loads the first entry of `sv_mapRotation`, so no map is given on the command line. Options such as
`--bots` stay before the first `+command`.

- `sv_mapRotation` is a list of `gametype <name>` and `map <name>`; a `gametype` stays in force for the following
  maps. When a match ends the next entry loads; at the end of the list it starts over. Without a rotation the same
  map restarts.
- `sv_hostname` is the name in the server list (default `openiw2`). `g_password` protects the server;
  `sv_privateClients` and `sv_privatePassword` reserve slots for players who give that password.
- Only clients of the same OpenIW2 version (`MAJOR.MINOR.PATCH`) may join; others are refused with a message naming
  both versions. `sv_allowAnyVersion 1` admits any version (development). `getinfo` and `getstatus` report the server's
  version as `openiw2`.
- `rcon_password` enables remote console: a client sends `rcon <password> <command>` to the server's address and gets
  the output back. Wrong passwords get `Invalid password.`; replies are limited to two per second per address.
- Auto respawn is off by default (OpenIW2 default; the original's default_mp.cfg turns it on): after a death a player
  respawns by pressing Use. Set `scr_forcerespawn 1` (in `server.cfg`, `config_mp_server.cfg`, `+set scr_forcerespawn 1`
  or `--cvar scr_forcerespawn=1`) to enable automatic respawn.
- Set the cvars of the options in the file too if you like (`set sv_maxclients 20`), but the command-line options win.

## Player slots

`sv_maxclients` (`--maxclients`) is the number of player slots, 1..64 as in the original game; players and bots share
them, and in the team gametypes a team can have at most half of them. A value outside 1..64 is refused with
`'<value>' is not a valid value for dvar 'sv_maxclients'`.

- Given on the command line or in `server.cfg` it applies to the first map.
- Changed while a map runs (`set sv_maxclients 32` in the console or by rcon) it waits: the server prints
  `sv_maxclients will be changed upon restarting.` and keeps the old number until the next map loads (`map`,
  `map_rotate` or the next map of `sv_mapRotation`, or `map_restart`). `fast_restart` keeps the old number unless the
  gametype changed (it restarts in place then, without a map load), and so does the end of a match without a rotation (the same map starts again as a fast restart). `status` and the server list show the number in force.
- A smaller number never removes a connected player: the new number is raised to the highest slot in use + 1. The
  bots are added again after the players, as many as fit.

What 64 players cost, measured with OpenIW2 on an Apple Silicon Mac (mp_toujane, 63 bots, one player; measured before the 31-bot limit, so a server today reaches 64 slots only with players):

- Server CPU: about 7 ms per server frame (20 frames a second), 14 % of one core; with 19 bots about 2.5 ms. Memory
  about 260 MB.
- Snapshots: about 950 bytes on average for each player (60 a second), the largest few up to about 3.7 KB. A player on
  the local network gets every snapshot; an internet player needs a `rate` of about 60000 bytes a second for 60
  snapshots a second (the server allows up to 90000; OpenIW2's own client asks for 90000). With the original game's
  menu value of 25000 it gets about 26 a second. The upload of the server is the sum over the players: 63 internet
  players at 60 snapshots a second need about 3.6 MB/s (29 Mbit/s).

## Log file

`iw2server` inside the app (`/Applications/OpenIW2.app/Contents/MacOS/iw2server`) writes everything it prints to
`~/Library/Logs/OpenIW2/iw2server-<date>-<time>-<port>.log` as well, each line with the time since the start, and
prints `iw2server: log <path>` after its start line. Output to the terminal, a file or a pipe is unchanged. The
last 10 server logs are kept. rcon passwords, `*password*` cvar values and chat text are not written to the file. A
build from source writes a log only with `IW2_LOG=1` (or `--cvar iw2_log=1`); `IW2_LOG=0` turns it off,
`IW2_LOG_DIR=<folder>` puts it elsewhere. With the log on, the file also gets short `[ev]` lines (the map loads, map
restarts, connects and drops with their reason, the commands typed in the terminal or the server window and run
by rcon, a summary of the frame timing and command lag every 10 s); traces
such as `IW2_NET_TRACE=2` go to the trace recorder instead of the file. Details: [logging.md](logging.md).

## Console commands

The server reads commands from the terminal (unless `--no-console`), from `+command` arguments, from `server.cfg`
and from rcon.

| Command | What it does |
|---|---|
| `status` | the map and a table of players and bots (number, score, ping, name, address) |
| `map <name>` | loads a map with the current `g_gametype` (also `devmap`) |
| `map_rotate` | loads the next entry of `sv_mapRotation` |
| `map_restart` | loads the current map again, which applies a waiting `sv_maxclients` |
| `fast_restart` | restarts the running level in place: the players stay connected and play a new round, every entity is new and the scores start again; with a changed `g_gametype` it loads the map again |
| `kick <name>`, `kick all` | removes a player or bot by name (colour codes ignored, case insensitive) |
| `clientkick <number>` | removes the client with that number from `status` |
| `say <text>` | message to everybody, shown as `console: <text>` |
| `tell <number> <text>` | message to one player |
| `serverinfo` | the cvars the server publishes in its status |
| `dumpuser <name>` | the connection details a player sent |
| `addtestclient [N]` | adds N bots (up to the free slots and 31 bots in all; past that it prints a message) |
| `iw2_bots <N>` | sets the number of bots (0..31): bots are added or the newest removed at once, and the following maps start with N. See [Voting](#voting) |
| `iw2_botskill <N>` | sets the skill (0..3) of every bot on the server and of the bots added later |
| `iw2_weapons <list>` | sets the allowed weapon classes like `--weapons`, at once and for the following maps, e.g. `iw2_weapons bolt,sniper,grenades` or `iw2_weapons all` |
| `set <cvar> <value>` (also `seta`, `sets`) | sets a cvar, for example `set sv_hostname "New name"` |
| `<cvar>` | prints the cvar's value; `<cvar> <value>` sets it |
| `exec <file>` | runs a config file from the main folder |
| `dumptrace` | writes the last minute of the trace recorder (traces switched on with `IW2_NET_TRACE` and the like, or `traces.txt` in the log folder) to a file next to the log, see [logging.md](logging.md#trace-recorder) |
| `quit` | stops the server |

`status`, `map_restart`, `kick` and the like print `Server is not running.` before a map is loaded.
Changing `sv_hostname` takes effect at once; `sv_maxclients` waits for the next map ([Player slots](#player-slots)). The running match picks up a changed score or time limit and a
changed `scr_allow_<weapon>` within a few seconds; the weapon list (`iw2_weaponclasses`) and `g_gametype` are read
when a map loads, so they apply from the next map or `map_restart` (`iw2_weapons` sets the weapon list at once).

## Voting

Players can put a change to the vote from the game's menu (Esc, Call vote) or with the client command `callvote`;
everybody then votes with F1 (yes) or F2 (no). The rules are the original game's (details and evidence in
`docs/spec/mp-vote.md`).

| Cvar | Default | Meaning |
|---|---|---|
| `g_allowVote` | 1 | 0 turns voting off. The game's menus follow it (the Call vote entry is greyed) |
| `g_voteAbstainWeight` | 0.5 | 0..1: at the end of the vote time, the part of the players who did not vote that counts against the vote. 0: only the cast votes count; 1: everybody who did not vote counts as a no |
| `g_oldVoting` | 1 | 1: the server counts the votes. 0: the gametype scripts are notified instead and nothing is counted (the shipped gametypes do not handle that), so leave it at 1 |

How a vote goes:

- One vote at a time. It lasts 30 seconds. The caller counts as a yes.
- Spectators can neither call nor vote. Bots never vote and are not counted (an OpenIW2 rule), so the players decide
  among themselves, however many bots there are.
- It passes at once when more than half of the players said yes, and fails at once when half or more said no. At the
  end of the time it passes when the yes votes outnumber the no votes plus the weighted abstainers.
- A passed vote runs its console command 3 seconds later.

| `callvote ...` | Runs | |
|---|---|---|
| `map_restart` | `fast_restart` | a new round on the running map |
| `map_rotate` | `map_rotate` | the next map of `sv_mapRotation` |
| `map <map>` | `map <map>` | the map must exist on the server |
| `g_gametype <gametype>` | `g_gametype <gametype>; map_restart` | |
| `typemap <gametype> <map>` | `g_gametype <gametype>; map <map>` | a gametype or map that is already running is left out |
| `kick <name>`, `clientkick <number>` | `clientkick <number>` | |
| `tempBanUser <name>`, `tempBanClient <number>` | `tempBanClient <number>` | a kick here: OpenIW2 keeps no ban list. The game's Kick player menu uses this one |
| `bots <0..30>` | `iw2_bots <N>` | OpenIW2 addition. Refused when the number does not fit beside the players (`sv_maxclients`) |
| `botskill <0..3>` | `iw2_botskill <N>` | OpenIW2 addition |
| `weapon <class> <on\|off>` | `iw2_weapons <list>` | OpenIW2 addition: allows or forbids one class (`rifle`, `bolt`, `sniper`, `smg`, `mg`, `shotgun`, `grenades`); forbidding restarts the round |
| `weapons <preset>` | `iw2_weapons <list>` | OpenIW2 addition; restarts the round when it forbids a class. Presets: `all`, `nosnipers`, `rifles` (rifle, bolt, grenades), `smg` (smg, grenades), `nogrenades` |

A weapon vote is refused when the list it would make is not a valid weapon list ([Weapon classes](#weapon-classes)): no
weapon class left, or a nation without a weapon. A changed weapon list works like a changed `scr_allow_<weapon>`: the
weapon menus follow within a few seconds and a forbidden weapon cannot be chosen any more; grenades are given or not
from the next spawn. A vote that forbids a class that was allowed restarts the round in place (as `fast_restart`), so
nobody keeps a weapon that is now forbidden: every player comes back to the team and weapon menus, which list the new
set, and the bots choose again. A vote that only allows more weapons does not restart.

The first bots of a map need the map's navigation graph ([Bots](#bots)): when a bot vote adds bots to a map that was
loaded without any and has no cached graph, the graph is generated in the background and the bots join when it is done.

## Network

- The server listens on UDP port 28960 (change it with `--port`). It binds all interfaces, so it takes players from
  the local network and, with a port forward on your router, from the internet.
- The first time you run `iw2server`, macOS asks whether it may accept incoming network connections. Choose Allow;
  otherwise other computers cannot reach it. The choice can be changed later in System Settings, Network, Firewall.
- Players on the same network see the server in **Join game** of the multiplayer menu; the list refreshes with a LAN
  broadcast. Otherwise add the server under **Favorites** in that screen (a numeric address or a DNS name, the port can be left out
  when it is 28960), or start the client with the address, for example from Terminal
  `/Applications/OpenIW2.app/Contents/MacOS/OpenIW2 <path to main> +connect cod.example.com:28960`; the console
  command `connect` takes the same form.
  For a password-protected server set the password with the **Password** button of the join screen first; a wrong one shows an error.
- Start several servers on one computer with different `--port` values.
- A server computer on two networks at once (for example cable and Wi-Fi) answers from the interface its route to
  the player goes through. Players must connect to the server's address on that same network: if they use its other
  address, the server list still shows it, but joining times out, because the answers come from an address the game did
  not connect to.
- On Wi-Fi, see [Wi-Fi and AWDL](#wi-fi-and-awdl): a Mac's AirDrop and Handoff radio pauses make players stand
  and jump. A server on a cable avoids it.
- No CD key, no PunkBuster and no master server: the server is never listed on the internet, and nothing is
  reported anywhere.
- Spread check. The server compares where the random spread sent each player's bullets with how that player's view
  turned just before each shot. A modified game that cancels the spread by aiming against it, or by choosing its
  moments, shows up in that comparison after a few magazines; an ordinary player never does, whatever the
  connection. A found player is written to the server's output and log as `spread check: client <n> (<name>)
  flagged, ...`. `set sv_spreadCheck 2` also kicks the player; `set sv_spreadCheck 0` turns the check off; the
  default 1 only reports. It adds no delay and sends nothing extra to the players.

## Dedicated server from the menu

**Multiplayer > Start new server** with **Dedicated** set to LAN or Internet (both are the same here, there is no
master server) closes the game window and opens a server console window instead. The server runs with the chosen map,
gametype, settings, bots and weapon classes, without a player of its own.

- The window shows the server log and has a command line (`status`, `map <name>`, `map_rotate`, `kick <name>`,
  `say <text>`, `set <cvar> <value>`, `quit`, ...). Up and down arrows recall earlier commands; Page Up / Page Down
  and the mouse wheel scroll the log.
- Closing the window (or `quit`) stops the server and the app.
- rcon works once `rcon_password` is set, for example `set rcon_password <password>` in the window.
- The log also goes to the app's log file, `~/Library/Logs/OpenIW2/openiw2-<date>-<time>.log` (the file of that start);
  started from Terminal, it goes to the terminal too, which takes console commands as well.

## Wi-Fi and AWDL

Players who stand still and then jump forward are usually a Wi-Fi link that pauses. On a Mac, AWDL (AirDrop, Handoff,
Sidecar, Universal Control, AirPlay) takes the radio off your network's channel for about 90 ms roughly twice a second,
so every packet in that time is held back, even with a strong signal. A one-per-second `ping` does not show it.
Measured on one Mac: pings to the router every 20 ms peaked at 96 ms with AWDL on and at 14 ms with it off.

- Best: run the server on a cable.
- Turn off AirDrop and Handoff while you play.
- Set the router to channel 149, the channel AWDL uses, so the radio does not switch.
- Or turn AWDL off until the next restart: `sudo ifconfig awdl0 down` (`up` turns it back on; macOS may turn it on
  again by itself).

OpenIW2 also evens out such a bursty path on the client and the server, at the cost of a little more delay for the
player on that link (docs/spec/net.md section 10).
