#!/bin/sh
# Other players' grenade throws in live play on a network client, end to end (docs/spec/mp-players.md "The animation tree",
# "Jumps and landings", "Grenade throws"; docs/spec/mp-bots.md "After a throw"): a dedicated tdm server with nine veteran bots
# on mp_carentan and a +connect client that logs every event and animation change of its puppets (IW2_REMOTE_TRACE,
# IW2_ANIM_TRACE). Every throw event's third-person animation is followed on the client until it ends:
# - never started: the throw animation was replaced in the frame it started in (or no animation event came);
# - interrupted: it started and another animation took its place during its swing, the first three fifths of its length
#   (the log says which); one replaced later is "shortened" and fine (a bot may fire again after the swing). The times are
#   the client's, which may see a change one server frame early against the throw: 50 ms of slack;
# - weak: a torso throw during which the tree's `legs` node never went down to the torso's side (weight above 0.02), so the
#   upper body is a mix of the throw and the legs' animation;
# - ended by a jump or a landing: the legs took a jump or landing animation of the movement during the swing (a drop the
#   thrower walked off; a forced event that ends the torso's animation too, docs/spec/mp-players.md "Events"). Counted and
#   reported, no failure: the bots do not jump by themselves during a throw, a fall they do not foresee;
# - a throw whose thrower dies is not counted.
# The test waits for 25 counted throws and passes when none of them is one of the first three.
#   iw2view_livethrow.sh <iw2view> <iw2server> <main-dir>
set -u
VIEW=$1 SERVER=$2 MAIN=$3
WANT=${IW2_LIVETHROW_COUNT:-25}
TMP=$(mktemp -d)
SPID= CPID=
trap 'kill $SPID $CPID 2>/dev/null; wait $SPID $CPID 2>/dev/null; rm -rf "$TMP"' EXIT
fail() { echo "FAIL: $*"; for f in "$TMP"/client.out "$TMP"/server.log; do [ -f "$f" ] && { echo "--- $f"; grep -v "^remotetrace\|^animtrace\|^\[snd\]" "$f" | tail -15; }; done; exit 1; }
mkdir -p "$TMP/home"

"$SERVER" "$MAIN" mp_carentan tdm --port 0 --bots 9 --bot-skill 3 --maxclients 20 --seconds 420 +set scr_tdm_timelimit 0 \
  +set scr_tdm_scorelimit 0 +set scr_killcam 0 +set scr_forcerespawn 1 >"$TMP/server.log" 2>&1 &
SPID=$!
i=0
until grep -q "on UDP" "$TMP/server.log"; do
  kill -0 $SPID 2>/dev/null || fail "server exited"
  i=$((i + 1)); [ $i -gt 900 ] && fail "server did not start"; sleep 0.1
done
PORT=$(sed -n 's/^iw2server: .* on UDP \([0-9][0-9]*\)$/\1/p' "$TMP/server.log" | head -n 1)
[ -n "$PORT" ] && [ "$PORT" != 0 ] || fail "no bound port"
IW2_HOME="$TMP/home" IW2_LOG_EVENTS=1 IW2_MP_AUTOJOIN=1 IW2_OFFSCREEN=320x180 IW2_REMOTE_TRACE=1 IW2_ANIM_TRACE=1 \
  "$VIEW" "$MAIN" +connect 127.0.0.1:"$PORT" --no-audio --no-intro --size 320x180 --cvar r_enhanced=0 >"$TMP/client.out" 2>&1 &
CPID=$!
alive() { kill -0 $CPID 2>/dev/null || fail "client exited"; kill -0 $SPID 2>/dev/null || fail "server exited"; }

# The throws of the client's log so far: one line per failed throw, then "counted full shortened never interrupted weak fell died".
classify() {
  awk '
    function field(name,   i, n, kv) {
      for (i = 2; i <= NF; ++i) { n = index($i, "="); if (n && substr($i, 1, n - 1) == name) return substr($i, n + 1) }
      return ""
    }
    function close_throw(c, what) {
      if (what == "full" && body[c] == 1 && minlegs[c] > 0.02) { ++weak; print "weak: client " c " " anim[c] " at t=" start[c] ": legs node weight never below " minlegs[c] }
      else if (what == "full") ++full
      else if (what == "short") ++shortened
      else if (what == "died") ++died
      else if (what == "fell") { ++fell; print "ended by a jump or a landing: client " c " " anim[c] " at t=" start[c] " after " played " ms: legs " why }
      else if (what == "never") { ++never; print "never started: client " c " " anim[c] " at t=" start[c] ": " why }
      else { ++cut; print "interrupted: client " c " " anim[c] " at t=" start[c] " after " played " of " len[c] " ms by " why }
      delete anim[c]
    }
    $1 == "remotetrace" && /animevent=/ {
      t = substr($2, 3) + 0; c = field("client"); a = field("anim")
      if (a ~ /grenade_throw/) {
        if (c in anim) { if (seen[c]) close_throw(c, "full"); else { why = "the next throw"; close_throw(c, "never") } }
        anim[c] = a; body[c] = field("body") + 0; start[c] = t; seen[c] = 0; len[c] = 0; minlegs[c] = 1
      } else { lastev[c] = field("animevent") " (" a ")"; lastevt[c] = t }
      next
    }
    $1 == "animtrace" && / puppet removed/ { c = field("client"); if (c in anim) close_throw(c, "died"); next }
    $1 == "animtrace" && / throw=/ {
      c = field("client")
      if ((c in anim) && body[c] == 1 && field("throw") == anim[c]) { w = field("legsnode") + 0; if (w < minlegs[c]) minlegs[c] = w }
      next
    }
    $1 == "animtrace" && / legs=/ {
      t = substr($2, 3) + 0; c = field("client")
      if (!(c in anim)) next
      legs = field("legs"); torso = field("torso")
      visible = body[c] == 1 ? torso == anim[c] : (legs == anim[c] && torso == "-")
      # The animation length: the hold is 50 ms longer (docs/spec/mp-players.md "Events").
      if (visible) { if (!seen[c]) { seen[c] = 1; len[c] = (body[c] == 1 ? field("torsoHold") : field("legsHold")) - 50 } next }
      why = (c in lastevt) && t - lastevt[c] <= 60 ? "its own " lastev[c] : "legs " legs " torso " torso
      played = t - start[c]
      # A jump or landing animation on the legs (of the jump, jumpbk and land events), the torso ended.
      moved = legs ~ /jump|chicken_dance/ && (body[c] != 1 || torso == "-")
      if (seen[c] && played >= len[c] - 100) close_throw(c, "full")
      else if (seen[c] && (played + 50) * 5 >= len[c] * 3) close_throw(c, "short")
      else if (!seen[c]) close_throw(c, "never")
      else if (moved) { why = legs; close_throw(c, "fell") }
      else close_throw(c, "cut")
      next
    }
    END { print full + shortened + never + cut + weak + fell, full + 0, shortened + 0, never + 0, cut + 0, weak + 0, fell + 0, died + 0 }
  ' "$TMP/client.out"
}

n=560 COUNTED=0
while [ $n -gt 0 ]; do
  alive
  classify >"$TMP/throws.txt"
  COUNTED=$(tail -n 1 "$TMP/throws.txt" | cut -d' ' -f1)
  [ "$COUNTED" -ge "$WANT" ] && break
  n=$((n - 1)); sleep 0.5
done
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null; CPID=
set -- $(tail -n 1 "$TMP/throws.txt")
grep -v '^[0-9]' "$TMP/throws.txt"
echo "live throws: $1 counted, $2 played to the end, $3 replaced after the swing, $4 never started, $5 interrupted, $6 weak, $7 ended by a jump or a landing; $8 more ended by the thrower's death"
[ "$1" -ge "$WANT" ] || fail "only $1 of $WANT throws seen"
[ "$4" = 0 ] && [ "$5" = 0 ] && [ "$6" = 0 ] || fail "$4 never started, $5 interrupted, $6 weak"
echo "iw2view live throw: ok"
