#!/bin/sh
# Leaving a single-player level with the enhanced renderer and its ray tracing on, end to end (docs/spec/mp-ui.md "From the
# single-player menu", docs/render-enhanced.md "Level changes"). The renderer keeps item lists between frames (the objects only
# the ray tracing sees, the player's shadow body); they pointed into the models of the level's scene after it was released, and the
# first main-menu frame read them (a crash in the ray tracing scene preparation). Freed memory is scribbled (MallocScribble), so a
# read of it is more likely to crash than to pass by luck, and the renderer reports lists still filled on a frame without a level
# ("items of a released level kept"), which fails the test whether or not the read crashed. Checks:
#   1. a running single-player game, then Multiplayer from the menu (uiScript startMultiplayer, after the popup's warning): the game
#      ends, the multiplayer menu set loads, a few menu frames are drawn and the process ends normally;
#   2. the popup opened over the paused game and closed with ESC (its No): the game goes on, nothing switches;
#   3. the same game left with the console command disconnect (the in-game Quit): a few main-menu frames, a normal end.
#   iw2view_sp2mp.sh <iw2view> <main-dir> <map>
set -u
VIEW=$1 MAIN=$2 MAP=$3
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
fail() { echo "FAIL: $*"; for f in "$TMP"/*.out; do echo "--- $f"; grep -v '^\[script\]' "$f" | tail -30; done; exit 1; }
COMMON="--no-audio --no-intro --size 640x360 --cvar r_enhanced=1 --cvar r_enhPreset=3 --cvar r_enhRTGI=1 --cvar r_enhPlayerShadow=1"
PLAY=wait,wait,wait,wait,wait,wait
run() { # run <name> <keys>
  mkdir -p "$TMP/home-$1"
  # shellcheck disable=SC2086
  env MallocScribble=1 IW2_HOME="$TMP/home-$1" IW2_MENU_KEY_MS=1500 IW2_MENU_KEYS="$2" "$VIEW" "$MAIN" "$MAP" $COMMON >"$TMP/$1.out" 2>&1 \
    || fail "$1: iw2view exited with $?"
  grep -q "fatal" "$TMP/$1.out" && fail "$1: a fatal error was logged"
  grep -q "items of a released level" "$TMP/$1.out" && fail "$1: the renderer kept items of the released level"
  return 0
}

run tomp "$PLAY,uiscript:startMultiplayer,wait,wait,wait,quit"
grep -q "^multiplayer: the single player game ends" "$TMP/tomp.out" || fail "tomp: the game did not end"
grep -q "client state (disconnect)" "$TMP/tomp.out" || fail "tomp: no disconnect"
grep -q "music_mainmenu_mp" "$TMP/tomp.out" || fail "tomp: the multiplayer menus did not load"
# a level with the ray tracing scene built, so the lists were filled
grep -q "^ray tracing scene: [1-9]" "$TMP/tomp.out" || fail "tomp: no ray tracing scene (needs a ray tracing GPU)"

run cancel "$PLAY,pause,open:multi_popmenu,esc,esc,wait,quit"
grep -q "client state (disconnect)" "$TMP/cancel.out" && fail "cancel: the game ended"
grep -q "^multiplayer:" "$TMP/cancel.out" && fail "cancel: the multiplayer switch ran"
grep -q "music_mainmenu_mp" "$TMP/cancel.out" && fail "cancel: the multiplayer menus loaded"

run quit "$PLAY,exec:disconnect,wait,wait,wait,quit"
grep -q "client state (disconnect)" "$TMP/quit.out" || fail "quit: no disconnect"
grep -q "^multiplayer:" "$TMP/quit.out" && fail "quit: the multiplayer switch ran"
echo "iw2view sp to mp: ok"
