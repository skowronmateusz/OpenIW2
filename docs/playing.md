# Playing OpenIW2

Reference for players: the game folder, where files go, the OpenIW2 settings page and the options that differ from the
original. The short version is in the [README](../README.md#play). Multiplayer has its own page:
[multiplayer.md](multiplayer.md).

## The game folder

OpenIW2 needs the `main` folder of your own Call of Duty 2 (PC), updated to patch 1.3. The app only reads it and never
changes it; OpenIW2 includes no game data.

On the first start the app explains what it needs and opens a folder picker. It checks the folder you pick before it
uses it:

- `iw_00.iwd` to `iw_15.iwd` must all be there, and
- at least one language must be complete: `localized_<language>_iw00.iwd` to `localized_<language>_iw10.iwd`.

File names are compared without regard to case, so files copied from Windows are fine. The check looks at which files
exist; it does not look inside them. If something is missing, the app lists the missing files (the first 20) and offers
**Choose Another Folder** or **Quit**. A folder that passes is remembered in `settings.cfg` in the preferences folder
(below), so you pick it only once. Each start then plays the start-up movies (you can skip them, except the legal
notice) and opens the main menu. If the remembered folder is no longer complete, you get the same list. A complete `main` folder placed in the preferences folder is found too.

The game's language is the first complete localized set in name order.

## Files and folders

| What | Where |
|---|---|
| Profiles, saved games, `settings.cfg` | `~/Library/Application Support/OpenIW2/OpenIW2/` |
| Screenshots (`F12`) | `~/Library/Application Support/OpenIW2/OpenIW2/screenshots/` |
| Logs, one file per start, `openiw2-<date>-<time>.log`, the last 10 kept (**Options > OpenIW2 > Open log folder**) | `~/Library/Logs/OpenIW2/` |
| Bot navigation graphs (a cache; delete it to make them again) | `~/Library/Caches/openiw2/nav` |

What a log holds and how to read it: [logging.md](logging.md).

## Updates

After the start, OpenIW2 checks in the background whether a newer release exists on GitHub. It is one request to the
public releases page of the project; it sends no personal data, and nothing is sent when you are offline or the check
fails. If there is a newer release, the main menu shows "New version X.Y.Z is available" with **Download** (opens the
releases page in your browser) and **Cancel**. The dialog never appears during a match, and Cancel remembers nothing: it
appears again at the next start for as long as a newer version exists. The app never installs anything by itself.

Turn the automatic check off, or check by hand, under **Options > OpenIW2**.

## OpenIW2 settings

**Options > OpenIW2** (also in the multiplayer options) has settings the original game does not have. They are saved in
your profile.

| Setting | What it does |
|---|---|
| Hit marker | Shows a small X at the crosshair when you hit an enemy. Off by default. "Red on kill" turns it red on a kill. |
| Show FPS | Frame counter in the top right corner. |
| Cheats | Single player only. Turns on cheats for the mission and shows three key rows: fullbright (default `L`), god mode (`F10`) and noclip (`N`), all rebindable there. Never works in multiplayer. |
| Open log folder | Opens the folder with the logs in Finder (for a bug report). |
| Enhanced graphics | Opens the Enhanced graphics page (below). |
| Check for updates at start | On by default. Whether the start looks for a newer version (see Updates above). |
| Check for updates | Checks now and shows the new-version dialog, "You have the latest version", or the reason the check failed. During a match the answer waits until you are back at the menu. |
| Project website | Opens the project page, https://github.com/skowronmateusz/OpenIW2, in your browser. |

## Enhanced graphics

**Options > OpenIW2 > Enhanced graphics** is a modern lighting mode. It is off by default, so the game looks as it did
originally. It is experimental: it may cause visual glitches and bugs (the page says so too). It has been tested only on
an Apple M4 Pro; on M1, M2 and M3 Macs it may look or perform differently. The master switch applies at the next start of
the game.

With it on, the page shows a quality choice (Low, Medium, High, Ultra, Custom) and one row per effect:

- shadows of moving objects, sharp world shadows, ambient occlusion, contact shadows, the player's own shadow, shadows of
  flashes and lamps;
- temporal anti-aliasing, and MetalFX anti-aliasing and upscaling with a render resolution and a dynamic resolution that
  lowers it when a frame takes too long; a 3D resolution below the window's (the world is drawn smaller and stretched,
  the HUD and menus stay sharp);
- highlights and reflections, screen reflections on water and metal, lamp highlights, room reflections;
- sun shafts, bloom, auto exposure, a "Period film" colour grade, motion blur, depth of field when aiming, HDR output on
  displays that support it;
- ray-traced reflections, shadows and contact occlusion of moving objects, ray-traced shadows of muzzle flashes and
  explosions, and ray-traced global illumination. These rows appear only on Macs and builds that have ray tracing;
  Ultra is High plus ray-traced global illumination, and equals High elsewhere.

Picking Low, Medium, High or Ultra sets every quality row to that preset's values; changing one by hand switches the
quality choice to Custom and keeps the other rows as they are. Colour grade, motion blur, depth of field and HDR output
are your own choice and no preset changes them. A profile from an earlier version keeps its look. Changes apply at once,
except the master switch and HDR output. The full description, with the presets' values and the cost of each effect, is in
[render-enhanced.md](render-enhanced.md).

## Options that differ from the original

Hidden because they do nothing here: texture filter (always anisotropic), renderer, SLI, shadows, aspect ratio, sound
quality, sound card, the console, and the multiplayer connection speed. The multiplayer menu entries for the CD key,
PunkBuster, the original's automatic update, voice chat, muting players and mods are hidden too, because nothing stands
behind them here.

- **Sync every frame** is on by default.
- **Anti-aliasing** defaults to 4x and applies at the next start. With Enhanced graphics and its temporal anti-aliasing
  on, the game draws one sample instead (the temporal filter smooths the edges).
- **Video mode** and **refresh rate** do nothing. Resize the window instead.
