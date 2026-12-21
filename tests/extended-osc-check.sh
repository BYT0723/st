#!/bin/sh
# Check extended OSC protocols: colors (10/11/12), runtime state (7/133/9;4),
# and mouse pointer shape (22).
#
# Needs Xvfb, xrdb, xdotool and python3-Xlib.
# Run: ./tests/extended-osc-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:86}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'from Xlib.ext import xfixes' 2>/dev/null ||
  { echo "SKIP: python3-Xlib Xfixes not installed"; exit 0; }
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

DISPLAY=$DISPLAY_NUM
export DISPLAY
Xvfb "$DISPLAY_NUM" -screen 0 640x480x24 -nolisten tcp -noreset \
  >"$WORK/xvfb.log" 2>&1 &
XVFBPID=$!
i=0
until xrdb -query >/dev/null 2>&1; do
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
import os
import select
import sys
import termios
import time
import tty
from Xlib import X, display

outfile, ready, go = sys.argv[1:4]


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
    ]
    for seq in state_seqs:
        os.write(1, seq)
        time.sleep(0.02)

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

cat >"$WORK/cursor.py" <<'PY'
import os
import sys
import time

# stdin is the pty; do not read it. Commands are hex escape sequences appended
# to cmd_file, acknowledged by appending to ack_file.
cmd_file, ack_file, ready_file = sys.argv[1:4]
open(ready_file, 'w').close()
last = 0
while True:
    try:
        lines = open(cmd_file).read().splitlines()
    except FileNotFoundError:
        lines = []
    while last < len(lines):
        os.write(1, bytes.fromhex(lines[last]))
        with open(ack_file, 'a') as f:
            f.write('%d\n' % last)
        last += 1
    time.sleep(0.01)
PY

cat >"$WORK/cursorhash.py" <<'PY'
import hashlib
import struct
from Xlib import display

d = display.Display()
d.xfixes_query_version()
img = d.xfixes_get_cursor_image(0)
raw = struct.pack('<HH', img.width, img.height)
raw += b''.join(struct.pack('<I', p) for p in img.cursor_image)
print(hashlib.sha256(raw).hexdigest())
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
if got.get('px_set') != bytes((0, 255, 0)):
    raise SystemExit('FAIL: OSC 11 did not repaint background: %r' %
                     got.get('px_set'))
if got.get('px_reset') != bytes((0x1a, 0x1b, 0x26)):
    raise SystemExit('FAIL: OSC 111 did not restore background: %r' %
                     got.get('px_reset'))
print('PASS: OSC color set/query/reset and theme reload work')
PY

rm -f "$WORK/ready"
: >"$WORK/cmd"
: >"$WORK/ack"
"$BIN" -g 60x12 -e python3 "$WORK/cursor.py" \
  "$WORK/cmd" "$WORK/ack" "$WORK/ready" >"$WORK/st.log" 2>&1 &
STPID=$!
wait_file "$WORK/ready"

WID=
i=0
while [ -z "$WID" ] && [ "$i" -lt 100 ]; do
  WID=$(xdotool search --pid "$STPID" 2>/dev/null | head -n 1 || true)
  [ -n "$WID" ] || sleep 0.05
  i=$((i + 1))
done
[ -n "$WID" ] || { echo "FAIL: st window not found"; cat "$WORK/st.log"; exit 1; }
eval "$(xdotool getwindowgeometry --shell "$WID")"
CELLX=$((WIDTH / 2))
CELLY=$((HEIGHT / 2))
xdotool mousemove --window "$WID" "$CELLX" "$CELLY" 2>/dev/null
sleep 0.2

CMD_N=0
send_cmd() {
  CMD_N=$((CMD_N + 1))
  printf '%s\n' "$1" >>"$WORK/cmd"
  i=0
  while [ "$(wc -l <"$WORK/ack" 2>/dev/null || echo 0)" -lt "$CMD_N" ] &&
        [ "$i" -lt 100 ]; do
    i=$((i + 1))
    sleep 0.02
  done
  sleep 0.15
}

cursor_hash() { python3 "$WORK/cursorhash.py" 2>/dev/null; }

HASH_DEFAULT=$(cursor_hash)
send_cmd 1b5d32323b68616e64321b5c   # OSC 22;hand2 ST
HASH_HAND2=$(cursor_hash)
if [ -z "$HASH_HAND2" ] || [ "$HASH_HAND2" = "$HASH_DEFAULT" ]; then
  echo "FAIL: OSC 22 hand2 did not change cursor"
  exit 1
fi

# A key press hides the pointer; the next motion restores the chosen shape.
xdotool key --window "$WID" a 2>/dev/null
sleep 0.15
HASH_HIDDEN=$(cursor_hash)
if [ "$HASH_HIDDEN" = "$HASH_HAND2" ]; then
  echo "FAIL: key press did not hide the pointer"
  exit 1
fi
xdotool mousemove --window "$WID" $((CELLX + 3)) $((CELLY + 2)) 2>/dev/null
sleep 0.15
HASH_RESTORED=$(cursor_hash)
if [ "$HASH_RESTORED" != "$HASH_HAND2" ]; then
  echo "FAIL: motion did not restore OSC 22 cursor"
  exit 1
fi

send_cmd 1b5d32323b64656661756c741b5c  # OSC 22;default ST
HASH_RESET=$(cursor_hash)
if [ "$HASH_RESET" != "$HASH_DEFAULT" ]; then
  echo "FAIL: OSC 22 default did not restore cursor"
  exit 1
fi

send_cmd 1b5d32323b68616e64321b5c       # OSC 22;hand2 ST
send_cmd 1b63                          # RIS
HASH_RIS=$(cursor_hash)
if [ "$HASH_RIS" != "$HASH_DEFAULT" ]; then
  echo "FAIL: RIS did not restore default cursor"
  exit 1
fi
stop_st

echo "PASS: extended OSC state, colors and pointer protocols work"
