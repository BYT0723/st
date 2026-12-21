#!/bin/sh
# Check that Vi search highlights are rebuilt after streaming output stops and
# that the deferred repaint matches a full redraw.
#
# Needs Xvfb, xdotool, python3 and python3-Xlib.
# Run: ./tests/vi-search-stream-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:83}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'import Xlib' 2>/dev/null ||
  { echo "SKIP: python3-Xlib not installed"; exit 0; }
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-vi-stream.XXXXXX")
STPID=
XVFBPID=
WID=
cleanup() {
  [ -n "$STPID" ] && kill "$STPID" 2>/dev/null || true
  [ -n "$XVFBPID" ] && kill "$XVFBPID" 2>/dev/null || true
  rm -rf "$WORK"
}
trap cleanup EXIT INT TERM

DISPLAY=$DISPLAY_NUM
export DISPLAY
Xvfb "$DISPLAY_NUM" -screen 0 1024x768x24 -nolisten tcp -noreset \
  >"$WORK/xvfb.log" 2>&1 &
XVFBPID=$!
i=0
until xrdb -query >/dev/null 2>&1; do
  i=$((i + 1))
  [ "$i" -lt 50 ] || { echo "FAIL: Xvfb did not start"; cat "$WORK/xvfb.log"; exit 1; }
  sleep 0.1
done

cat >"$WORK/child.py" <<'PY'
import os, sys, time

work = sys.argv[1]
lines = ['line %02d needle marker' % i for i in range(1, 31)]
os.write(1, ('\r\n'.join(lines) + '\r\n').encode())
open(os.path.join(work, 'ready'), 'w').close()
while not os.path.exists(os.path.join(work, 'go')):
    time.sleep(0.01)
for i in range(40):
    os.write(1, ('stream %02d needle payload\r\n' % i).encode())
    time.sleep(0.02)
open(os.path.join(work, 'done'), 'w').close()
time.sleep(20)
PY

cat >"$WORK/probe.py" <<'PY'
import sys, time
from Xlib import X, display

mode = sys.argv[1]
path = sys.argv[2]

if mode == 'diff':
    a = open(path, 'rb').read()
    b = open(sys.argv[3], 'rb').read()
    if len(a) != len(b):
        print('FAIL: screenshot sizes differ')
        sys.exit(1)
    pixels = sum(a[i:i + 4] != b[i:i + 4] for i in range(0, len(a), 4))
    print(pixels)
    sys.exit(0)

d = display.Display()
root = d.screen().root


def find_st():
    for w in root.query_tree().children:
        try:
            cls = w.get_wm_class()
        except Exception:
            cls = None
        if cls and 'st' in cls:
            return w
    raise SystemExit('st window not found')


w = find_st()
g = w.get_geometry()
if mode == 'redraw':
    w.clear_area(0, 0, g.width, g.height, True)
    d.sync()
    time.sleep(0.15)
img = w.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffffff).data
open(path, 'wb').write(img)
PY

fail() { echo "FAIL: $*"; exit 1; }
key() { xdotool key --window "$WID" "$@" 2>/dev/null; sleep 0.08; }
typ() { xdotool type --window "$WID" --delay 12 "$1" 2>/dev/null; sleep 0.12; }

"$BIN" -g 80x24 -e python3 "$WORK/child.py" "$WORK" \
  >"$WORK/st.log" 2>&1 &
STPID=$!

i=0
while [ ! -f "$WORK/ready" ]; do
  i=$((i + 1))
  [ "$i" -lt 100 ] || { echo "FAIL: child did not become ready"; cat "$WORK/st.log"; exit 1; }
  sleep 0.05
done
i=0
while [ -z "$WID" ] && [ "$i" -lt 50 ]; do
  WID=$(xdotool search --pid "$STPID" 2>/dev/null | head -n 1 || true)
  [ -n "$WID" ] || sleep 0.1
  i=$((i + 1))
done
[ -n "$WID" ] || fail "st window did not appear"
sleep 0.35

# Enter Vi mode and start a search that matches visible lines.
key ctrl+shift+space
key slash
typ 'needle'
key Return
sleep 0.2

# Stream output while the search is active; the full-scrollback rebuild is
# deferred until output has been idle for a short period.
touch "$WORK/go"
i=0
while [ ! -f "$WORK/done" ]; do
  i=$((i + 1))
  [ "$i" -lt 150 ] || fail "child stream did not finish"
  sleep 0.05
done
sleep 0.4

python3 "$WORK/probe.py" capture "$WORK/after-idle.raw"
python3 "$WORK/probe.py" redraw "$WORK/full-redraw.raw"
cmp -s "$WORK/after-idle.raw" "$WORK/full-redraw.raw" ||
  fail "deferred search repaint differs from full redraw"

# Replacing the pattern with one that cannot match must remove highlights.
key slash
typ 'nomatchxyz'
key Return
sleep 0.25
python3 "$WORK/probe.py" capture "$WORK/no-match.raw"
pixels=$(python3 "$WORK/probe.py" diff "$WORK/after-idle.raw" "$WORK/no-match.raw")
[ "$pixels" -gt 500 ] ||
  fail "search highlights were not painted after idle (changed pixels: $pixels)"

kill "$STPID" 2>/dev/null || true
STPID=
echo "PASS: vi search streaming repaint check (highlight pixels: $pixels)"
