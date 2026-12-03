#!/bin/sh
# Voting on a server that runs inside the game (docs/spec/mp-vote.md), end to end in live play.
#
# 1. The host's own player with three bots on mp_toujane. Bots are not voting clients, so each of the host's votes
#    passes at once and its command runs 3 s later on the host's server console:
#      callvote bots 5                   the server gets two more bots;
#      callvote clientkick 0             the host's own player cannot be kicked: the command runs, the game goes on;
#      callvote map mp_carentan          the next map loads;
#      callvote typemap tdm mp_toujane   gametype and map change together;
#      callvote g_gametype dm            the map loads again with the other gametype;
#      callvote map_rotate               the next map of sv_mapRotation loads with its gametype;
#      callvote map_restart              the level restarts in place (fast_restart). It comes last: the restart makes
#                                        the host a spectator again, who may not call a vote.
# 2. A second iw2view joins a listening host; now two players vote, so a vote needs both. The keys are pressed, not
#    typed: `key:F1` presses the key bound to `vote yes` (default_mp.cfg).
#      the client calls `callvote bots 4`, the host presses F1;
#      the client (named guest; the vote finds a player by name) opens the in-game menu, Call vote, Kick player, and
#      votes for the first row of the list: that is client 0, the host, also when the host is nowhere near the client
#      (the list is every connected client);
#      the host calls `callvote botskill 2`, the client presses F1.
# Every process must end normally.
#   iw2view_vote.sh <iw2view> <main-dir> <nav-cache-dir>
set -u
VIEW=$1 MAIN=$2 NAV=$3
TMP=$(mktemp -d)
HOST_PID=
cleanup() { [ -n "$HOST_PID" ] && kill "$HOST_PID" 2>/dev/null; rm -rf "$TMP"; }
trap cleanup EXIT
fail() { echo "FAIL: $*"; for f in "$TMP"/*.out; do echo "--- $f"; grep -v '^\[script\]' "$f" | tail -25; done; exit 1; }
mkdir -p "$TMP/home1" "$TMP/home1b" "$TMP/home2" "$TMP/logs" "$NAV"
COMMON="--no-audio --no-intro --size 480x270"
W3=wait,wait,wait
W8=$W3,$W3,wait,wait

# 1. the host alone
KEYS=$W3,exec:callvote\ bots\ 5,$W3,exec:callvote\ clientkick\ 0,$W3
KEYS=$KEYS,exec:callvote\ map\ mp_carentan,$W8,exec:callvote\ typemap\ tdm\ mp_toujane,$W8
KEYS=$KEYS,exec:callvote\ g_gametype\ dm,$W8,exec:callvote\ map_rotate,$W8,exec:callvote\ map_restart,$W3,quit
# shellcheck disable=SC2086
env IW2_MP_BOTS=3 IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=allies IW2_NAV_CACHE="$NAV" IW2_MENU_KEY_MS=2500 IW2_HOME="$TMP/home1" \
  IW2_LOG=1 IW2_LOG_DIR="$TMP/logs" IW2_MENU_KEYS="$KEYS" \
  "$VIEW" "$MAIN" mp/mp_toujane $COMMON --cvar "sv_mapRotation=gametype tdm map mp_carentan" >"$TMP/host.out" 2>&1 \
  || fail "the host: iw2view exited with $?"
ran() { grep -q "^vote command: $1\$" "$TMP/$2.out"; }
ran 'iw2_bots 5' host || fail "the bot vote did not run its command"
grep -q '^bots: 5$' "$TMP/host.out" || fail "the server did not get its five bots"
ran 'clientkick "0"' host || fail "the kick vote did not run its command"
ran 'map mp_carentan' host || fail "the map vote did not run its command"
ran 'g_gametype tdm; map mp_toujane' host || fail "the gametype and map vote did not run its command"
ran 'g_gametype dm; map_restart' host || fail "the gametype vote did not run its command"
ran 'map_rotate' host || fail "the rotation vote did not run its command"
ran 'fast_restart' host || fail "the restart vote did not run its command"
grep -q '^fast restart 1 of mp/mp_carentan' "$TMP/host.out" || fail "the last map did not restart in place"
# The levels the votes started, in order, from the session log's event lines (docs/logging.md).
LEVELS=$(grep -h -o 'level mp_[a-z]* [a-z]*' "$TMP"/logs/*.log | tr '\n' ';')
[ "$LEVELS" = "level mp_toujane dm;level mp_carentan dm;level mp_toujane tdm;level mp_toujane dm;level mp_carentan tdm;" ] \
  || fail "the votes started other levels: $LEVELS"
grep -q "fatal" "$TMP/host.out" && fail "a fatal error was logged"

# 1b. the weapon vote on its own: the list is set and, as it forbids classes, the round restarts in place (a restart sends
#     every player back to the team menu, so no further vote follows it in this run)
KEYS=$W3,exec:callvote\ weapons\ smg,$W8,quit
# shellcheck disable=SC2086
env IW2_MP_BOTS=2 IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=allies IW2_NAV_CACHE="$NAV" IW2_MENU_KEY_MS=2500 IW2_HOME="$TMP/home1b" \
  IW2_MENU_KEYS="$KEYS" "$VIEW" "$MAIN" mp/mp_toujane $COMMON >"$TMP/weapons.out" 2>&1 \
  || fail "the weapon vote run: iw2view exited with $?"
ran 'iw2_weapons smg,grenades; fast_restart' weapons || fail "the weapon vote did not run its command"
grep -q '^iw2_weapons: ' "$TMP/weapons.out" && fail "the weapon list was refused"
grep -q '^fast restart 1 of mp/mp_toujane' "$TMP/weapons.out" || fail "the weapon vote that forbade classes did not restart the round"
grep -q "fatal" "$TMP/weapons.out" && fail "a fatal error was logged in the weapon vote run"

# 2. a listening host and a network client
PORT=$((30000 + $$ % 20000))
F1=key:F1,wait
F1X6=$F1,$F1,$F1,$F1,$F1,$F1
HOSTKEYS=$W3,$W3,$F1X6,$F1X6,exec:callvote\ botskill\ 2,$W8,wait,wait,wait,wait,quit
# shellcheck disable=SC2086
env IW2_MP_BOTS=2 IW2_MP_AUTOJOIN=1 IW2_MP_TEAM=allies IW2_NAV_CACHE="$NAV" IW2_MENU_KEY_MS=2500 IW2_HOME="$TMP/home1" \
  IW2_LISTEN=1 IW2_LISTEN_PORT=$PORT IW2_MENU_KEYS="$HOSTKEYS" "$VIEW" "$MAIN" mp/mp_toujane $COMMON >"$TMP/host2.out" 2>&1 &
HOST_PID=$!
i=0
while ! grep -q "listen server on UDP port" "$TMP/host2.out" 2>/dev/null; do
  i=$((i + 1)); [ $i -gt 600 ] && fail "the listening host did not start"
  sleep 0.5
done
CLIENTKEYS=$W3,wait,wait,exec:callvote\ bots\ 4,$W3,togglemenu,click:90/144,wait,click:90/192,wait,click:90/384,wait
CLIENTKEYS=$CLIENTKEYS,$F1X6,$F1X6,quit
# shellcheck disable=SC2086
env IW2_MP_AUTOJOIN=1 IW2_NET_NAME=guest IW2_MENU_KEY_MS=2500 IW2_HOME="$TMP/home2" IW2_MENU_KEYS="$CLIENTKEYS" \
  "$VIEW" "$MAIN" --connect 127.0.0.1:$PORT $COMMON >"$TMP/client.out" 2>&1 || fail "the client: iw2view exited with $?"
wait "$HOST_PID" || fail "the listening host: iw2view exited with $?"
HOST_PID=
ran 'iw2_bots 4' host2 || fail "the client's bot vote did not pass with the host's F1"
ran 'tempBanClient "0"' host2 || fail "the client's kick menu did not vote for the first player of the list (the host)"
ran 'iw2_botskill 2' host2 || fail "the host's vote did not pass with the client's F1"
grep -q "fatal" "$TMP/client.out" "$TMP/host2.out" && fail "a fatal error was logged"
echo "iw2view vote: ok"
