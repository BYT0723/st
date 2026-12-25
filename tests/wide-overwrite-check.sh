#!/bin/sh
# Check that overwriting, inserting, deleting, erasing, or resizing cells
# never leaves half of a wide character behind in the grid or the pixmap.
#
# Needs Xvfb, xrdb, python3 and python3-Xlib.
# Run: ./tests/wide-overwrite-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:82}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'import Xlib' 2>/dev/null ||
  { echo "SKIP: python3-Xlib not installed"; exit 0; }
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-wide.XXXXXX")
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
palette.background: #000000
palette.foreground: #ffffff
palette.cursor: #ffffff
palette.reverse_cursor: #000000
EOF
xrdb -load "$WORK/theme.xrdb"

cat >"$WORK/child.py" <<'PY'
import os, sys, time, tty

work = sys.argv[1]
tty.setraw(0)
write = lambda b: os.write(1, b)

RED = (200, 30, 30)
GREEN = (30, 180, 60)
BLUE = (30, 30, 200)


def sgr(bg):
    return ('\x1b[0;38;2;255;255;255;48;2;%d;%d;%dm' % bg).encode()


def move(row, col):
    write(('\x1b[%d;%dH' % (row + 1, col + 1)).encode())


def put(row, col, bg, text):
    move(row, col)
    write(sgr(bg) + text.encode())


write(b'\x1b[?25l\x1b[0m\x1b[2J\x1b[H')

# Row 1: overwrite the leading half of a red wide glyph with a narrow blue
# glyph; the orphaned trailing half must become a blue blank cell.
put(1, 10, RED, '快')
put(1, 10, BLUE, 'A')

# Row 2: overwrite the trailing half of a red wide glyph with a narrow green
# glyph; the orphaned leading half must become a green blank cell.
put(2, 10, RED, '快')
put(2, 11, GREEN, 'B')

# Row 3: insert a narrow blue glyph on the trailing half of a red wide glyph.
# The old pair must be broken and its shifted trailing half must be blue blank.
put(3, 10, RED, '快')
put(3, 12, GREEN, 'Z')
move(3, 11)
write(sgr(BLUE) + b'\x1b[4hA\x1b[4l')

# Row 4: insert a narrow blue glyph at column 1 while a red wide glyph sits at
# the last two columns. Its dropped trailing half must not leave an orphan.
put(4, 38, RED, '快')
move(4, 0)
write(sgr(BLUE) + b'\x1b[4hA\x1b[4l')

# Row 5: ICH on the trailing half of a red wide glyph must erase both halves.
put(5, 10, RED, '快')
put(5, 12, GREEN, 'Z')
move(5, 11)
write(sgr(BLUE) + b'\x1b[1@')

# Row 6: ICH shifts a wide glyph off the right edge; the last column must not
# keep a half glyph.
put(6, 38, RED, '快')
move(6, 0)
write(sgr(BLUE) + b'\x1b[1@')

# Row 7: DCH with the cursor on the trailing half of a red wide glyph.
put(7, 10, RED, '快')
put(7, 12, GREEN, 'Z')
move(7, 11)
write(sgr(BLUE) + b'\x1b[1P')

# Row 8: DCH with the cursor on the leading half of a red wide glyph.
put(8, 10, RED, '快')
put(8, 12, GREEN, 'Z')
move(8, 10)
write(sgr(BLUE) + b'\x1b[1P')

# Row 9: ECH on either half of a red wide glyph must erase both halves.
put(9, 10, RED, '快')
move(9, 11)
write(sgr(BLUE) + b'\x1b[1X')
put(9, 20, RED, '快')
move(9, 20)
write(sgr(BLUE) + b'\x1b[1X')

# Row 10: EL from the trailing half of a red wide glyph must erase its lead.
put(10, 10, RED, '快')
move(10, 11)
write(sgr(BLUE) + b'\x1b[K')

# Row 11: resize moves the red wide glyph pair to the next line with padding
# in the last cell while the green wide glyph remains valid.
put(11, 30, GREEN, '宽')
put(11, 38, RED, '快')
move(11, 0)
write(sgr(BLUE))

open(os.path.join(work, 'ready'), 'w').close()
time.sleep(20)
PY

cat >"$WORK/probe.py" <<'PY'
import sys, time
from Xlib import X, display

stage = sys.argv[1]
d = display.Display()
root = d.screen().root

RED = (200, 30, 30)
GREEN = (30, 180, 60)
BLUE = (30, 30, 200)


def find_st():
    for w in root.query_tree().children:
        try:
            cls = w.get_wm_class()
        except Exception:
            cls = None
        if cls and 'st' in cls:
            return w
    raise SystemExit('FAIL: st window not found')


w = find_st()


def grab():
    g = w.get_geometry()
    img = w.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffffff)
    data = bytes(img.data)
    return g, data


def pixel(data, width, bpp, x, y):
    o = (y * width + x) * bpp
    return data[o + 2], data[o + 1], data[o]


def cell_pixels(data, width, bpp, cw, ch, row, col, ncols=1):
    for y in range(row * ch, (row + 1) * ch):
        for x in range(col * cw, (col + ncols) * cw):
            yield pixel(data, width, bpp, x, y)


def is_color(px, color, tol=6):
    return all(abs(px[i] - color[i]) <= tol for i in range(3))


def blank(data, width, bpp, cw, ch, row, col, color):
    return all(is_color(p, color) for p in
               cell_pixels(data, width, bpp, cw, ch, row, col))


def ink(data, width, bpp, cw, ch, row, col, color):
    return sum(1 for p in cell_pixels(data, width, bpp, cw, ch, row, col)
               if not is_color(p, color))


def fail(msg):
    print('FAIL: ' + msg)
    sys.exit(1)


def check_initial(data, width, bpp, cw, ch):
    if ink(data, width, bpp, cw, ch, 1, 10, BLUE) == 0:
        fail('row 1: narrow glyph was not rendered on blue')
    if not blank(data, width, bpp, cw, ch, 1, 11, BLUE):
        fail('row 1: overwritten wide trailing cell is not blue blank')

    if not blank(data, width, bpp, cw, ch, 2, 10, GREEN):
        fail('row 2: overwritten wide leading cell is not green blank')
    if ink(data, width, bpp, cw, ch, 2, 11, GREEN) == 0:
        fail('row 2: narrow glyph was not rendered on green')

    if not blank(data, width, bpp, cw, ch, 3, 10, BLUE):
        fail('row 3: insert on trailing half left leading cell wrong')
    if ink(data, width, bpp, cw, ch, 3, 11, BLUE) == 0:
        fail('row 3: inserted glyph was not rendered on blue')
    if not blank(data, width, bpp, cw, ch, 3, 12, BLUE):
        fail('row 3: insert on trailing half left shifted dummy wrong')
    if ink(data, width, bpp, cw, ch, 3, 13, GREEN) == 0:
        fail('row 3: shifted green glyph was not rendered')

    if ink(data, width, bpp, cw, ch, 4, 0, BLUE) == 0:
        fail('row 4: inserted glyph was not rendered on blue')
    if not blank(data, width, bpp, cw, ch, 4, 39, BLUE):
        fail('row 4: insert at end left orphan wide glyph in last cell')

    if not blank(data, width, bpp, cw, ch, 5, 10, BLUE):
        fail('row 5: ICH on trailing half left leading cell wrong')
    if not blank(data, width, bpp, cw, ch, 5, 11, BLUE):
        fail('row 5: ICH on trailing half left inserted cell wrong')
    if not blank(data, width, bpp, cw, ch, 5, 12, BLUE):
        fail('row 5: ICH shifted a stale trailing half')
    if ink(data, width, bpp, cw, ch, 5, 13, GREEN) == 0:
        fail('row 5: ICH shifted green glyph wrong')

    if not blank(data, width, bpp, cw, ch, 6, 39, BLUE):
        fail('row 6: ICH left orphan wide glyph in last cell')

    if not blank(data, width, bpp, cw, ch, 7, 10, BLUE):
        fail('row 7: DCH on trailing half left leading cell wrong')
    if ink(data, width, bpp, cw, ch, 7, 11, GREEN) == 0:
        fail('row 7: DCH on trailing half did not shift green glyph')

    if not blank(data, width, bpp, cw, ch, 8, 10, BLUE):
        fail('row 8: DCH on leading half left stale glyph in first cell')
    if ink(data, width, bpp, cw, ch, 8, 11, GREEN) == 0:
        fail('row 8: DCH on leading half did not shift green glyph')

    for col in (10, 11):
        if not blank(data, width, bpp, cw, ch, 9, col, BLUE):
            fail('row 9: ECH on trailing half left cell %d wrong' % col)
    for col in (20, 21):
        if not blank(data, width, bpp, cw, ch, 9, col, BLUE):
            fail('row 9: ECH on leading half left cell %d wrong' % col)

    if not blank(data, width, bpp, cw, ch, 10, 10, BLUE):
        fail('row 10: EL from trailing half left leading cell wrong')
    if not blank(data, width, bpp, cw, ch, 10, 11, BLUE):
        fail('row 10: EL from trailing half left first cell wrong')


if stage == 'initial':
    g, data = grab()
    width, height = g.width, g.height
    cw, ch = width // 40, height // 12
    bpp = len(data) // (width * height)
    check_initial(data, width, bpp, cw, ch)
elif stage == 'shrink':
    g, data = grab()
    cw, ch = g.width // 40, g.height // 12
    w.configure(width=g.width - cw, height=g.height)
    d.sync()
    time.sleep(0.5)
    g, data = grab()
    width, height = g.width, g.height
    cw, ch = width // 39, height // 12
    bpp = len(data) // (width * height)
    if not blank(data, width, bpp, cw, ch, 10, 38, BLUE):
        fail('row 10: resize shrink left orphan wide half in last cell')
    if ink(data, width, bpp, cw, ch, 10, 30, GREEN) == 0 and \
       ink(data, width, bpp, cw, ch, 10, 31, GREEN) == 0:
        fail('row 10: resize shrink erased a valid wide glyph')
    if ink(data, width, bpp, cw, ch, 11, 0, RED) == 0 and \
       ink(data, width, bpp, cw, ch, 11, 1, RED) == 0:
        fail('row 11: resize shrink did not move wide glyph pair intact')
else:
    raise SystemExit('unknown stage: ' + stage)
PY

"$BIN" -g 40x12 -e python3 "$WORK/child.py" "$WORK" >"$WORK/st.log" 2>&1 &
STPID=$!
i=0
while [ ! -f "$WORK/ready" ] && [ "$i" -lt 100 ]; do
  i=$((i + 1))
  sleep 0.05
done
[ -f "$WORK/ready" ] || { echo "FAIL: child did not finish"; cat "$WORK/st.log"; exit 1; }
sleep 0.25

python3 "$WORK/probe.py" initial
python3 "$WORK/probe.py" shrink
echo 'PASS: wide character cell mutations leave no stale halves'
