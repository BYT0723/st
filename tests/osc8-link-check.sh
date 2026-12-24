#!/bin/sh
# Check OSC 8 hyperlinks: parsing (params, embedded ';', BEL/ST, close),
# Ctrl+LeftClick opening via xdg-open, and Vi mode Enter preferring the link.
#
# Needs Xvfb, xrdb, xdotool and python3.
# Run: ./tests/osc8-link-check.sh [display]
set -eu

DISPLAY_NUM=${1:-}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-osc8.XXXXXX")
STPID=
XVFBPID=
cleanup() {
  [ -n "$STPID" ] && kill "$STPID" 2>/dev/null || true
  [ -n "$XVFBPID" ] && kill "$XVFBPID" 2>/dev/null || true
  rm -rf "$WORK"
}
trap cleanup EXIT INT TERM

if [ -n "$DISPLAY_NUM" ]; then
  DISPLAY=$DISPLAY_NUM
  export DISPLAY
  Xvfb "$DISPLAY_NUM" -screen 0 640x480x24 -nolisten tcp -noreset \
    >"$WORK/xvfb.log" 2>&1 &
  XVFBPID=$!
else
  : >"$WORK/display"
  Xvfb -displayfd 3 -screen 0 640x480x24 -nolisten tcp -noreset \
    3>"$WORK/display" >"$WORK/xvfb.log" 2>&1 &
  XVFBPID=$!
  i=0
  while [ ! -s "$WORK/display" ]; do
    kill -0 "$XVFBPID" 2>/dev/null ||
      { echo "FAIL: Xvfb exited"; cat "$WORK/xvfb.log"; exit 1; }
    i=$((i + 1))
    [ "$i" -lt 50 ] || { echo "FAIL: Xvfb did not start"; cat "$WORK/xvfb.log"; exit 1; }
    sleep 0.1
  done
  DISPLAY=":$(cat "$WORK/display")"
  export DISPLAY
fi
i=0
until xrdb -query >/dev/null 2>&1; do
  kill -0 "$XVFBPID" 2>/dev/null ||
    { echo "FAIL: Xvfb exited"; cat "$WORK/xvfb.log"; exit 1; }
  i=$((i + 1))
  [ "$i" -lt 50 ] || { echo "FAIL: Xvfb did not start"; cat "$WORK/xvfb.log"; exit 1; }
  sleep 0.1
done

mkdir -p "$WORK/bin"
cat >"$WORK/bin/xdg-open" <<EOF
#!/bin/sh
printf '%s\n' "\$1" >"$WORK/opened"
EOF
chmod +x "$WORK/bin/xdg-open"

cat >"$WORK/child.py" <<'PY'
import os, sys, time
ready = sys.argv[1]
open1 = b'\x1b]8;id=abc:foo=bar;https://example.com/path;with;semis\x1b\\'
close = b'\x1b]8;;\x1b\\'
open2 = b'\x1b]8;id=bel;http://example.org/bel\x07'
bad = b'\x1b]8;;file:///tmp/nope\x07'
open3 = b'\x1b]8;;https://overwrite.example/\x1b\\'
open4 = b'\x1b]8;;https://erase.example/\x1b\\'
open5 = b'\x1b]8;;https://wrap.example/\x1b\\'
cap = b''.join(b'\x1b]8;;https://cap.example/%d\x1b\\' % i for i in range(1024))
cap_bad = b'\x1b]8;;https://cap.example/1024\x1b\\CAP\x1b]8;;\x1b\\'
cap_ok = b'\x1b]8;;https://cap.example/0\x1b\\DUP\x1b]8;;\x1b\\'
data = (
    b'\x1b[H\x1b[2J' +
    open1 + b'https://text.example/visible' + close + b' plain\r\n' +
    open2 + b'LINK2' + close + b'\r\n' +
    bad + b'BAD' + close + b'\r\n' +
    b'plain2\r\n' +
    b'\x1b[5;1H' + open3 + b'OVER' + close + b'\x1b[5;1HX' +
    b'\x1b[6;1H' + open4 + b'ERASE' + close + b'\x1b[6;1H\x1b[5X' +
    b'\x1b[7;1H' + open5 + b'W' * 60 + b'R' + close +
    cap + b'\x1b]8;;\x1b\\' +
    b'\x1b[10;1H' + cap_bad +
    b'\x1b[11;1H' + cap_ok
)
os.write(1, data)
open(ready, 'w').close()
time.sleep(60)
PY

rm -f "$WORK/ready" "$WORK/opened"
PATH="$WORK/bin:$PATH" "$BIN" -g 60x12 -e \
  python3 "$WORK/child.py" "$WORK/ready" >"$WORK/st.log" 2>&1 &
STPID=$!

i=0
while [ ! -f "$WORK/ready" ] && [ "$i" -lt 50 ]; do
  i=$((i + 1))
  sleep 0.1
done
[ -f "$WORK/ready" ] || { echo "FAIL: child did not become ready"; exit 1; }

WID=
i=0
while [ -z "$WID" ] && [ "$i" -lt 50 ]; do
  WID=$(xdotool search --pid "$STPID" 2>/dev/null | head -n 1 || true)
  [ -n "$WID" ] || sleep 0.1
  i=$((i + 1))
done
[ -n "$WID" ] || { echo "FAIL: st window did not appear"; exit 1; }
sleep 0.35

eval "$(xdotool getwindowgeometry --shell "$WID")"
COLS=60
ROWS=12

fail() { echo "FAIL: $*"; exit 1; }

click_cell() {
  row=$1
  col=$2
  x=$(( (col * WIDTH + WIDTH / 2) / COLS ))
  y=$(( (row * HEIGHT + HEIGHT / 2) / ROWS ))
  xdotool mousemove --window "$WID" "$x" "$y"
  sleep 0.05
  xdotool keydown ctrl click 1 keyup ctrl
  sleep 0.05
}

wait_open() {
  expected=$1
  i=0
  while [ ! -f "$WORK/opened" ] && [ "$i" -lt 30 ]; do
    i=$((i + 1))
    sleep 0.1
  done
  [ -f "$WORK/opened" ] || fail "link was not opened: $expected"
  got=$(cat "$WORK/opened")
  [ "$got" = "$expected" ] || fail "expected [$expected], got [$got]"
}

expect_closed() {
  rm -f "$WORK/opened"
  "$@"
  sleep 0.35
  [ ! -f "$WORK/opened" ] || fail "unexpected link open: $(cat "$WORK/opened")"
}

# Ctrl+click linked text with params and an embedded ';' in the URI (ST form).
rm -f "$WORK/opened"
click_cell 0 1
wait_open 'https://example.com/path;with;semis'

# BEL-terminated link.
rm -f "$WORK/opened"
click_cell 1 1
wait_open 'http://example.org/bel'

# Closing OSC 8 must clear the active link on the same line.
expect_closed click_cell 0 30

# Non-http(s) schemes are ignored.
expect_closed click_cell 2 1

# Plain text has no link.
expect_closed click_cell 3 1
# Overwritten cell loses its link; remaining cells keep it.
expect_closed click_cell 4 0
rm -f "$WORK/opened"
click_cell 4 1
wait_open 'https://overwrite.example/'
# Erased cells lose their link.
expect_closed click_cell 5 1
# A wrapped link survives across both display rows.
rm -f "$WORK/opened"
click_cell 6 1
wait_open 'https://wrap.example/'
rm -f "$WORK/opened"
click_cell 7 0
wait_open 'https://wrap.example/'
# The 1024-link cap rejects new URIs but duplicate existing URIs still work.
expect_closed click_cell 9 1
rm -f "$WORK/opened"
click_cell 10 1
wait_open 'https://cap.example/0'

# Vi mode Enter opens the OSC 8 link under the cursor.
rm -f "$WORK/opened"
xdotool key --window "$WID" ctrl+shift+space
sleep 0.12
xdotool key --window "$WID" g
sleep 0.12
xdotool key --window "$WID" Return
wait_open 'https://example.com/path;with;semis'

# RIS must clear hyperlink ids stored in scrollback as well as the intern table.
kill "$STPID" 2>/dev/null || true
wait "$STPID" 2>/dev/null || true
STPID=

cat >"$WORK/child2.py" <<'PY'
import os, sys, time
ready = sys.argv[1]
old = b'\x1b]8;;https://old.example/\x1b\\OLD\x1b]8;;\x1b\\'
new = b'\x1b]8;;https://new.example/\x1b\\NEW\x1b]8;;\x1b\\'
os.write(1, b'\x1b[H\x1b[2J' + old + b'\r\n' * 15 + b'\x1bc' + new + b'\r\n')
open(ready, 'w').close()
time.sleep(60)
PY

rm -f "$WORK/ready" "$WORK/opened"
WID=
PATH="$WORK/bin:$PATH" "$BIN" -g 60x12 -e \
  python3 "$WORK/child2.py" "$WORK/ready" >"$WORK/st.log" 2>&1 &
STPID=$!
i=0
while [ ! -f "$WORK/ready" ] && [ "$i" -lt 50 ]; do
  i=$((i + 1))
  sleep 0.1
done
[ -f "$WORK/ready" ] || fail "child2 did not become ready"
i=0
while [ -z "$WID" ] && [ "$i" -lt 50 ]; do
  WID=$(xdotool search --pid "$STPID" 2>/dev/null | head -n 1 || true)
  [ -n "$WID" ] || sleep 0.1
  i=$((i + 1))
done
[ -n "$WID" ] || fail "st window did not appear"
sleep 0.35
eval "$(xdotool getwindowgeometry --shell "$WID")"

# Scroll back 4 lines (two plain wheel steps of 2) so the old OSC 8 line is row 0.
xdotool mousemove --window "$WID" $((WIDTH / 2)) $((HEIGHT / 2))
sleep 0.05
xdotool click 4
sleep 0.05
xdotool click 4
sleep 0.15
expect_closed click_cell 0 1

echo 'PASS: OSC 8 hyperlinks parsed and opened via Ctrl+click and Vi Enter'
