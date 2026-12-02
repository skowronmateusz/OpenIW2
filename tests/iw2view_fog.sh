#!/bin/sh
# World fog end to end (docs/spec/render-hints.md "Fog"), the scene's fog printed by iw2view ("fog: ..." after a --shot, "fog=..." on
# the IW2_CAPTURE lines of live play):
#   1. a single-player map and an MP map of the local game (the host) have their script's fog, classic and enhanced look alike;
#   2. a network client gets the server's fog (configstring 12) although it never runs the level script, keeps it through an in-place
#      fast_restart, and takes the next level's fog after a map change (mp_toujane exp 0.00015, mp_carentan exp 0.0001).
#   iw2view_fog.sh <iw2view> <iw2server> <iw2netinfo> <main-dir>
set -u
VIEW=$1 SERVER=$2 INFO=$3 MAIN=$4
TMP=$(mktemp -d)
trap 'kill $SPID 2>/dev/null; rm -rf "$TMP"' EXIT
SPID=
fail() { echo "FAIL: $*"; for f in "$TMP"/*.out "$TMP"/server.log; do [ -f "$f" ] && { echo "--- $f"; grep -v '^wrote \|^capture ' "$f" | tail -8; }; done; exit 1; }
mkdir -p "$TMP/home"

shot() { # shot <name> <map> <expected fog text> <cvars...>
  name=$1 map=$2 want=$3; shift 3
  IW2_HOME="$TMP/home" IW2_MP_AUTOJOIN=1 "$VIEW" "$MAIN" "$map" --god --no-audio --no-intro --size 320x180 --sim-seconds 2 "$@" \
    --shot "$TMP/$name.png" >"$TMP/$name.out" 2>&1 || fail "$name: iw2view exited with $?"
  grep -q "^fog: $want" "$TMP/$name.out" || fail "$name: no fog '$want' ($(grep '^fog:' "$TMP/$name.out"))"
}
for look in "classic --cvar r_enhanced=0" "enhanced --cvar r_enhanced=1 --cvar r_enhMetalFX=0"; do
  set -- $look; n=$1; shift
  shot "sp_$n" toujane "exponential density 0.00015 rgb 0.51" "$@"
  shot "mpcarentan_$n" mp/mp_carentan "exponential density 0.0001 rgb 0.549" "$@"
  shot "mptoujane_$n" mp/mp_toujane "exponential density 0.00015 rgb 0.90" "$@"
done

# 2. a network client
"$SERVER" "$MAIN" mp_toujane dm --port 0 --bots 1 --seconds 120 +set rcon_password pw +set sv_mapRotation "gametype dm map mp_carentan" >"$TMP/server.log" 2>&1 &
SPID=$!
i=0
until grep -q "on UDP" "$TMP/server.log"; do
  kill -0 $SPID 2>/dev/null || fail "server exited"
  i=$((i + 1)); [ $i -gt 600 ] && fail "server did not start"; sleep 0.1
done
PORT=$(sed -n 's/^iw2server: .* on UDP \([0-9][0-9]*\)$/\1/p' "$TMP/server.log" | head -n 1)
[ -n "$PORT" ] && [ "$PORT" != 0 ] || fail "no bound port"
IW2_HOME="$TMP/home" IW2_MP_AUTOJOIN=1 IW2_OFFSCREEN=320x180 IW2_CAPTURE="$TMP/cap,10,4" "$VIEW" "$MAIN" +connect 127.0.0.1:"$PORT" \
  --no-audio --no-intro --size 320x180 --cvar r_enhanced=0 >"$TMP/client.out" 2>&1 &
CPID=$!
last() { grep '^capture t=' "$TMP/client.out" | tail -n 1; }
wait_fog() { # wait_fog <seconds> <text>: the newest capture line has this fog
  n=$(($1 * 5))
  while ! last | grep -q "fog=$2"; do n=$((n - 1)); [ $n -le 0 ] && return 1; kill -0 $CPID 2>/dev/null || return 1; sleep 0.2; done
}
wait_fog 60 "exponential density 0.00015 rgb 0.90" || fail "client: no toujane fog ($(last))"
# rcon replies are rate limited per address (docs/spec/dedicated.md): ask once, spaced.
rcon() { sleep 0.6; "$INFO" rcon 127.0.0.1:"$PORT" pw "$1" >"$TMP/r.out" 2>&1; }
rcon fast_restart
n=50; until grep -q '^fast restart ' "$TMP/client.out"; do n=$((n - 1)); [ $n -le 0 ] && fail "client: no restart seen ($(cat "$TMP/r.out"))"; sleep 0.2; done
sleep 2
wait_fog 20 "exponential density 0.00015 rgb 0.90" || fail "client: fog lost after the fast_restart ($(last))"
n=20; until rcon map_rotate && grep -q "Setting map: mp_carentan." "$TMP/r.out"; do n=$((n - 1)); [ $n -le 0 ] && fail "rcon map_rotate: $(cat "$TMP/r.out")"; done
wait_fog 60 "exponential density 0.0001 rgb 0.549" || fail "client: no carentan fog after the map change ($(last))"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null
echo "iw2view fog: ok"
