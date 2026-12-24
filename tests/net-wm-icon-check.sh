#!/bin/sh
# Check that st publishes a 32x32 _NET_WM_ICON matching st_icon.h.
# Needs Xvfb, xrdb, xdotool and python3-Xlib.
# Run: ./tests/net-wm-icon-check.sh [display]
set -eu

DISPLAY_NUM=${1:-}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}
ICON_HEADER=$ROOT/st_icon.h

for cmd in Xvfb xrdb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'import Xlib' 2>/dev/null ||
  { echo "SKIP: python3-Xlib not installed"; exit 0; }
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-icon.XXXXXX")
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
  Xvfb "$DISPLAY_NUM" -screen 0 1280x800x24 -nolisten tcp -noreset \
    >"$WORK/xvfb.log" 2>&1 &
  XVFBPID=$!
else
  : >"$WORK/display"
  Xvfb -displayfd 3 -screen 0 1280x800x24 -nolisten tcp -noreset \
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

cat >"$WORK/checkicon.py" <<'EOF'
import re
import sys
from Xlib import Xatom, display

d = display.Display()
win = d.create_resource_object('window', int(sys.argv[1], 0))
prop = win.get_full_property(d.intern_atom('_NET_WM_ICON'), Xatom.CARDINAL, 4096)
if prop is None:
    print('FAIL: _NET_WM_ICON property missing')
    sys.exit(1)
if prop.format != 32:
    print('FAIL: _NET_WM_ICON format is %s, expected 32' % prop.format)
    sys.exit(1)
actual = [int(v) for v in prop.value]
with open(sys.argv[2]) as f:
    expected = [int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]+', f.read())]
if len(expected) != 2 + 32 * 32:
    print('FAIL: unexpected st_icon.h value count %d' % len(expected))
    sys.exit(1)
if actual != expected:
    print('FAIL: _NET_WM_ICON values differ from st_icon.h (%d vs %d)' %
          (len(actual), len(expected)))
    sys.exit(1)
pixels = actual[2:]
opaque = sum(1 for p in pixels if (p >> 24) == 0xff)
transparent = sum(1 for p in pixels if (p >> 24) == 0)
if actual[0] != 32 or actual[1] != 32 or transparent == 0 or opaque < 200:
    print('FAIL: invalid icon dims/coverage %dx%d opaque=%d transparent=%d' %
          (actual[0], actual[1], opaque, transparent))
    sys.exit(1)
print('PASS: _NET_WM_ICON %dx%d, %d opaque, %d transparent' %
      (actual[0], actual[1], opaque, transparent))
EOF

"$BIN" -g 80x20 -e sh -c 'exec sleep 30' >"$WORK/st.log" 2>&1 &
STPID=$!

WID=
i=0
while [ -z "$WID" ] && [ "$i" -lt 30 ]; do
  WID=$(xdotool search --pid "$STPID" 2>/dev/null | head -n 1 || true)
  [ -n "$WID" ] || sleep 0.1
  i=$((i + 1))
done
[ -n "$WID" ] || { echo "FAIL: st window did not appear"; cat "$WORK/st.log"; exit 1; }
python3 "$WORK/checkicon.py" "$WID" "$ICON_HEADER"
