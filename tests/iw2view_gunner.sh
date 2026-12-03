#!/bin/sh
# A bot on a map machine gun as iw2view draws it (docs/spec/mp-players.md "The gunner's place"), end to end in live play.
# A listen host with one bot on mp_carentan; the bot is sent to the sandbag MG42 by the market square (botgun:0:<stance>)
# from a standing, a crouched and a prone stance. IW2_GUNNER_DUMP prints, for every rendered frame, the drawn body's wrists
# against the gun's tag_weapon. While the bot is on the gun, as it sweeps the arcs (to their limits), both wrists stay on
# the grips (within 8 units) and the head stays up at the gun.
#   iw2view_gunner.sh <iw2view> <main-dir> <nav-cache-dir>
set -u
VIEW=$1 MAIN=$2 NAV=$3
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$NAV"
W=wait,wait,wait
for STANCE in 0 1 2; do
  mkdir -p "$TMP/home$STANCE"
  env IW2_MP_BOTS=1 IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=allies IW2_NAV_CACHE="$NAV" IW2_MENU_KEY_MS=1500 IW2_HOME="$TMP/home$STANCE" IW2_GUNNER_DUMP=1 \
    IW2_MENU_KEYS="$W,$W,botgun:0:$STANCE,$W,$W,$W,setpos:1844/1742/-30,yaw:147,pitch:10,$W,$W,quit" \
    "$VIEW" "$MAIN" mp/mp_carentan --no-audio --no-intro --notarget --size 480x270 --cvar scr_dm_timelimit=0 >"$TMP/out$STANCE.txt" 2>&1 \
    || { echo "FAIL: iw2view exited with $? (stance $STANCE)"; tail -20 "$TMP/out$STANCE.txt"; exit 1; }
  RES=$(awk '/^gunnerdraw /{n++; if ($15 > w) w = $15; if ($17 > w) w = $17; if (h == "" || $19 < h) h = $19;
             if (lo == "" || $21 < lo) lo = $21; if (hi == "" || $21 > hi) hi = $21}
             END{printf "%d %.1f %.1f %.1f %.1f", n, w, h, lo, hi}' "$TMP/out$STANCE.txt")
  set -- $RES
  echo "stance $STANCE: $1 drawn frames on the gun, wrists at most $2 from the grips, head at least $3 above the feet, gun yaw $4 .. $5"
  [ "$1" -ge 100 ] || { echo "FAIL: the bot was not drawn on the gun (stance $STANCE)"; grep -E "botgun|fatal" "$TMP/out$STANCE.txt"; exit 1; }
  awk -v w="$2" -v h="$3" -v lo="$4" -v hi="$5" 'BEGIN{exit !(w < 8 && h > 40 && hi - lo > 20)}' \
    || { echo "FAIL: the drawn gunner is off the gun (stance $STANCE)"; exit 1; }
done
echo "iw2view gunner: ok"
