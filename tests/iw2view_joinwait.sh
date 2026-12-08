#!/bin/sh
# A join to a server that does not answer (docs/spec/mp-ui.md "Joining a server (openiw2)"): the handshake waits up to its
# limit while the client keeps drawing frames (the window stays responsive), then the error popup shows the timeout.
#   iw2view_joinwait.sh <iw2view> <main-dir>
set -u
VIEW=$1 MAIN=$2
TMP=$(mktemp -d)
SPID= APID=
trap 'kill $SPID $APID 2>/dev/null; rm -rf "$TMP"' EXIT
fail() { echo "FAIL: $*"; [ -f "$TMP/a.out" ] && tail -20 "$TMP/a.out"; exit 1; }
mkdir -p "$TMP/home"
# A UDP port that is bound and never answers.
python3 -c 'import socket,time,sys; s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.bind(("127.0.0.1",0)); print(s.getsockname()[1],flush=True); time.sleep(120)' >"$TMP/port" &
SPID=$!
i=0; until [ -s "$TMP/port" ]; do i=$((i + 1)); [ $i -gt 100 ] && fail "no silent port"; sleep 0.1; done
PORT=$(cat "$TMP/port")
# The console's connect (the path of the join list and the favorites), from the main menu.
IW2_HOME="$TMP/home" IW2_LOG_EVENTS=1 IW2_OFFSCREEN=320x180 IW2_MENU_KEY_MS=1500 IW2_MENU_KEYS="exec:connect 127.0.0.1:$PORT" \
  "$VIEW" "$MAIN" --menu --no-audio --no-intro --size 320x180 --cvar r_enhanced=0 >"$TMP/a.out" 2>&1 &
APID=$!
n=300; until grep -q "connect failed" "$TMP/a.out"; do
  kill -0 $APID 2>/dev/null || fail "client exited"
  n=$((n - 1)); [ $n -le 0 ] && fail "no timeout"; sleep 0.2
done
LINE=$(grep "connect failed" "$TMP/a.out" | head -n 1)
echo "$LINE"
echo "$LINE" | grep -q "timed out" || fail "not a timeout: $LINE"
FRAMES=$(echo "$LINE" | sed -n 's/.*(\([0-9][0-9]*\) frames drawn meanwhile).*/\1/p')
[ -n "$FRAMES" ] && [ "$FRAMES" -ge 30 ] || fail "the client did not draw while it waited ($FRAMES frames)"
n=50; until grep -q "error dialog" "$TMP/a.out"; do n=$((n - 1)); [ $n -le 0 ] && fail "no error popup"; sleep 0.2; done
echo "iw2view join wait: ok"
