#!/bin/sh
# Check that configured alpha applies to explicit truecolor and indexed cell
# backgrounds, not only the default background.
#
# Needs Xvfb, xrdb, xdotool, python3 and python3-Xlib.
# Run: ./tests/alpha-bg-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:88}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'import Xlib' 2>/dev/null ||
  { echo "SKIP: python3-Xlib not installed"; exit 0; }
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-alpha.XXXXXX")
STPID=
XVFBPID=
cleanup() {
  [ -n "$STPID" ] && kill "$STPID" 2>/dev/null || true
  [ -n "$XVFBPID" ] && kill "$XVFBPID" 2>/dev/null || true
  rm -rf "$WORK"
}
trap cleanup EXIT INT TERM

DISPLAY=$DISPLAY_NUM
export DISPLAY
Xvfb "$DISPLAY_NUM" -screen 0 800x600x24 -nolisten tcp -noreset \
  >"$WORK/xvfb.log" 2>&1 &
XVFBPID=$!
i=0
until xrdb -query >/dev/null 2>&1; do
  i=$((i + 1))
  [ "$i" -lt 50 ] || { echo "FAIL: Xvfb did not start"; cat "$WORK/xvfb.log"; exit 1; }
  sleep 0.1
done

cat >"$WORK/child.py" <<'PY'
import sys, time
ready = sys.argv[1]
sys.stdout.write("   \r\n")
sys.stdout.write("\x1b[48;2;26;27;38m   \x1b[0m\r\n")
sys.stdout.write("\x1b[48;5;0m   \x1b[0m\r\n")
sys.stdout.flush()
open(ready, 'w').close()
time.sleep(30)
PY

"$BIN" -g 40x10 -e python3 "$WORK/child.py" "$WORK/ready" \
  >"$WORK/st.log" 2>&1 &
STPID=$!
i=0
while [ ! -f "$WORK/ready" ] && [ "$i" -lt 80 ]; do
  i=$((i + 1))
  sleep 0.1
done
[ -f "$WORK/ready" ] || { echo "FAIL: child did not start"; cat "$WORK/st.log"; exit 1; }
sleep 0.35

python3 - <<'PY'
import sys
from Xlib import X, display

d = display.Display()
root = d.screen().root
win = None
for w in root.query_tree().children:
    try:
        cls = w.get_wm_class()
    except Exception:
        cls = None
    if cls and 'st' in cls:
        win = w
        break
if win is None:
    print('FAIL: st window not found')
    sys.exit(1)

g = win.get_geometry()
cw = g.width // 40
ch = g.height // 10
alphas = []
for row in range(3):
    img = win.get_image(cw // 2, row * ch + ch // 2, 1, 1,
                        X.ZPixmap, 0xffffffff)
    b = img.data
    alphas.append(b[3] if isinstance(b[3], int) else b[3][0])
if alphas[0] >= 255:
    print('FAIL: default background is opaque: %r' % (alphas,))
    sys.exit(1)
if alphas[1] != alphas[0]:
    print('FAIL: truecolor background alpha %d != default %d' %
          (alphas[1], alphas[0]))
    sys.exit(1)
if alphas[2] != alphas[0]:
    print('FAIL: indexed background alpha %d != default %d' %
          (alphas[2], alphas[0]))
    sys.exit(1)
print('PASS: explicit cell backgrounds honor configured alpha')
PY
