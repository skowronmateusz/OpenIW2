#!/bin/sh
# Network clients over the end of a match with an empty sv_mapRotation (docs/spec/mp.md "Fast restart"): a dedicated dm server
# with a short time limit ends the match, map_rotate finds no map and fast-restarts the level without persist (server command B).
#   1. a client that answers no menu: after the restart the team menu the connect opens is the open one (the restart's menu
#      close comes before it, not after it in the same frame);
#   2. a client in the game, damaged before the end: after the restart it takes no damage frame (no red flash, no view kick)
#      and is spawned again (its autojoin answers the team menu).
#   iw2view_restartclient.sh <iw2view> <iw2server> <iw2netinfo> <main-dir>
set -u
VIEW=$1 SERVER=$2 INFO=$3 MAIN=$4
TMP=$(mktemp -d)
SPID= APID= BPID=
trap 'kill $SPID $APID $BPID 2>/dev/null; rm -rf "$TMP"' EXIT
fail() { echo "FAIL: $*"; for f in "$TMP"/*.out "$TMP"/server.log; do [ -f "$f" ] && { echo "--- $f"; tail -15 "$f"; }; done; exit 1; }
mkdir -p "$TMP/homea" "$TMP/homeb"

IW2_DEBUG_DAMAGE=1 "$SERVER" "$MAIN" mp_carentan dm --port 0 --bots 0 --seconds 240 +set rcon_password pw \
  +set scr_dm_timelimit 1.5 >"$TMP/server.log" 2>&1 &
SPID=$!
i=0
until grep -q "on UDP" "$TMP/server.log"; do
  kill -0 $SPID 2>/dev/null || fail "server exited"
  i=$((i + 1)); [ $i -gt 600 ] && fail "server did not start"; sleep 0.1
done
PORT=$(sed -n 's/^iw2server: .* on UDP \([0-9][0-9]*\)$/\1/p' "$TMP/server.log" | head -n 1)
[ -n "$PORT" ] && [ "$PORT" != 0 ] || fail "no bound port"
COMMON="--no-audio --no-intro --size 320x180 --cvar r_enhanced=0"
# shellcheck disable=SC2086
IW2_HOME="$TMP/homea" IW2_LOG_EVENTS=1 IW2_DAMAGE_TRACE=1 IW2_MP_AUTOJOIN=1 IW2_OFFSCREEN=320x180 "$VIEW" "$MAIN" +connect 127.0.0.1:"$PORT" \
  $COMMON >"$TMP/a.out" 2>&1 &
APID=$!
# shellcheck disable=SC2086
IW2_HOME="$TMP/homeb" IW2_LOG_EVENTS=1 IW2_OFFSCREEN=320x180 "$VIEW" "$MAIN" +connect 127.0.0.1:"$PORT" $COMMON >"$TMP/b.out" 2>&1 &
BPID=$!
n=300; until grep -q "player spawned" "$TMP/a.out"; do n=$((n - 1)); [ $n -le 0 ] && fail "client a: not spawned"; sleep 0.2; done
n=300; until grep -q "menu server open " "$TMP/b.out"; do n=$((n - 1)); [ $n -le 0 ] && fail "client b: no menu"; sleep 0.2; done
# Damage the playing client (either slot: the spectator ignores it) a few times before the match ends.
sleep 2
for k in 0 1 0 1; do sleep 0.7; "$INFO" rcon 127.0.0.1:"$PORT" pw debugdamage $k -1 10 >"$TMP/r.out" 2>&1; done
n=100; until grep -q "damagetrace .*event=" "$TMP/a.out"; do n=$((n - 1)); [ $n -le 0 ] && fail "client a: no damage before the end ($(cat "$TMP/r.out"))"; sleep 0.2; done
# The time limit ends the match; the empty rotation forces the restart.
n=600; until grep -q "No map specified in sv_mapRotation" "$TMP/server.log"; do n=$((n - 1)); [ $n -le 0 ] && fail "server: no forced restart"; sleep 0.2; done
for c in a b; do
  n=100; until grep -q "map_restart (server command)" "$TMP/$c.out"; do n=$((n - 1)); [ $n -le 0 ] && fail "client $c: no restart seen"; sleep 0.2; done
done
sleep 5
# 1. the last menu event of client b after the restart opens the team menu
LASTB=$(sed -n '/map_restart (server command)/,$p' "$TMP/b.out" | grep 'menu server ' | tail -n 1)
echo "$LASTB" | grep -q "server open team_" || fail "client b: team menu not open after the restart (last: '$LASTB')"
# 2. client a: no damage frame after the restart, spawned again
AFTER=$(sed -n '/map_restart (server command)/,$p' "$TMP/a.out")
echo "$AFTER" | grep -q "damagetrace .*event=" && fail "client a: a damage frame after the restart: $(echo "$AFTER" | grep 'damagetrace .*event=' | head -n 1)"
echo "$AFTER" | grep -q "damagetrace .*flash=" && fail "client a: the red flash after the restart"
echo "$AFTER" | grep -q "player spawned" || fail "client a: not spawned again after the restart"
kill $APID $BPID 2>/dev/null; wait $APID $BPID 2>/dev/null
APID= BPID=
echo "iw2view restart client: ok"
