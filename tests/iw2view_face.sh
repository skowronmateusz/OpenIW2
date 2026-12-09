#!/bin/sh
# The drawn face of a speaking character, end to end (docs/spec/facial.md): iw2view prints the lip gap of every head it skins
# ("facedraw ... gap=", IW2_FACE_TRACE=1).
#   1. single player, bergstein: during the squad leader's opening line (a lip-synced head animation) his lips stand differently
#      at 3 s and at 5 s, and a soldier who says nothing keeps his mouth shut;
#   2. multiplayer (OpenIW2 extra "MP talking faces"): a bot's lips open when it speaks a voice line and are shut when it does not.
#   iw2view_face.sh <iw2view> <main-dir>
set -u
VIEW=$1 MAIN=$2
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
fail() { echo "FAIL: $*"; for f in "$TMP"/*.out; do [ -f "$f" ] && { echo "--- $f"; grep -v '^wrote \|^capture ' "$f" | tail -8; }; done; exit 1; }
mkdir -p "$TMP/home"

shot() { # shot <name> <map> <seconds> [VAR=value ...]
  name=$1 map=$2 secs=$3; shift 3
  env IW2_HOME="$TMP/home" IW2_FACE_TRACE=1 IW2_NO_HUD=1 "$@" "$VIEW" "$MAIN" "$map" --god --no-intro --size 320x240 --sim-seconds "$secs" \
    --shot "$TMP/$name.png" >"$TMP/$name.out" 2>&1 || fail "$name: iw2view exited with $?"
}
gap() { # gap <name> <pattern of the facedraw line>: the lip gap of the last matching line
  sed -n "s/^facedraw .*$2.* gap=\\([0-9.]*\\)\$/\\1/p" "$TMP/$1.out" | tail -n 1
}
differs() { # differs <a> <b> <min>: |a - b| > min
  awk -v a="$1" -v b="$2" -v m="$3" 'BEGIN { d = a - b; if (d < 0) d = -d; exit !(d > m) }'
}

# 1. single player
shot sp3 bergstein 3.0
shot sp5 bergstein 5.0
A=$(gap sp3 head_us_ranger_randall) B=$(gap sp5 head_us_ranger_randall)
[ -n "$A" ] && [ -n "$B" ] || fail "bergstein: the speaker's head was not drawn"
differs "$A" "$B" 0.1 || fail "bergstein: the speaker's lips did not move ($A at 3 s, $B at 5 s)"
C=$(gap sp3 head_us_ranger_wolf) D=$(gap sp5 head_us_ranger_wolf)
[ -n "$C" ] && [ -n "$D" ] || fail "bergstein: the silent soldier's head was not drawn"
differs "$C" "$D" 0.1 && fail "bergstein: a silent soldier's lips moved ($C at 3 s, $D at 5 s)"
echo "bergstein: speaker lip gap $A at 3 s, $B at 5 s; silent soldier $C, $D"

# 2. multiplayer: the same moment of the same game, silent and speaking
mpshot() { name=$1; shift; shot "$name" mp/mp_toujane 8.0 IW2_MP_AUTOJOIN=1 IW2_MP_BOTS=1 IW2_SHOT_FACE=-1,22 "$@"; }
mpshot mpsilent
mpshot mptalk250 IW2_SHOT_TALK=-1,250
mpshot mptalk50 IW2_SHOT_TALK=-1,50
S=$(gap mpsilent "model=xmodel\\/head_") T=$(gap mptalk250 "model=xmodel\\/head_") U=$(gap mptalk50 "model=xmodel\\/head_")
[ -n "$S" ] && [ -n "$T" ] && [ -n "$U" ] || fail "mp: the bot's head was not drawn"
differs "$S" "$T" 0.3 || fail "mp: the speaking bot's lips did not open ($S silent, $T speaking)"
differs "$T" "$U" 0.05 || fail "mp: the lips stand the same 50 ms and 250 ms into the line ($U, $T)"
echo "mp: bot lip gap $S silent, $U 50 ms and $T 250 ms into a line"
echo "iw2view face: ok"
