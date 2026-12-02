#!/bin/sh
# The client's state over an in-place restart (docs/spec/mp.md "Fast restart", src/game/clientlevel.h), end to end in live play with
# the enhanced renderer and the player's shadow body on:
#   1. a listen-server-like host (the local player and bots) restarts its level three times with the console command fast_restart:
#      each restart is reported and the process ends normally (a body or cache that outlives its level crashes it);
#   2. a second iw2view connects to a listening host that restarts three times: the network client gets the server command B each
#      time, resets the same client state, and ends normally too.
#   iw2view_fastrestart.sh <iw2view> <main-dir> <nav-cache-dir>
set -u
VIEW=$1 MAIN=$2 NAV=$3
TMP=$(mktemp -d)
HOST_PID=
cleanup() { [ -n "$HOST_PID" ] && kill "$HOST_PID" 2>/dev/null; rm -rf "$TMP"; }
trap cleanup EXIT
fail() { echo "FAIL: $*"; for f in "$TMP"/*.out; do echo "--- $f"; tail -15 "$f"; done; exit 1; }
mkdir -p "$TMP/home1" "$TMP/home2" "$NAV"
COMMON="--no-audio --no-intro --size 480x270 --cvar r_enhanced=1 --cvar r_enhPlayerShadow=1"
BOTS="IW2_MP_BOTS=3 IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=allies IW2_NAV_CACHE=$NAV IW2_MENU_KEY_MS=2500"
RESTARTS=exec:fast_restart,wait,wait,wait,exec:fast_restart,wait,wait,wait,exec:fast_restart,wait,wait,wait

# 1. the host alone
# shellcheck disable=SC2086
env $BOTS IW2_HOME="$TMP/home1" IW2_MENU_KEYS=wait,wait,wait,$RESTARTS,quit "$VIEW" "$MAIN" mp/mp_toujane $COMMON >"$TMP/host.out" 2>&1 \
  || fail "the host: iw2view exited with $?"
[ "$(grep -c '^fast restart ' "$TMP/host.out")" = 3 ] || fail "the host: three restarts expected"

# 2. a network client of a listening host
PORT=$((30000 + $$ % 20000))
# shellcheck disable=SC2086
env $BOTS IW2_LISTEN=1 IW2_LISTEN_PORT=$PORT IW2_HOME="$TMP/home1" IW2_MENU_KEYS=wait,wait,wait,wait,wait,wait,wait,$RESTARTS,wait,wait,quit \
  "$VIEW" "$MAIN" mp/mp_toujane $COMMON >"$TMP/host2.out" 2>&1 &
HOST_PID=$!
i=0
while ! grep -q "listen server on UDP port" "$TMP/host2.out" 2>/dev/null; do
  i=$((i + 1)); [ $i -gt 600 ] && fail "the listening host did not start"
  sleep 0.5
done
# shellcheck disable=SC2086
IW2_HOME="$TMP/home2" IW2_EXIT_AFTER=75 "$VIEW" "$MAIN" --connect 127.0.0.1:$PORT $COMMON >"$TMP/client.out" 2>&1 \
  || fail "the client: iw2view exited with $?"
wait "$HOST_PID" || fail "the listening host: iw2view exited with $?"
HOST_PID=
[ "$(grep -c '^fast restart ' "$TMP/host2.out")" = 3 ] || fail "the listening host: three restarts expected"
[ "$(grep -c '^fast restart ' "$TMP/client.out")" = 3 ] || fail "the client: three restarts expected"
grep -q "fatal" "$TMP/client.out" "$TMP/host2.out" && fail "a fatal error was logged"
echo "iw2view fast restart: ok"
