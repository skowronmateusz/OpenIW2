#!/bin/sh
# The host's live follow view (not the killcam) of a bot on a map machine gun as iw2view draws it
# (docs/spec/mp-spectate.md "Interpolation of the followed view"), end to end. A listen host with one bot on mp_carentan
# (dm, --notarget); the bot is sent to the sandbag MG42 and sweeps its arcs, then the local client joins the spectators
# and follows it. IW2_FOLLOW_TRACE prints, for every rendered frame of the follow view, the server time, the camera and the
# aim the followed gun is drawn at.
# The camera moves within a server frame (between two rendered frames of the same server time), not in 50 ms steps, and
# the gun turns with it: camera yaw minus drawn gun yaw stays the turret's own yaw.
#   iw2view_followsmooth.sh <iw2view> <main-dir> <nav-cache-dir>
set -u
VIEW=$1 MAIN=$2 NAV=$3
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$NAV" "$TMP/home"
W=wait,wait,wait
env IW2_MP_BOTS=1 IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=allies IW2_NAV_CACHE="$NAV" IW2_MENU_KEY_MS=1500 IW2_HOME="$TMP/home" IW2_FOLLOW_TRACE=1 \
  IW2_MENU_KEYS="$W,$W,botgun:0:0,$W,spectatefollow,$W,$W,$W,quit" \
  "$VIEW" "$MAIN" mp/mp_carentan --no-audio --no-intro --notarget --size 480x270 --cvar scr_dm_timelimit=0 >"$TMP/out.txt" 2>&1 \
  || { echo "FAIL: iw2view exited with $?"; tail -20 "$TMP/out.txt"; exit 1; }
RES=$(awk '
  function field(k,   i) { for (i = 1; i <= NF; i++) if (index($i, k "=") == 1) return substr($i, length(k) + 2); return "" }
  function wrap(d) { while (d > 180) d -= 360; while (d < -180) d += 360; return d }
  /fwtrace / { if (field("turret") < 0) next
               t = field("t"); split(field("pos"), p, ","); split(field("ang"), a, ","); split(field("aim"), g, ",")
               n++; d = wrap(a[2] - g[2])
               if (n == 1) d0 = d
               e = wrap(d - d0); if (e < 0) e = -e; if (e > worst) worst = e
               if (n > 1 && t == lt) { within++; dy = wrap(a[2] - ly); if (dy < 0) dy = -dy
                 if (dy > 1e-4 || p[1] != lx || p[2] != lyy || p[3] != lz) moved++ }
               if (n == 1) { lo = hi = a[2] } else { if (a[2] < lo) lo = a[2]; if (a[2] > hi) hi = a[2] }
               lt = t; ly = a[2]; lx = p[1]; lyy = p[2]; lz = p[3] }
  END { printf "%d %d %d %.3f %.1f", n, within, moved, worst, hi - lo }' "$TMP/out.txt")
set -- $RES
echo "follow view of the gunner: $1 rendered frames, $2 within a server frame, the camera moved in $3 of them, camera yaw against the drawn gun off by at most $4 degrees, view turned over $5 degrees"
[ "$1" -ge 100 ] || { echo "FAIL: no follow view of the bot on the gun was drawn"; grep -E "botgun|spectatefollow|fatal" "$TMP/out.txt" | head; exit 1; }
awk -v n="$2" -v m="$3" -v y="$4" -v t="$5" 'BEGIN{exit !(n > 0 && m >= 0.8 * n && y < 0.05 && t > 2)}' \
  || { echo "FAIL: the follow camera moves in server-frame steps, or the gun moves against it"; exit 1; }
# The host's live follow draws both "following" rows in every frame and is not taken for a killcam (docs/spec/mp-spectate.md).
LIVE=$(grep -c '^fwtext net=0 killcam=0 ' "$TMP/out.txt")
SHOWN=$(grep -c '^fwtext net=0 killcam=0 rows=2$' "$TMP/out.txt")
echo "host follow: $LIVE HUD frames, both following rows in $SHOWN"
[ "$LIVE" -ge 100 ] && [ "$SHOWN" = "$LIVE" ] || { echo "FAIL: the following rows are missing in the host's follow view"; exit 1; }
echo "iw2view followsmooth: ok"
