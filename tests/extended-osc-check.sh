#!/bin/sh
# Check extended OSC protocols: colors (10/11/12) and silent no-op acceptance
# of state/pointer OSC sequences (7/9;4/22/133).
#
# Needs Xvfb, xrdb and python3-Xlib.
# Run: ./tests/extended-osc-check.sh [display]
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

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-extosc.XXXXXX")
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

cat >"$WORK/old.xrdb" <<'EOF'
palette.color0: #000000
palette.color1: #070d1d
palette.color2: #0e1a3a
palette.color3: #152757
palette.color4: #1c3474
palette.color5: #234191
palette.color6: #2a4eae
palette.color7: #315bcb
palette.color8: #3868e8
palette.color9: #3f7505
palette.color10: #468222
palette.color11: #4d8f3f
palette.color12: #549c5c
palette.color13: #5ba979
palette.color14: #62b696
palette.color15: #69c3b3
palette.background: #1a1b26
palette.foreground: #c0caf5
palette.cursor: #c0caf5
palette.reverse_cursor: #1a1b26
EOF
cat >"$WORK/new.xrdb" <<'EOF'
palette.color0: #000000
palette.color1: #070d1d
palette.color2: #0e1a3a
palette.color3: #152757
palette.color4: #1c3474
palette.color5: #234191
palette.color6: #2a4eae
palette.color7: #315bcb
palette.color8: #3868e8
palette.color9: #3f7505
palette.color10: #468222
palette.color11: #4d8f3f
palette.color12: #549c5c
palette.color13: #5ba979
palette.color14: #62b696
palette.color15: #69c3b3
palette.background: #e1e2e3
palette.foreground: #d1d2d3
palette.cursor: #a1a2a3
palette.reverse_cursor: #e1e2e3
EOF
xrdb -load "$WORK/old.xrdb"

cat >"$WORK/colors.py" <<'PY'
import hashlib
import os
import select
import sys
import termios
import time
import tty
from Xlib import X, display

outfile, ready, go = sys.argv[1:4]


def state_hash():
    dd = display.Display()
    ww = dd.create_resource_object('window', int(os.environ['WINDOWID'], 0))
    gg = ww.get_geometry()
    data = ww.get_image(0, 0, gg.width, gg.height, X.ZPixmap, 0xffffffff).data
    dd.close()
    return hashlib.sha256(bytes(data)).hexdigest()

def query(seq):
    os.write(1, seq)
    data = b''
    deadline = time.monotonic() + 1.0
    while time.monotonic() < deadline:
        r, _, _ = select.select([0], [], [], 0.05)
        if not r:
            if data:
                continue
            continue
        chunk = os.read(0, 4096)
        if not chunk:
            break
        data += chunk
        if b'\a' in chunk or b'\x1b\\' in chunk:
            break
    return data


def pixel():
    d = display.Display()
    root = d.screen().root
    wid = int(os.environ['WINDOWID'], 0)
    w = d.create_resource_object('window', wid)
    g = w.get_geometry()
    # Xvfb has no window manager; st is placed at the origin.
    img = root.get_image(g.width // 2, g.height // 2, 1, 1,
                         X.ZPixmap, 0xffffffff)
    b = img.data
    d.close()
    return bytes((b[2], b[1], b[0]))


def touch(path):
    open(path, 'w').close()


def wait(path):
    while not os.path.exists(path):
        time.sleep(0.01)


results = {}
old = termios.tcgetattr(0)
try:
    tty.setraw(0)
    os.write(1, b'\x1b[0m\x1b[2J\x1b[H')
    time.sleep(0.2)

    # Runtime state-only OSC protocols: valid and malformed forms.
    before_state = state_hash()
    state_seqs = [
        b'\x1b]7;file://host/tmp/st\x1b\\',
        b'\x1b]7;not-a-uri\x1b\\',
        b'\x1b]133;A\x1b\\',
        b'\x1b]133;B;k=v\x1b\\',
        b'\x1b]133;C\x1b\\',
        b'\x1b]133;D;0\x1b\\',
        b'\x1b]133;Z\x1b\\',
        b'\x1b]133;D;oops\x1b\\',
        b'\x1b]9;4;1;50\x1b\\',
        b'\x1b]9;4;3\x1b\\',
        b'\x1b]9;4;4;150\x1b\\',
        b'\x1b]9;4;2;10\x1b\\',
        b'\x1b]9;4;1\x1b\\',
        b'\x1b]9;4;9;1\x1b\\',
        b'\x1b]9;hello\x1b\\',
        b'\x1b]22;hand2\x1b\\',
        b'\x1b]22;default\x1b\\',
        b'\x1b]22;bogus\x1b\\',
        b'\x1b]22\x1b\\',
    ]
    for seq in state_seqs:
        os.write(1, seq)
        time.sleep(0.02)

    time.sleep(0.1)
    results['state_same'] = b'1' if state_hash() == before_state else b'0'

    for code in (10, 11, 12):
        results['init%d' % code] = query(b'\x1b]%d;?\a' % code)

    os.write(1, b'\x1b]10;#ff0000\x1b\\')
    os.write(1, b'\x1b]11;#00ff00\a')
    os.write(1, b'\x1b]12;#0000ff\x1b\\')
    time.sleep(0.2)
    for code in (10, 11, 12):
        results['set%d' % code] = query(b'\x1b]%d;?\a' % code)
    results['px_set'] = pixel()

    for seq in (b'\x1b]10;not-a-color\a', b'\x1b]11;#12\a',
                b'\x1b]12;bogus\x1b\\'):
        os.write(1, seq)
        time.sleep(0.02)
    for code in (10, 11, 12):
        results['bad%d' % code] = query(b'\x1b]%d;?\a' % code)

    os.write(1, b'\x1b]110\x1b\\')
    os.write(1, b'\x1b]111\a')
    os.write(1, b'\x1b]112\x1b\\')
    time.sleep(0.2)
    for code in (10, 11, 12):
        results['reset%d' % code] = query(b'\x1b]%d;?\a' % code)
    results['px_reset'] = pixel()

    touch(ready)
    wait(go)
    time.sleep(0.2)
    for code in (10, 11, 12):
        results['theme%d' % code] = query(b'\x1b]%d;?\a' % code)

    with open(outfile, 'w') as f:
        for k, v in sorted(results.items()):
            f.write('%s %s\n' % (k, v.hex()))
finally:
    termios.tcsetattr(0, termios.TCSADRAIN, old)
PY

wait_file() {
  i=0
  while [ ! -e "$1" ] && [ "$i" -lt 200 ]; do
    i=$((i + 1))
    sleep 0.05
  done
  [ -e "$1" ] || { echo "FAIL: timed out waiting for $1"; cat "$WORK/st.log" 2>/dev/null || true; exit 1; }
}

stop_st() {
  [ -n "$STPID" ] && kill "$STPID" 2>/dev/null || true
  [ -n "$STPID" ] && wait "$STPID" 2>/dev/null || true
  STPID=
}

rm -f "$WORK/out" "$WORK/ready" "$WORK/go"
"$BIN" -g 60x12 -e python3 "$WORK/colors.py" \
  "$WORK/out" "$WORK/ready" "$WORK/go" >"$WORK/st.log" 2>&1 &
STPID=$!
wait_file "$WORK/ready"
xrdb -merge "$WORK/new.xrdb"
sleep 0.5
touch "$WORK/go"
wait_file "$WORK/out"
stop_st

if grep -q 'erresc' "$WORK/st.log"; then
  echo "FAIL: unexpected escape error for extended OSC sequence"
  cat "$WORK/st.log"
  exit 1
fi

python3 - "$WORK/out" <<'PY'
import sys

got = {}
for line in open(sys.argv[1]):
    name, data = line.split()
    got[name] = bytes.fromhex(data)


def color(code, r, g, b):
    return b'\x1b]%d;rgb:%04x/%04x/%04x\a' % (code, r, g, b)


def check(name, want):
    if got.get(name) != want:
        raise SystemExit('FAIL: %s: expected %r, got %r' %
                         (name, want, got.get(name)))


check('init10', color(10, 0xc0c0, 0xcaca, 0xf5f5))
check('init11', color(11, 0x1a1a, 0x1b1b, 0x2626))
check('init12', color(12, 0xc0c0, 0xcaca, 0xf5f5))
check('set10', color(10, 0xffff, 0x0000, 0x0000))
check('set11', color(11, 0x0000, 0xffff, 0x0000))
check('set12', color(12, 0x0000, 0x0000, 0xffff))
check('bad10', color(10, 0xffff, 0x0000, 0x0000))
check('bad11', color(11, 0x0000, 0xffff, 0x0000))
check('bad12', color(12, 0x0000, 0x0000, 0xffff))
check('reset10', color(10, 0xc0c0, 0xcaca, 0xf5f5))
check('reset11', color(11, 0x1a1a, 0x1b1b, 0x2626))
check('reset12', color(12, 0xc0c0, 0xcaca, 0xf5f5))
check('theme10', color(10, 0xd1d1, 0xd2d2, 0xd3d3))
check('theme11', color(11, 0xe1e1, 0xe2e2, 0xe3e3))
check('theme12', color(12, 0xa1a1, 0xa2a2, 0xa3a3))
if got.get('px_set') != bytes((0, 229, 0)):
    raise SystemExit('FAIL: OSC 11 did not repaint background: %r' %
                     got.get('px_set'))
if got.get('px_reset') != bytes((0x17, 0x18, 0x22)):
    raise SystemExit('FAIL: OSC 111 did not restore background: %r' %
                     got.get('px_reset'))
if got.get('state_same') != b'1':
    raise SystemExit('FAIL: state-only OSC sequences changed screen/state: %r' % (got.get('state_same'),))
print('PASS: OSC color set/query/reset and theme reload work')
PY

echo "PASS: extended OSC colors and silent no-op acceptance work"
