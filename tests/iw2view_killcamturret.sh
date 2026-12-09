#!/bin/sh
# The killcam of a bot on a map machine gun as iw2view draws it (docs/spec/mp-spectate.md "The view of a turret user"), end
# to end. A listen host with one bot on mp_carentan (dm, --notarget: the bot never fires); the bot is sent to the sandbag
# MG42 and sweeps its arcs, then the local player dies by it (mpdamage) and gets its killcam, in which the live bot is
# still on the gun and sweeps on. IW2_KILLCAM_TRACE prints, for every rendered frame of the killcam, the camera's final
# angles (kctrace view ... cam=) and the aim the followed turret is drawn at (kctrace turret ... followed=1 aim=).
# The gun is aimed by the shown view in every rendered frame: camera yaw minus drawn gun yaw stays the turret's own yaw,
# while the view turns; nothing shakes, kicks or steps the gun against the picture while the shown gunner does not fire.
# The drawn aim stays within 2.5 degrees of the aim the archived gun had (what the gunner turns in a server frame), so the
# gun points where it pointed then.
#   iw2view_killcamturret.sh <iw2view> <main-dir> <nav-cache-dir>
set -u
VIEW=$1 MAIN=$2 NAV=$3
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$NAV" "$TMP/home"
W=wait,wait,wait
# The bots' navigation graph of the map is generated in the background on the first start with bots and cached in $NAV (written by
# a rename, so a file there is complete). With a cold cache the generation takes longer than the timed key script below leaves it,
# the bot would not reach the gun in time and no killcam would be drawn. A first start waits for the cache file (it ends when the
# file is there, when the process is gone, or after 150 s) and is stopped; with a warm cache this step is skipped.
if ! ls "$NAV"/mp_carentan_*.nav >/dev/null 2>&1; then
  env IW2_MP_BOTS=1 IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=allies IW2_NAV_CACHE="$NAV" IW2_MENU_KEY_MS=1500 IW2_HOME="$TMP/home" \
    IW2_MENU_KEYS="$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,$W,quit" \
    "$VIEW" "$MAIN" mp/mp_carentan --no-audio --no-intro --notarget --size 480x270 --cvar scr_dm_timelimit=0 >"$TMP/warm.txt" 2>&1 &
  WARM=$!
  n=0
  while [ $n -lt 150 ] && kill -0 "$WARM" 2>/dev/null && ! ls "$NAV"/mp_carentan_*.nav >/dev/null 2>&1; do
    sleep 1
    n=$((n + 1))
  done
  kill "$WARM" 2>/dev/null
  wait "$WARM" 2>/dev/null
  ls "$NAV"/mp_carentan_*.nav >/dev/null 2>&1 || { echo "FAIL: the navigation graph was not generated"; tail -10 "$TMP/warm.txt"; exit 1; }
fi
env IW2_MP_BOTS=1 IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=allies IW2_NAV_CACHE="$NAV" IW2_MENU_KEY_MS=1500 IW2_HOME="$TMP/home" IW2_KILLCAM_TRACE=1 IW2_FOLLOW_TRACE=1 \
  IW2_MENU_KEYS="$W,$W,botgun:0:0,$W,$W,$W,$W,mpdamage:0:1:1000,$W,$W,$W,quit" \
  "$VIEW" "$MAIN" mp/mp_carentan --no-audio --no-intro --notarget --size 480x270 --cvar scr_dm_timelimit=0 >"$TMP/out.txt" 2>&1 \
  || { echo "FAIL: iw2view exited with $?"; tail -20 "$TMP/out.txt"; exit 1; }
RES=$(awk '
  function field(k,   i) { for (i = 1; i <= NF; i++) if (index($i, k "=") == 1) return substr($i, length(k) + 2); return "" }
  function wrap(d) { while (d > 180) d -= 360; while (d < -180) d += 360; return d }
  /kctrace view /   { split(field("cam"), c, ","); split(field("ang"), a, ","); have = 1; next }
  /kctrace turret / { if (field("followed") != "1" || !have) next
                      have = 0; split(field("aim"), g, ","); n++
                      split(field("state"), st, ","); sy = wrap(g[2] - st[2]); if (sy < 0) sy = -sy; sp = wrap(g[1] - st[1]); if (sp < 0) sp = -sp
                      if (sy > off) off = sy; if (sp > off) off = sp
                      d = c[2] - g[2]; q = c[1] - g[1]
                      if (n == 1) { d0 = d; q0 = q; lo = hi = g[2] }
                      e = wrap(d - d0); if (e < 0) e = -e; if (e > worst) worst = e
                      p = wrap(q - q0); if (p < 0) p = -p; if (p > worstP) worstP = p
                      if (g[2] < lo) lo = g[2]; if (g[2] > hi) hi = g[2]
                      r = c[3]; if (r < 0) r = -r; if (r > roll) roll = r }
  END { printf "%d %.3f %.3f %.1f %.3f %.3f", n, worst, worstP, hi - lo, roll, off }' "$TMP/out.txt")
set -- $RES
echo "killcam of the gunner: $1 rendered frames, camera yaw against the drawn gun off by at most $2 degrees (pitch $3), gun turned over $4 degrees, roll at most $5, drawn aim at most $6 degrees from the archived gun's"
[ "$1" -ge 100 ] || { echo "FAIL: no killcam of the bot on the gun was drawn"; grep -E "botgun|killcam|fatal" "$TMP/out.txt" | head; exit 1; }
awk -v y="$2" -v p="$3" -v t="$4" -v r="$5" -v o="$6" 'BEGIN{exit !(y < 0.05 && p < 0.05 && t > 2 && r < 0.01 && o < 2.5)}' \
  || { echo "FAIL: the gun moves against the camera in the killcam of a gunner who does not fire"; exit 1; }
# No "following" rows in the host's killcam (docs/spec/mp-spectate.md "Client side").
KC=$(grep -c '^fwtext net=0 killcam=1 ' "$TMP/out.txt")
NONE=$(grep -c '^fwtext net=0 killcam=1 rows=0$' "$TMP/out.txt")
echo "host killcam: $KC HUD frames, no following rows in $NONE"
[ "$KC" -ge 100 ] && [ "$NONE" = "$KC" ] || { echo "FAIL: following rows in the host's killcam"; exit 1; }
# The killer's hit marker flashes in the killcam after the replayed hit (docs/spec/mp-hud.md "What the killcam client draws").
MARK=$(grep -c '^hmdraw killcam=1 ' "$TMP/out.txt")
echo "host killcam: hit marker drawn in $MARK HUD frames"
[ "$MARK" -ge 10 ] || { echo "FAIL: no hit marker in the host killcam"; exit 1; }
[ "$(grep -c '^hmdraw killcam=1 alpha=\(0\.9\|1\.0\)' "$TMP/out.txt")" -ge 1 ] && [ "$(grep -c '^hmdraw killcam=1 alpha=0\.[45]' "$TMP/out.txt")" -ge 1 ] &&
    [ "$(grep -c '^hmdraw killcam=1 alpha=0\.[01]' "$TMP/out.txt")" -ge 1 ] || { echo "FAIL: the host killcam's hit marker does not fade"; exit 1; }
[ "$(grep -c '^hmdraw killcam=1 .* kill=1$' "$TMP/out.txt")" -ge 10 ] || { echo "FAIL: the host killcam's kill is not marked"; exit 1; }
[ "$(grep -c '^fwtext net=0 killcam=0 \|^fwoverlay killcam=0 ' "$TMP/out.txt")" = 0 ] || { echo "FAIL: killcam frames taken for a live follow"; exit 1; }
echo "iw2view killcamturret: ok"
