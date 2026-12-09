#!/bin/sh
# The drawn camera of a live follow, end to end (docs/spec/mp-spectate.md "Interpolation of the followed view";
# docs/spec/net.md section 10 "Snapshot rate"). IW2_FOLLOW_TRACE prints the final camera of every rendered frame of a
# follow or killcam (fwcam) and the first-person offsets of the followed state it added (fwoff: bob, landing / step
# impulse, lean). Three runs:
#   - network: a dedicated tdm server with four bots and a +connect client that asks for 60 snapshots a second, joins
#     the spectators and follows the bots with the fire button;
#   - network killcam: a dedicated dm server with one bot and a +connect player that the bot kills three times (rcon
#     debugdamage), each time followed by the killcam of the bot;
#   - host: a listen host with two bots that joins the spectators and follows one.
# In stretches of 12 rendered frames where the followed view moves (more than 3 units and degrees, no step over 40: a
# respawn or another target), at most 3 % of the frames show the camera where the frame before had it. A followed
# state that changed once per game frame while the client got three snapshots per frame stood for two of them.
# The followed walker's bob moves the camera (the offsets of the followed state, MP 0x4cee10) in the network follow
# and the host's follow.
#   iw2view_followcam.sh <iw2view> <iw2server> <iw2netinfo> <main-dir> <nav-cache-dir>
set -u
VIEW=$1 SERVER=$2 INFO=$3 MAIN=$4 NAV=$5
TMP=$(mktemp -d)
SPID= CPID=
trap 'kill $SPID $CPID 2>/dev/null; wait $SPID $CPID 2>/dev/null; rm -rf "$TMP"' EXIT
fail() { echo "FAIL: $*"; for f in "$TMP"/client.out "$TMP"/server.log "$TMP"/kc.out "$TMP"/kcserver.log "$TMP"/host.out; do [ -f "$f" ] && { echo "--- $f"; grep -v "^fw\|^\[snd\]" "$f" | tail -15; }; done; exit 1; }
mkdir -p "$TMP/home" "$TMP/hosthome" "$NAV"

# Moving windows, their frames, the frames that stood still.
windows() {
  awk -v NET="$1" -v KC="${3:-0}" '
    function field(k,   i) { for (i = 1; i <= NF; i++) if (index($i, k "=") == 1) return substr($i, length(k) + 2); return "" }
    /^fwcam / { if (field("net") != NET || field("killcam") != KC) next
      split(field("pos"), p, ","); split(field("ang"), a, ",")
      if (have) { dy = a[2] - ly; while (dy > 180) dy -= 360; while (dy < -180) dy += 360; if (dy < 0) dy = -dy
        st[++m] = sqrt((p[1] - lx) ^ 2 + (p[2] - lyy) ^ 2 + (p[3] - lz) ^ 2) + dy
        if (m == 12) { s = 0; j = 0; for (i = 1; i <= m; i++) { s += st[i]; if (st[i] > 40) j = 1 }
          if (!j && s > 3) { win++; frames += m; for (i = 1; i <= m; i++) if (st[i] < 1e-4) still++ }
          m = 0 } }
      have = 1; lx = p[1]; lyy = p[2]; lz = p[3]; ly = a[2] }
    END { printf "%d %d %d", win, frames, still }' "$2"
}
# Frames whose added bob moved the eye by more than 0.05 units.
bobbed() { awk -v NET="$1" '/^fwoff / { split($3, b, "="); split(b[2], v, ","); if ($2 == "net=" NET && (v[1] > 0.05 || v[1] < -0.05)) n++ } END { print n + 0 }' "$2"; }

"$SERVER" "$MAIN" mp_carentan tdm --port 0 --bots 4 --seconds 200 +set scr_tdm_timelimit 0 +set scr_tdm_scorelimit 0 \
  +set scr_forcerespawn 1 >"$TMP/server.log" 2>&1 &
SPID=$!
i=0
until grep -q "on UDP" "$TMP/server.log"; do
  kill -0 $SPID 2>/dev/null || fail "server exited"
  i=$((i + 1)); [ $i -gt 900 ] && fail "server did not start"; sleep 0.1
done
PORT=$(sed -n 's/^iw2server: .* on UDP \([0-9][0-9]*\)$/\1/p' "$TMP/server.log" | head -n 1)
[ -n "$PORT" ] && [ "$PORT" != 0 ] || fail "no bound port"
F=cmd:+attack,wait,cmd:-attack,wait,wait,wait,wait,wait
IW2_SNAPS=60 IW2_HOME="$TMP/home" IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=spectator IW2_OFFSCREEN=320x180 IW2_FOLLOW_TRACE=1 IW2_MENU_KEY_MS=500 \
  IW2_MENU_KEYS="wait,wait,wait,wait,wait,wait,wait,wait,$F,$F,$F,$F,$F,$F,quit" \
  "$VIEW" "$MAIN" +connect 127.0.0.1:"$PORT" --no-audio --no-intro --size 320x180 --cvar r_enhanced=0 >"$TMP/client.out" 2>&1 &
CPID=$!
n=600; while kill -0 $CPID 2>/dev/null; do n=$((n - 1)); [ $n -le 0 ] && fail "client did not quit"; sleep 0.2; done
wait $CPID || fail "client exited with $?"
CPID=
kill $SPID 2>/dev/null; wait $SPID 2>/dev/null; SPID=
set -- $(windows 1 "$TMP/client.out")
echo "network follow: $1 stretches of moving view, $3 of their $2 rendered frames stood still"
[ "$1" -ge 50 ] || fail "the network client did not follow a moving player long enough"
[ $(($3 * 100)) -le $(($2 * 3)) ] || fail "the network follow camera stands between snapshots"

B=$(bobbed 1 "$TMP/client.out")
echo "network follow: the followed bob moved the eye in $B frames"
[ "$B" -ge 100 ] || fail "the network follow camera has no bob of the followed player"

# The network killcam: the bot kills the player three times; each death shows the killcam of the bot.
IW2_DEBUG_DAMAGE=1 "$SERVER" "$MAIN" mp_carentan dm --port 0 --bots 1 --bot-skill 0 --seconds 300 +set rcon_password pw \
  +set scr_dm_timelimit 0 +set scr_killcam 1 +set scr_forcerespawn 1 >"$TMP/kcserver.log" 2>&1 &
SPID=$!
i=0
until grep -q "on UDP" "$TMP/kcserver.log"; do
  kill -0 $SPID 2>/dev/null || fail "killcam server exited"
  i=$((i + 1)); [ $i -gt 900 ] && fail "killcam server did not start"; sleep 0.1
done
PORT=$(sed -n 's/^iw2server: .* on UDP \([0-9][0-9]*\)$/\1/p' "$TMP/kcserver.log" | head -n 1)
IW2_SNAPS=60 IW2_HOME="$TMP/home" IW2_LOG_EVENTS=1 IW2_MP_AUTOJOIN=1 IW2_OFFSCREEN=320x180 IW2_FOLLOW_TRACE=1 \
  "$VIEW" "$MAIN" +connect 127.0.0.1:"$PORT" --no-audio --no-intro --size 320x180 --cvar r_enhanced=0 >"$TMP/kc.out" 2>&1 &
CPID=$!
alive() { kill -0 $CPID 2>/dev/null || fail "killcam client exited"; kill -0 $SPID 2>/dev/null || fail "killcam server exited"; }
n=600; until grep -q "player spawned" "$TMP/kc.out"; do alive; n=$((n - 1)); [ $n -le 0 ] && fail "killcam client: not spawned"; sleep 0.2; done
SELF=$(sed -n 's/^connected as client \([0-9]*\),.*/\1/p' "$TMP/kc.out" | head -n 1)
[ -n "$SELF" ] || fail "killcam client: no client number"
BOT=0; [ "$SELF" = 0 ] && BOT=1
for k in 1 2 3; do
  sleep 6 # the bot walks about meanwhile: the replay shows him moving
  ENDS=$(grep -c "life killcam end" "$TMP/kc.out")
  "$INFO" rcon 127.0.0.1:"$PORT" pw debugdamage "$SELF" "$BOT" 1000 >"$TMP/rcon.out" 2>&1
  n=150; until [ "$(grep -c "life killcam end" "$TMP/kc.out")" -gt "$ENDS" ]; do alive; n=$((n - 1)); [ $n -le 0 ] && fail "killcam $k did not end"; sleep 0.2; done
done
kill $CPID $SPID 2>/dev/null; wait $CPID $SPID 2>/dev/null; CPID= SPID=
set -- $(windows 1 "$TMP/kc.out" 1)
echo "network killcam: $1 stretches of moving view, $3 of their $2 rendered frames stood still"
[ "$1" -ge 20 ] || fail "the network killcam did not show a moving player long enough"
[ $(($3 * 100)) -le $(($2 * 3)) ] || fail "the network killcam camera stands between snapshots"

W=wait,wait,wait
env IW2_MP_BOTS=2 IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=allies IW2_NAV_CACHE="$NAV" IW2_MENU_KEY_MS=1500 IW2_HOME="$TMP/hosthome" IW2_FOLLOW_TRACE=1 \
  IW2_MENU_KEYS="$W,$W,$W,$W,spectatefollow,$W,$W,$W,quit" \
  "$VIEW" "$MAIN" mp/mp_carentan --no-audio --no-intro --size 480x270 --cvar scr_dm_timelimit=0 >"$TMP/host.out" 2>&1 \
  || fail "iw2view (host) exited with $?"
set -- $(windows 0 "$TMP/host.out")
echo "host follow: $1 stretches of moving view, $3 of their $2 rendered frames stood still"
[ "$1" -ge 20 ] || fail "the host did not follow a moving bot long enough"
[ $(($3 * 100)) -le $(($2 * 3)) ] || fail "the host's follow camera stands between server frames"
B=$(bobbed 0 "$TMP/host.out")
echo "host follow: the followed bob moved the eye in $B frames"
[ "$B" -ge 50 ] || fail "the host's follow camera has no bob of the followed player"
echo "iw2view followcam: ok"
