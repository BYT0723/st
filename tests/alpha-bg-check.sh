#!/bin/sh
# Check that only default-background-matching cell backgrounds honor alpha and
# are emitted with premultiplied RGB (X11 ARGB32 compositor semantics).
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

cat >"$WORK/theme.xrdb" <<'EOF'
palette.background: #1a1b26
palette.foreground: #c0caf5
palette.cursor: #c0caf5
palette.reverse_cursor: #1a1b26
palette.color0: #15161e
EOF
xrdb -load "$WORK/theme.xrdb"

cat >"$WORK/child.py" <<'PY'
import sys, time
ready = sys.argv[1]
sys.stdout.write("   \r\n")
sys.stdout.write("\x1b[48;2;26;27;38m   \x1b[0m\r\n")
sys.stdout.write("\x1b[48;5;0m   \x1b[0m\r\n")
sys.stdout.write("\x1b[48;2;255;0;0m   \x1b[0m\r\n")
sys.stdout.flush()
open(ready, 'w').close()
time.sleep(30)
PY

"$BIN" -A 0.9 -g 40x10 -e python3 "$WORK/child.py" "$WORK/ready" \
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
pixels = []
for row in range(4):
    img = win.get_image(cw // 2, row * ch + ch // 2, 1, 1,
                        X.ZPixmap, 0xffffffff)
    b = img.data
    pixels.append((b[0], b[1], b[2], b[3]))
# Default and matching truecolor rows are transparent and premultiplied.
for row in (0, 1):
    bg, gr, rd, al = pixels[row]
    if al >= 255:
        print('FAIL: row %d background is opaque: %r' % (row, pixels[row]))
        sys.exit(1)
    if abs(bg - 0x22) > 2 or abs(gr - 0x18) > 2 or abs(rd - 0x17) > 2:
        print('FAIL: row %d background is not premultiplied: %r' %
              (row, pixels[row]))
        sys.exit(1)
if pixels[1] != pixels[0]:
    print('FAIL: matching truecolor pixel %r != default %r' %
          (pixels[1], pixels[0]))
    sys.exit(1)
if pixels[2] != (0x1e, 0x16, 0x15, 0xff):
    print('FAIL: indexed non-default background changed: %r' %
          (pixels[2],))
    sys.exit(1)
if pixels[3] != (0x00, 0x00, 0xff, 0xff):
    print('FAIL: truecolor non-default background changed: %r' %
          (pixels[3],))
    sys.exit(1)
print('PASS: only default-matching backgrounds honor alpha with premultiplied RGB')
PY
