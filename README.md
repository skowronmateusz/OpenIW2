<p align="center">
  <img src="logo.png" alt="OpenIW2" width="720">
</p>

# OpenIW2

A native macOS engine (Apple Silicon, C++20, SDL3, Metal) that plays **Call of Duty 2**, campaign and multiplayer, from
the game files of **your own retail copy**. It is a clean-room reimplementation, written from scratch without the
original source code: the original's behavior was written down as specs, and the code was then implemented from those
specs. **OpenIW2 includes no game data**; you need your own copy of the game.

> **Status: playable, under active development.** The single-player campaign can be played from start to finish (all
> missions, objectives, saves and difficulty levels). Multiplayer runs all five gametypes on all 15 maps, with bots, a
> listen server and a dedicated server. Some details still differ from the original, see [Status](#status).
> Bug reports are welcome in [Issues](../../issues).

## What OpenIW2 adds

Extras on top of the original game. The original's look and single-player rules stay the default.

- **Bots for multiplayer.** The original has only test clients that stand still. OpenIW2's bots navigate every map,
  play the gametype's objectives, see and hear like a player, take cover, use grenades and mounted machine guns, and
  speak in their nation's voices (grenade warnings, "frag out", "cover me", kill confirmations; `bot_chatter` 0 turns it
  off). Up to 31 bots, four skill levels.
- **Server control.** Choose which weapon classes are allowed, in the menu or with `iw2server --weapons`; players can
  vote for the number of bots, their skill and the allowed weapon classes. A **chat history** window shows earlier chat
  lines while you type.
- **Enhanced graphics** (experimental, off by default): shadows of moving objects, ambient occlusion, reflections,
  bloom, auto exposure, HDR output, MetalFX upscaling and, on newer Macs, ray tracing, with quality presets.
- **Small options** in **Options > OpenIW2**: a hit marker, a frame counter, and single-player cheat keys (fullbright,
  god mode, noclip).
- **A Mac app**: a folder picker that checks your game files, logs for bug reports, and an optional check for a newer
  release.

## Status

| Area | State |
|---|---|
| Single player | The whole campaign: all missions, objectives, saves, difficulty levels, cutscenes |
| Multiplayer | Five gametypes on all 15 maps, up to 64 players, killcam, scoreboard, voting, listen and dedicated servers (a console window from the menu, or `iw2server` without a window), LAN and internet play by address |
| Graphics, audio, menus | Maps, models, animation, lighting, water, fog, effects, music and sound, the original menus |

**Different on purpose:** no CD key check, no PunkBuster and no Activision master server (servers are found on the
local network or by address); a server admits only players with the same OpenIW2 version; menu options that do nothing
here are hidden; anti-aliasing defaults to 4x.

**Still different or missing:** voice chat and mods; most of the original's environment reverb; the original's soft
shadows under moving objects (Enhanced graphics draws shadows of its own); some effect details; a few details of the AI,
such as how a gunner sights its target. Open points in the specs are marked `TODO(spec)`.

## Play

**You need** a Mac with Apple Silicon (M1 or newer) and macOS 14 or later, and your own **Call of Duty 2** for PC,
updated to **patch 1.3**. OpenIW2 never includes the game data and does not help you obtain it. Copy the game's `main`
folder (about 3.4 GB) to your Mac, for example into Documents. On Windows it is in the install folder, usually
`C:\Program Files\Activision\Call of Duty 2\main`.

**Install.** Download `OpenIW2-<version>.dmg` from [Releases](../../releases), open it and drag **OpenIW2** into
**Applications**. The app is not notarized, so macOS blocks it at first. Once per downloaded version, run this in
Terminal:

```bash
sudo xattr -r -d com.apple.quarantine /Applications/OpenIW2.app
```

**Start.** Open **OpenIW2**.

- On the first start it explains what it needs and opens a folder picker: choose your `main` folder.
- It checks the folder before using it: `iw_00.iwd` to `iw_15.iwd` and one complete set of
  `localized_<language>_iw00.iwd` to `iw10.iwd` must be there. If files are missing, it lists them and lets you choose
  another folder or quit. Only the file names are checked, not their contents.
- It remembers the folder, so you pick it only once. The start-up movies play (you can skip them, except the legal
  notice), then the main menu opens, with the OpenIW2 version in its bottom right corner. Your `main` folder is only
  read, never changed. The game's language follows the localized files in it.
- After the start, the app checks in the background whether a newer release exists on GitHub (one request to the public
  releases page, no personal data, nothing when you are offline). If there is one, the main menu offers **Download**
  or **Cancel**; you can turn the check off under **Options > OpenIW2**.

Profiles and saved games are in `~/Library/Application Support/OpenIW2/OpenIW2/`, screenshots (`F12`) in its
`screenshots` folder and logs in `~/Library/Logs/OpenIW2/`. More about settings, enhanced graphics and the options that
differ: [docs/playing.md](docs/playing.md).

**Multiplayer.** Choose **Multiplayer** in the main menu. **Start new server** sets the gametype, map, bots and allowed
weapons; **Join game** lists servers on your network, and **Favorites** takes an IP address or DNS name (port 28960).
Details, voting and firewall notes: [docs/multiplayer.md](docs/multiplayer.md).

A server without a window is inside the app:

```bash
/Applications/OpenIW2.app/Contents/MacOS/iw2server ~/Documents/main mp_toujane tdm --bots 6 --maxclients 20
```

All options, maps, `server.cfg`, rcon and the map rotation: [docs/dedicated-server.md](docs/dedicated-server.md).

### Reporting a bug

Open an [issue](../../issues) with what happened and what you expected, the map and roughly where, steps to reproduce,
and the newest log from **Options > OpenIW2 > Open log folder** (after a crash, also the newest `OpenIW2-*.ips` from
`~/Library/Logs/DiagnosticReports/`). The log holds your OpenIW2 and macOS versions and Mac model, but not your user
name, passwords or chat text. Details: [docs/logging.md](docs/logging.md).

## Build from source

Needs macOS 14+ on Apple Silicon, Xcode command line tools, CMake 3.25+, Ninja, and SDL3 (`brew install sdl3`; without
it only the command-line tools and tests are built). You also need your `main` folder (patch 1.3).

```bash
cmake -S . -B build -G Ninja
cmake --build build
IW2_MAIN=/path/to/main ctest --test-dir build --output-on-failure
```

Tests that need game data find the `main` folder through `IW2_MAIN` or `-DIW2_TEST_MAIN=/path/to/main`; without it they
are not registered. The enhanced renderer's MetalFX and ray tracing need SDL 3.4.20 with a small patch that exposes the
native Metal objects ([tools/sdl/README.md](tools/sdl/README.md) has the build steps); point CMake at it with
`-DSDL3_DIR=/path/to/sdl-prefix/lib/cmake/SDL3`. The release app is built that way. With Homebrew's SDL those features
are left out and everything else works the same.

Run the game from the build folder:

```bash
./build/iw2view /path/to/main --menu        # main menu
./build/iw2view /path/to/main moscow        # one level directly
```

The cheat keys need `--cvar sv_cheats=1` here. Command-line tools (`iw2game`, `iw2fs`, `iw2asset`, `iw2script`,
`iw2roq`, `iw2server`, `iw2netclient`, `iw2netinfo`) are built too. Debug switches:
[docs/debug-flags.md](docs/debug-flags.md).

## Documentation

[Playing](docs/playing.md) | [Multiplayer](docs/multiplayer.md) | [Dedicated server](docs/dedicated-server.md) |
[Enhanced graphics](docs/render-enhanced.md) | [Logs](docs/logging.md) | [Debug switches](docs/debug-flags.md) |
[Specs of the original's behavior](docs/spec) | [Method](docs/reverse-engineering.md)

## How it was built

I built OpenIW2 by directing AI coding agents in [Claude Code](https://claude.com/claude-code) (Claude from Anthropic,
GLM from Z.ai). An agent writes the original's behavior into a spec, then the code is written from the spec, with a test
for every behavior. Method: [docs/reverse-engineering.md](docs/reverse-engineering.md). Thanks to the authors of
[REA](https://github.com/morluto/rea), Ghidra and [LEANN](https://github.com/yichuan-w/LEANN).

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). In short: no game files, no copied code, spec first.

## License and legal

- **License:** GNU General Public License, version 2 or (at your option) any later version; see [LICENSE](LICENSE). Game
  data is not covered. The software comes **without any warranty** (license sections 11 and 12).
- **No game data.** This repository contains original engine code, tests and specs only: no game files, scripts, text,
  disassembly or decompiled code. The project does not distribute game files, help you obtain them or bypass copy
  protection. The specs in [`docs/spec/`](docs/spec) describe behavior in my own words and cite addresses in the
  original binaries as evidence; they contain no copied code.
- **Trademarks.** Call of Duty is a registered trademark of Activision Publishing, Inc. Infinity Ward is a trademark of
  Activision Publishing, Inc. OpenIW2 is an independent project, **not affiliated with, endorsed by or sponsored by**
  Activision or Infinity Ward. The names only say which game this engine is compatible with.
