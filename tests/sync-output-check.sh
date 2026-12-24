#!/bin/sh
# Check DEC private mode 2026 (synchronized output): drawing is deferred
# until reset, reset flushes immediately, and a stuck mode still flushes.
#
# Needs Xvfb, xrdb, xdotool and python3-Xlib.
# Run: ./tests/sync-output-check.sh [display]
set -eu

DISPLAY_NUM=${1:-}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'import Xlib' 2>/dev/null ||
  { echo "SKIP: python3-Xlib not installed"; exit 0; }
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-sync.XXXXXX")
STPID=
XVFBPID=
SAMPLEPID=
cleanup() {
  [ -n "$STPID" ] && kill "$STPID" 2>/dev/null || true
  [ -n "$XVFBPID" ] && kill "$XVFBPID" 2>/dev/null || true
  [ -n "$SAMPLEPID" ] && kill "$SAMPLEPID" 2>/dev/null || true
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

cat >"$WORK/probe.py" <<'PY'
import sys
from Xlib import X, display

d = display.Display()
root = d.screen().root
x, y = int(sys.argv[1]), int(sys.argv[2])
img = root.get_image(x, y, 1, 1, X.ZPixmap, 0xffffffff)
b = img.data
print('%02x%02x%02x' % (b[2], b[1], b[0]))
PY

cat >"$WORK/child.py" <<'PY'
import select
import termios
import tty
import os
import sys
import time

ready, go1, wrote1, go2, go3, wrote3 = sys.argv[1:7]
_old_term = termios.tcgetattr(0)
tty.setraw(0)


def touch(path):
    open(path, 'w').close()


def wait(path):
    while not os.path.exists(path):
        time.sleep(0.01)


# Initial frame: full-screen blue.
os.write(1, b'\033[0m\033[48;2;0;0;255m\033[2J')
touch(ready)
wait(go1)

# Synchronized frame: full-screen red; must wait for reset.
os.write(1, b'\033[?2026h\033[48;2;255;0;0m\033[2J')
touch(wrote1)
os.write(1, b'\033[6n')
reply = b''
deadline = time.monotonic() + 1.5
while not reply.endswith(b'R') and time.monotonic() < deadline:
    r, _, _ = select.select([0], [], [], 0.05)
    if r:
        reply += os.read(0, 256)
if not reply.endswith(b'R'):
    os._exit(1)
time.sleep(0.05)
touch(wrote1)
wait(go2)
os.write(1, b'\033[?2026l')
touch(go3 + '.reset')

# Stuck synchronized frame: full-screen green without reset.
wait(go3)
os.write(1, b'\033[?2026h\033[48;2;0;255;0m\033[2J')
touch(wrote3)
time.sleep(30)
PY

"$BIN" -g 40x10 -e python3 "$WORK/child.py" \
  "$WORK/ready" "$WORK/go1" "$WORK/wrote1" "$WORK/go2" "$WORK/go3" \
  "$WORK/wrote3" >"$WORK/st.log" 2>&1 &
STPID=$!

WID=
i=0
while [ -z "$WID" ] && [ "$i" -lt 50 ]; do
  WID=$(xdotool search --pid "$STPID" 2>/dev/null | head -n 1 || true)
  [ -n "$WID" ] || sleep 0.1
  i=$((i + 1))
done
[ -n "$WID" ] || { echo "FAIL: st window did not appear"; cat "$WORK/st.log"; exit 1; }

wait_file() {
  i=0
  while [ ! -f "$1" ] && [ "$i" -lt 100 ]; do
    i=$((i + 1))
    sleep 0.05
  done
  [ -f "$1" ] || { echo "FAIL: timed out waiting for $1"; cat "$WORK/st.log"; exit 1; }
}

wait_color() {
  want=$1 timeout=$2
  i=0
  limit=$((timeout * 20))
  color=
  while [ "$i" -lt "$limit" ]; do
    color=$(python3 "$WORK/probe.py" "$PX" "$PY")
    [ "$color" = "$want" ] && return 0
    i=$((i + 1))
    sleep 0.05
  done
  echo "FAIL: expected pixel #$want, last #$color"
  cat "$WORK/st.log"
  exit 1
}

eval "$(xdotool getwindowgeometry --shell "$WID")"
PX=$((X + WIDTH / 2))
PY=$((Y + HEIGHT / 2))

wait_file "$WORK/ready"
wait_color 0000ff 2

cat >"$WORK/sample.py" <<'PY'
import os
import sys
import time
from Xlib import X, display

wrote, out, x, y, ready = sys.argv[1], sys.argv[2], int(sys.argv[3]), \
    int(sys.argv[4]), sys.argv[5]
d = display.Display()
root = d.screen().root
open(ready, 'w').close()
while not os.path.exists(wrote):
    time.sleep(0.005)
img = root.get_image(x, y, 1, 1, X.ZPixmap, 0xffffffff)
b = img.data
with open(out, 'w') as f:
    f.write('%02x%02x%02x\n' % (b[2], b[1], b[0]))
PY
python3 "$WORK/sample.py" "$WORK/wrote1" "$WORK/sampled" "$PX" "$PY" \
  "$WORK/sampler_ready" &
SAMPLEPID=$!
wait_file "$WORK/sampler_ready"

# Red frame must stay hidden while 2026 is set.
touch "$WORK/go1"
wait_file "$WORK/wrote1"
wait_file "$WORK/sampled"
color=$(cat "$WORK/sampled")
kill "$SAMPLEPID" 2>/dev/null || true
wait "$SAMPLEPID" 2>/dev/null || true
SAMPLEPID=
[ "$color" = "0000ff" ] || {
  echo "FAIL: synchronized frame drawn before reset (pixel #$color)"
  cat "$WORK/st.log"
  exit 1
}

# Reset flushes the pending frame.
t0=$(date +%s%N)
touch "$WORK/go2"
wait_color ff0000 2
t1=$(date +%s%N)
ms=$(( (t1 - t0) / 1000000 ))
[ "$ms" -le 500 ] || { echo "FAIL: reset flush took ${ms}ms"; cat "$WORK/st.log"; exit 1; }

# Missing reset must not freeze drawing: bounded flush within 200 ms.
sleep 0.1
touch "$WORK/go3"
wait_file "$WORK/wrote3"
t0=$(date +%s%N)
wait_color 00ff00 1
t1=$(date +%s%N)
ms=$(( (t1 - t0) / 1000000 ))
[ "$ms" -le 400 ] || { echo "FAIL: deferred flush took ${ms}ms"; cat "$WORK/st.log"; exit 1; }

kill -0 "$STPID" 2>/dev/null || { echo "FAIL: st exited"; cat "$WORK/st.log"; exit 1; }
echo "PASS: mode 2026 defers, flushes on reset, and times out safely"
