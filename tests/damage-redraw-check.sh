#!/bin/sh
# Check that copying only damaged regions produces the same image as a full
# redraw after localized updates.
#
# Needs Xvfb, xrdb, python3 and python3-Xlib.
# Run: ./tests/damage-redraw-check.sh [display]
set -eu

DISPLAY_NUM=${1:-}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'import Xlib' 2>/dev/null ||
  { echo "SKIP: python3-Xlib not installed"; exit 0; }
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-damage.XXXXXX")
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
  Xvfb "$DISPLAY_NUM" -screen 0 1024x768x24 -nolisten tcp -noreset \
    >"$WORK/xvfb.log" 2>&1 &
  XVFBPID=$!
else
  : >"$WORK/display"
  Xvfb -displayfd 3 -screen 0 1024x768x24 -nolisten tcp -noreset \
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

cat >"$WORK/theme.xrdb" <<'EOF'
palette.color0: #101010
palette.color1: #cc0000
palette.color2: #00cc00
palette.color3: #cccc00
palette.color4: #0000cc
palette.color5: #cc00cc
palette.color6: #00cccc
palette.color7: #cccccc
palette.color8: #555555
palette.color9: #ff5555
palette.color10: #55ff55
palette.color11: #ffff55
palette.color12: #5555ff
palette.color13: #ff55ff
palette.color14: #55ffff
palette.color15: #ffffff
palette.background: #1a1b26
palette.foreground: #c0caf5
palette.cursor: #c0caf5
palette.reverse_cursor: #1a1b26
EOF
xrdb -load "$WORK/theme.xrdb"

cat >"$WORK/child.py" <<'PY'
import os, sys, termios, time, tty

work = sys.argv[1]
tty.setraw(0)


def wait_go(name):
    go = os.path.join(work, name + '.go')
    while not os.path.exists(go):
        time.sleep(0.02)


def done(name):
    open(os.path.join(work, name + '.ready'), 'w').close()


def write(data):
    view = memoryview(data)
    while view:
        n = os.write(1, view)
        view = view[n:]


rows = []
for r in range(1, 29):
    fg = (r * 37) % 256, (r * 53) % 256, (r * 71) % 256
    bg = (r * 13) % 96, (r * 17) % 96, (r * 19) % 96
    s = '\x1b[%d;1H\x1b[0;38;2;%d;%d;%d;48;2;%d;%d;%dmrow %02d' % ((r,) + fg + bg + (r,))
    if r % 4 == 0:
        s += '\x1b[4;38;2;255;120;40m underlined\x1b[0m'
    if r % 5 == 0:
        s += '\x1b[2m faint\x1b[0m'
    if r % 6 == 0:
        s += '\x1b[7m reverse\x1b[0m'
    s += '\x1b[0m'
    rows.append(s)

write(('\x1b[2J\x1b[H' + ''.join(rows) +
       '\x1b[12;8Hinitial cursor').encode())
done('init')

wait_go('sparse')
write(('\x1b[3;1H\x1b[0;38;2;250;220;60;48;2;30;20;40m'
       '\x1b[2Ksparse row three\x1b[0m'
       '\x1b[7;12H\x1b[0;4;38;2;80;240;200mchanged\x1b[0m'
       '\x1b[20;5Hmove cursor here').encode())
done('sparse')

wait_go('erase')
write(('\x1b[5;6H\x1b[K'
       '\x1b[9;1H\x1b[0;4;9;38;2;255;80;0;48;2;20;30;40m'
       'underline and strike\x1b[0m'
       '\x1b[14;10H\x1b[2X\x1b[0m').encode())
done('erase')

wait_go('sixel')
write(('\x1b[4;4H'
       '\x1bPq"1;1;96;48'
       '#1;2;100;0;0#2;2;0;100;0#3;2;0;0;100'
       '#1!16~-#2!16~-#3!16~-#1!16~-'
       '#2!16~-#3!16~-#1!16~-#2!16~'
       '\x1b\\').encode())
done('sixel')

wait_go('sixel_erase')
write(('\x1b[4;4H\x1b[48;2;10;70;50m'
       '          \x1b[0m'
       '\x1b[26;3Hafter sixel erase block').encode())
done('sixel_erase')

wait_go('scroll')
write(('\x1b[30;1H\n'
       '\x1b[28;1H\x1b[0;38;2;180;160;255mnew bottom line after scroll\x1b[0m').encode())
done('scroll')

wait_go('alt')
write(('\x1b[?1049h\x1b[2J\x1b[H'
       '\x1b[8;15H\x1b[0;38;2;90;220;120;48;2;10;20;30malt screen text\x1b[0m').encode())
done('alt')

wait_go('altback')
write(b'\x1b[?1049l')
done('altback')

time.sleep(20)
PY

cat >"$WORK/probe.py" <<'PY'
import sys, time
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


w = find_st()
g = w.get_geometry()
first = w.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffffff).data

w.clear_area(0, 0, g.width, g.height, True)
d.sync()
time.sleep(0.15)

second = w.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffffff).data
if len(first) != len(second):
    print('FAIL: partial and full image sizes differ: %d != %d' %
          (len(first), len(second)))
    sys.exit(1)
diffs = [i for i in range(len(first)) if first[i] != second[i]]
if diffs:
    i = diffs[0] - (diffs[0] % 4)
    print('FAIL: partial and full redraw differ at pixel (%d,%d): %r != %r' %
          ((i // 4) % g.width, (i // 4) // g.width,
           bytes(first[i:i + 4]), bytes(second[i:i + 4])))
    sys.exit(1)
print('PASS: partial redraw matches full redraw (%dx%d)' % (g.width, g.height))
PY

wait_ready() {
  i=0
  while [ ! -f "$WORK/$1.ready" ]; do
    i=$((i + 1))
    [ "$i" -lt 100 ] || { echo "FAIL: timeout waiting for $1"; cat "$WORK/st.log"; exit 1; }
    sleep 0.05
  done
}

check() {
  sleep 0.15
  out=$(python3 "$WORK/probe.py" 2>&1) || { echo "FAIL [$1]: $out"; exit 1; }
  printf '%s [%s]\n' "$out" "$1"
}

"$BIN" -g 100x30 -e python3 "$WORK/child.py" "$WORK" \
  >"$WORK/st.log" 2>&1 &
STPID=$!
wait_ready init
check init
for step in sparse erase sixel sixel_erase scroll alt altback; do
  touch "$WORK/$step.go"
  wait_ready "$step"
  check "$step"
done

python3 "$WORK/probe.py" >/dev/null 2>&1 || true
kill "$STPID" 2>/dev/null || true
STPID=
echo 'PASS: damage-region redraw check'
