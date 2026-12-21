#!/bin/sh
# Check that st answers DSR status report (CSI 5n) with CSI 0n, as used by
# zoxide's zsh interactive completion.
#
# Needs Xvfb, xrdb and python3.
# Run: ./tests/dsr-status-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:97}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-dsr.XXXXXX")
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

cat >"$WORK/probe.py" <<'EOF'
import os
import select
import sys
import termios
import tty

out = sys.argv[1]
old = termios.tcgetattr(0)
try:
    tty.setraw(0)
    os.write(1, b'\x1b[5n')
    r, _, _ = select.select([0], [], [], 1)
    reply = os.read(0, 64) if r else b''
finally:
    termios.tcsetattr(0, termios.TCSADRAIN, old)
with open(out, 'wb') as f:
    f.write(reply)
EOF

"$BIN" -e python3 "$WORK/probe.py" "$WORK/reply" >"$WORK/st.log" 2>&1 &
STPID=$!

i=0
while [ ! -s "$WORK/reply" ] && kill -0 "$STPID" 2>/dev/null && [ "$i" -lt 50 ]; do
  sleep 0.1
  i=$((i + 1))
done
kill "$STPID" 2>/dev/null || true
wait "$STPID" 2>/dev/null || true
STPID=

python3 - "$WORK/reply" <<'PY'
import os
import sys
raw = open(sys.argv[1], 'rb').read() if os.path.exists(sys.argv[1]) else b''
if b'\x1b[0n' not in raw:
    print('FAIL: missing DSR status reply, got %r' % raw)
    sys.exit(1)
print('PASS: DSR status report answered with CSI 0n')
PY
