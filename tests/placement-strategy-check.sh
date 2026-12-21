#!/bin/sh
# Check that placement_strategy offsets are used when clearing the grid border.
# Builds a temporary copy of st with placement_strategy="center", resizes the
# window to leave a partial-cell gap, reloads the theme, and checks that the
# gap is cleared to the new background.
#
# Needs Xvfb, xrdb, xdotool, cc, make and python3-Xlib.
# Run: ./tests/placement-strategy-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:92}
ROOT=$(cd "$(dirname "$0")/.." && pwd)

for cmd in Xvfb xrdb xdotool cc make python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'import Xlib' 2>/dev/null ||
  { echo "SKIP: python3-Xlib not installed"; exit 0; }

BORDERPX=$(sed -n 's/^static int borderpx = \([0-9][0-9]*\);/\1/p' "$ROOT/config.h" | head -n 1)
[ -n "$BORDERPX" ] || { echo "FAIL: could not read borderpx"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-placement.XXXXXX")
STPID=
XVFBPID=
cleanup() {
  [ -n "$STPID" ] && kill "$STPID" 2>/dev/null || true
  [ -n "$XVFBPID" ] && kill "$XVFBPID" 2>/dev/null || true
  rm -rf "$WORK"
}
trap cleanup EXIT INT TERM

mkdir -p "$WORK/src"
cp "$ROOT"/Makefile "$ROOT"/config.mk "$ROOT"/*.c "$ROOT"/*.h "$WORK/src/"
cp -R "$ROOT"/colorschemes "$WORK/src/"
sed -i 's/static char \*placement_strategy = "top-left";/static char *placement_strategy = "center";/' \
  "$WORK/src/config.h"
grep -q 'placement_strategy = "center"' "$WORK/src/config.h" || {
  echo "FAIL: could not configure center placement"
  exit 1
}
make -C "$WORK/src" >"$WORK/build.log" 2>&1 || {
  echo "FAIL: placement build failed"
  cat "$WORK/build.log"
  exit 1
}
BIN="$WORK/src/st"

DISPLAY=$DISPLAY_NUM
export DISPLAY
Xvfb "$DISPLAY_NUM" -screen 0 1280x800x24 -nolisten tcp -noreset \
  >"$WORK/xvfb.log" 2>&1 &
XVFBPID=$!
i=0
until xrdb -query >/dev/null 2>&1; do
  i=$((i + 1))
  [ "$i" -lt 50 ] || { echo "FAIL: Xvfb did not start"; cat "$WORK/xvfb.log"; exit 1; }
  sleep 0.1
done

cat >"$WORK/old.xrdb" <<'EOF'
palette.color0: #15161e
palette.color1: #f7768e
palette.color2: #9ece6a
palette.color3: #e0af68
palette.color4: #7aa2f7
palette.color5: #bb9af7
palette.color6: #7dcfff
palette.color7: #a9b1d6
palette.color8: #414868
palette.color9: #ff899d
palette.color10: #9fe044
palette.color11: #faba4a
palette.color12: #8db0ff
palette.color13: #c7a9ff
palette.color14: #a4daff
palette.color15: #c0caf5
palette.background: #1a1b26
palette.foreground: #c0caf5
palette.cursor: #c0caf5
palette.reverse_cursor: #1a1b26
EOF
cat >"$WORK/new.xrdb" <<'EOF'
palette.color0: #b4b5b9
palette.color1: #f52a65
palette.color2: #587539
palette.color3: #8c6c3e
palette.color4: #2e7de9
palette.color5: #9854f1
palette.color6: #007197
palette.color7: #6172b0
palette.color8: #a1a6c5
palette.color9: #ff4774
palette.color10: #5c8524
palette.color11: #a27629
palette.color12: #358aff
palette.color13: #a463ff
palette.color14: #007ea8
palette.color15: #3760bf
palette.background: #e1e2e7
palette.foreground: #3760bf
palette.cursor: #3760bf
palette.reverse_cursor: #e1e2e7
EOF

cat >"$WORK/probe.py" <<'EOF'
import sys
from Xlib import X, display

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


cmd = sys.argv[1]
w = find_st()
if cmd == 'size':
    g = w.get_geometry()
    print(g.width, g.height)
elif cmd == 'resize':
    g = w.get_geometry()
    w.configure(width=g.width + int(sys.argv[2]),
                height=g.height + int(sys.argv[3]))
    d.sync()
    print(g.width, g.height)
elif cmd == 'pixel':
    t = root.translate_coords(w, 0, 0)
    img = root.get_image(t.x + int(sys.argv[2]), t.y + int(sys.argv[3]),
                         1, 1, X.ZPixmap, 0xffffffff)
    b = img.data
    print('%02x%02x%02x' % (b[2], b[1], b[0]))
EOF

xrdb -load "$WORK/old.xrdb"
"$BIN" -g 80x20 -e sleep 30 >"$WORK/st.log" 2>&1 &
STPID=$!

WID=
i=0
while [ -z "$WID" ] && [ "$i" -lt 50 ]; do
  WID=$(xdotool search --class st 2>/dev/null | head -n 1 || true)
  [ -n "$WID" ] || sleep 0.1
  i=$((i + 1))
done
[ -n "$WID" ] || { echo "FAIL: st window did not appear"; cat "$WORK/st.log"; exit 1; }
sleep 0.5

set -- $(python3 "$WORK/probe.py" size)
W=$1
H=$2
CW=$(( (W - 2 * BORDERPX) / 80 ))
CH=$(( (H - 2 * BORDERPX) / 20 ))
[ "$CW" -ge 3 ] && [ "$CH" -ge 3 ] || {
  echo "FAIL: unexpected cell size ${CW}x${CH}"
  exit 1
}

python3 "$WORK/probe.py" resize "$((CW - 1))" "$((CH - 1))" >/dev/null
sleep 0.3

HB=$(( (CW - 1) / 2 ))
VB=$(( (CH - 1) / 2 ))
[ "$HB" -ge 1 ] && [ "$VB" -ge 1 ] || {
  echo "FAIL: expected non-zero center offset (${HB}, ${VB})"
  exit 1
}

OLD_GAP=$(python3 "$WORK/probe.py" pixel 1 1)
[ "$OLD_GAP" = "171822" ] || {
  echo "FAIL: unexpected initial gap colour #$OLD_GAP"
  exit 1
}

xrdb -merge "$WORK/new.xrdb"
sleep 0.6
kill -0 "$STPID" 2>/dev/null || {
  echo "FAIL: st exited on theme change"; cat "$WORK/st.log"; exit 1
}

CELL=$(python3 "$WORK/probe.py" pixel "$((HB + 1))" "$((VB + 1))")
[ "$CELL" = "cacbcf" ] || {
  echo "FAIL: theme reload did not update cell background (#$CELL)"
  exit 1
}
GAP=$(python3 "$WORK/probe.py" pixel 1 1)
[ "$GAP" = "cacbcf" ] || {
  echo "FAIL: center placement gap was not cleared (#$GAP)"
  exit 1
}

echo "PASS: center placement border clearing uses grid offsets"
