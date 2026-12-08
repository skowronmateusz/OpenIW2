#!/bin/sh
# The "following" rows of a network spectator as iw2view draws them (docs/spec/mp-spectate.md "Client side"; docs/spec/mp-hud.md
# "How the client knows it is in a killcam"), end to end: a dedicated tdm server with four bots and a +connect client that joins
# the spectators and presses fire to follow, again after the followed bot dies. IW2_FOLLOW_TRACE prints, for every HUD frame
# whose snapshot has the follow bit, whether it is a killcam and how many of the two rows were drawn. A live follow is never a
# killcam, and both rows are drawn in every one of its frames.
#   iw2view_follow.sh <iw2view> <iw2server> <main-dir>
set -u
VIEW=$1 SERVER=$2 MAIN=$3
TMP=$(mktemp -d)
SPID= CPID=
trap 'kill $SPID $CPID 2>/dev/null; wait $SPID $CPID 2>/dev/null; rm -rf "$TMP"' EXIT
fail() { echo "FAIL: $*"; for f in "$TMP"/client.out "$TMP"/server.log; do [ -f "$f" ] && { echo "--- $f"; grep -v "^fwtext\|^\[snd\]" "$f" | tail -15; }; done; exit 1; }
mkdir -p "$TMP/home"

"$SERVER" "$MAIN" mp_carentan tdm --port 0 --bots 4 --seconds 200 +set scr_tdm_timelimit 0 +set scr_tdm_scorelimit 0 \
  +set scr_killcam 1 +set scr_forcerespawn 1 >"$TMP/server.log" 2>&1 &
SPID=$!
i=0
until grep -q "on UDP" "$TMP/server.log"; do
  kill -0 $SPID 2>/dev/null || fail "server exited"
  i=$((i + 1)); [ $i -gt 900 ] && fail "server did not start"; sleep 0.1
done
PORT=$(sed -n 's/^iw2server: .* on UDP \([0-9][0-9]*\)$/\1/p' "$TMP/server.log" | head -n 1)
[ -n "$PORT" ] && [ "$PORT" != 0 ] || fail "no bound port"
# Six presses of fire, four seconds apart: a press while following goes to the next player.
F=cmd:+attack,wait,cmd:-attack,wait,wait,wait,wait,wait
IW2_HOME="$TMP/home" IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=spectator IW2_OFFSCREEN=320x180 IW2_FOLLOW_TRACE=1 IW2_MENU_KEY_MS=500 \
  IW2_MENU_KEYS="wait,wait,wait,wait,wait,wait,wait,wait,$F,$F,$F,$F,$F,$F,quit" \
  "$VIEW" "$MAIN" +connect 127.0.0.1:"$PORT" --no-audio --no-intro --size 320x180 --cvar r_enhanced=0 >"$TMP/client.out" 2>&1 &
CPID=$!
n=600; while kill -0 $CPID 2>/dev/null; do n=$((n - 1)); [ $n -le 0 ] && fail "client did not quit"; sleep 0.2; done
wait $CPID || fail "client exited with $?"
CPID=
LIVE=$(grep -c '^fwtext net=1 killcam=0 ' "$TMP/client.out")
SHOWN=$(grep -c '^fwtext net=1 killcam=0 rows=2$' "$TMP/client.out")
KC=$(grep -c '^fwtext net=1 killcam=1 ' "$TMP/client.out")
echo "network follow: $LIVE HUD frames of a live follow, both rows in $SHOWN, $KC frames taken for a killcam"
[ "$LIVE" -ge 300 ] || fail "the client did not follow anyone long enough"
[ "$SHOWN" = "$LIVE" ] || fail "the following rows are missing in $((LIVE - SHOWN)) frames of the follow"
[ "$KC" = 0 ] || fail "a live follow was taken for a killcam"
# The low-health overlay is left out of a killcam only (docs/spec/mp-hud.md "Low-health overlay").
OV=$(grep -c '^fwoverlay killcam=0 ' "$TMP/client.out")
ALLOWED=$(grep -c '^fwoverlay killcam=0 allowed=1$' "$TMP/client.out")
echo "network follow: low-health overlay allowed in $ALLOWED of $OV frames"
[ "$OV" -ge 300 ] && [ "$ALLOWED" = "$OV" ] || fail "the low-health overlay is held back in a live follow"
echo "iw2view follow: ok"
