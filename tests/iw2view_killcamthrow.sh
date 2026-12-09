#!/bin/sh
# A network client's own grenade throw in its own killcam, end to end (docs/spec/mp-hud.md "Network clients", "The live world and
# the killcam"): a dedicated dm server with one bot, a +connect client that throws its frag grenade by itself (IW2_DEBUG_THROW)
# and is killed by the bot a moment later (rcon debugdamage), so the killcam of the bot holds the client's own throw. The
# client's own body is a puppet of that replay: it must get the pull-back and the throw events of its archived event ring and
# start the third-person throw animation (IW2_REMOTE_TRACE lines of world slot 64, the own body's).
# The bot may kill the client before a throw; the script then tries the next throw.
#   iw2view_killcamthrow.sh <iw2view> <iw2server> <iw2netinfo> <main-dir>
set -u
VIEW=$1 SERVER=$2 INFO=$3 MAIN=$4
TMP=$(mktemp -d)
SPID= CPID=
trap 'kill $SPID $CPID 2>/dev/null; wait $SPID $CPID 2>/dev/null; rm -rf "$TMP"' EXIT
fail() { echo "FAIL: $*"; for f in "$TMP"/client.out "$TMP"/server.log; do [ -f "$f" ] && { echo "--- $f"; grep -v "^remotetrace\|^\[snd\]" "$f" | tail -15; }; done; exit 1; }
mkdir -p "$TMP/home"

IW2_DEBUG_DAMAGE=1 "$SERVER" "$MAIN" mp_carentan dm --port 0 --bots 1 --bot-skill 0 --seconds 300 +set rcon_password pw \
  +set scr_dm_timelimit 0 +set scr_killcam 1 +set scr_forcerespawn 1 >"$TMP/server.log" 2>&1 &
SPID=$!
i=0
until grep -q "on UDP" "$TMP/server.log"; do
  kill -0 $SPID 2>/dev/null || fail "server exited"
  i=$((i + 1)); [ $i -gt 900 ] && fail "server did not start"; sleep 0.1
done
PORT=$(sed -n 's/^iw2server: .* on UDP \([0-9][0-9]*\)$/\1/p' "$TMP/server.log" | head -n 1)
[ -n "$PORT" ] && [ "$PORT" != 0 ] || fail "no bound port"
IW2_HOME="$TMP/home" IW2_LOG_EVENTS=1 IW2_MP_AUTOJOIN=1 IW2_OFFSCREEN=320x180 IW2_REMOTE_TRACE=1 IW2_SOUND_LOG=1 IW2_FOLLOW_TRACE=1 \
  IW2_DEBUG_THROW=20,36,52,68,84,100 "$VIEW" "$MAIN" +connect 127.0.0.1:"$PORT" --no-audio --no-intro --size 320x180 --cvar r_enhanced=0 \
  >"$TMP/client.out" 2>&1 &
CPID=$!
alive() { kill -0 $CPID 2>/dev/null || fail "client exited"; kill -0 $SPID 2>/dev/null || fail "server exited"; }
n=600; until grep -q "player spawned" "$TMP/client.out"; do alive; n=$((n - 1)); [ $n -le 0 ] && fail "client: not spawned"; sleep 0.2; done
SELF=$(sed -n 's/^connected as client \([0-9]*\),.*/\1/p' "$TMP/client.out" | head -n 1)
[ -n "$SELF" ] || fail "client: no client number"
BOT=0; [ "$SELF" = 0 ] && BOT=1
# The own throw's sound has no position (the view's own grenade leaving the hand).
throws() { grep -c '^\[snd\] weap_.*grenade_fire 2d' "$TMP/client.out"; }
attempt=1
while [ $attempt -le 6 ]; do
  n=450; until [ "$(throws)" -ge $attempt ]; do alive; n=$((n - 1)); [ $n -le 0 ] && fail "client: own throw $attempt not seen"; sleep 0.2; done
  sleep 0.4
  FROM=$(($(wc -l <"$TMP/client.out") + 1))
  "$INFO" rcon 127.0.0.1:"$PORT" pw debugdamage "$SELF" "$BOT" 1000 >"$TMP/rcon.out" 2>&1
  # The killcam of that kill, to its end.
  n=100; until tail -n +$FROM "$TMP/client.out" | grep -q "life killcam end"; do alive; n=$((n - 1)); [ $n -le 0 ] && break; sleep 0.2; done
  tail -n +$FROM "$TMP/client.out" | sed -n '/life killcam start/,/life killcam end/p' >"$TMP/killcam.txt"
  PREP=$(grep -c 'client=64 event=0xa5 ' "$TMP/killcam.txt")
  USE=$(grep -c 'client=64 event=0xa6 ' "$TMP/killcam.txt")
  ANIM=$(grep -c 'client=64 animevent=fireweapon .*grenade_throw' "$TMP/killcam.txt")
  echo "throw $attempt: in the killcam the own body got $PREP pull-back and $USE throw event(s) and started $ANIM throw animation(s)"
  if [ -s "$TMP/killcam.txt" ] && [ "$PREP" -ge 1 ] && [ "$USE" -ge 1 ] && [ "$ANIM" -ge 1 ]; then
    kill $CPID 2>/dev/null; wait $CPID 2>/dev/null; CPID=
    # No "following" rows in a network client's killcam (docs/spec/mp-spectate.md "Client side").
    KC=$(grep -c '^fwtext net=1 killcam=1 ' "$TMP/client.out")
    NONE=$(grep -c '^fwtext net=1 killcam=1 rows=0$' "$TMP/client.out")
    echo "network killcam: $KC HUD frames, no following rows in $NONE"
    [ "$KC" -ge 100 ] && [ "$NONE" = "$KC" ] || fail "following rows in the network killcam"
    # This client never follows by itself: every followed frame it drew is a killcam's.
    # The killer's hit marker flashes in the killcam after the replayed hit (docs/spec/mp-hud.md "What the killcam client draws").
    MARK=$(grep -c '^hmdraw killcam=1 ' "$TMP/client.out")
    echo "network killcam: hit marker drawn in $MARK HUD frames"
    [ "$MARK" -ge 10 ] || fail "no hit marker in the network killcam"
    # It fades from full to nothing, and the replayed killing hit is marked as a kill (the "red on kill" option).
    [ "$(grep -c '^hmdraw killcam=1 alpha=\(0\.9\|1\.0\)' "$TMP/client.out")" -ge 1 ] &&
        [ "$(grep -c '^hmdraw killcam=1 alpha=0\.[45]' "$TMP/client.out")" -ge 1 ] &&
        [ "$(grep -c '^hmdraw killcam=1 alpha=0\.[01]' "$TMP/client.out")" -ge 1 ] || fail "the network killcam's hit marker does not fade"
    [ "$(grep -c '^hmdraw killcam=1 .* kill=1$' "$TMP/client.out")" -ge 10 ] || fail "the network killcam's kill is not marked"
    [ "$(grep -c '^fwtext net=1 killcam=0 \|^fwoverlay killcam=0 ' "$TMP/client.out")" = 0 ] || fail "killcam frames taken for a live follow"
    echo "iw2view killcam throw: ok"
    exit 0
  fi
  # No killcam of this throw (the client was not alive at the kill, or the bot got it first): the next throw.
  [ -s "$TMP/killcam.txt" ] && grep -q "life killcam start" "$TMP/killcam.txt" && [ "$(tail -n +$FROM "$TMP/client.out" | grep -c 'player died')" -ge 1 ] \
    && fail "the own body did not throw in the killcam of throw $attempt"
  attempt=$((attempt + 1))
done
fail "no killcam with the own throw"
