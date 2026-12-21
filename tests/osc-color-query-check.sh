#!/bin/sh
# Check that st answers OSC 10/11 color queries with the current palette,
# rejects out-of-range OSC 4 color indices, and keeps working after a live
# xrdb update.
#
# Needs Xvfb, xrdb and python3.
# Run: ./tests/osc-color-query-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:95}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-osc.XXXXXX")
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

cat >"$WORK/query.py" <<'EOF'
import os
import select
import sys
import termios
import time
import tty

out, ready, go = sys.argv[1:4]

def query(code):
    os.write(1, b'\x1b]' + code + b';?\x07')
    buf = b''
    deadline = time.time() + 1
    while time.time() < deadline:
        r, _, _ = select.select([0], [], [], max(0, deadline - time.time()))
        if not r:
            break
        buf += os.read(0, 4096)
        if b'\x07' in buf or b'\x1b\\' in buf:
            break
    return buf

def set_color(index, spec):
    os.write(1, b'\x1b]4;' + str(index).encode() + b';' + spec + b'\x07')

def run_queries(codes):
    old = termios.tcgetattr(0)
    try:
        tty.setraw(0)
        set_color(260, b'rgb:1234/5678/9abc')
        return [query(c) for c in codes]
    finally:
        termios.tcsetattr(0, termios.TCSADRAIN, old)

replies = run_queries([b'10', b'11'])
with open(out, 'wb') as f:
    f.write(b'\n'.join(r for r in replies if r))
open(ready, 'w').close()

deadline = time.time() + 10
while not os.path.exists(go) and time.time() < deadline:
    time.sleep(0.05)

replies = run_queries([b'11'])
with open(out, 'ab') as f:
    f.write(b'\n')
    f.write(b''.join(r for r in replies if r))
EOF

xrdb -load "$WORK/old.xrdb"
"$BIN" -e python3 "$WORK/query.py" \
  "$WORK/replies" "$WORK/ready" "$WORK/go" >"$WORK/st.log" 2>&1 &
STPID=$!

i=0
while [ ! -f "$WORK/ready" ] && [ "$i" -lt 50 ]; do
  sleep 0.1
  i=$((i + 1))
done
[ -f "$WORK/ready" ] || {
  echo "FAIL: color query did not finish"; cat "$WORK/st.log"; exit 1
}

xrdb -merge "$WORK/new.xrdb"
sleep 0.5
: >"$WORK/go"
wait "$STPID" || { echo "FAIL: st exited with error"; cat "$WORK/st.log"; exit 1; }
STPID=

grep -q 'erresc: invalid color j=260' "$WORK/st.log" || {
  echo "FAIL: out-of-range OSC 4 color index was not rejected"
  cat "$WORK/st.log"
  exit 1
}

python3 - "$WORK/replies" <<'PY'
import sys
raw = open(sys.argv[1], 'rb').read()
expected = [
    b'\x1b]10;rgb:c0c0/caca/f5f5\x07',
    b'\x1b]11;rgb:1a1a/1b1b/2626\x07',
    b'\x1b]11;rgb:e1e1/e2e2/e7e7\x07',
]
for reply in expected:
    if reply not in raw:
        print('FAIL: missing reply %r in %r' % (reply, raw))
        sys.exit(1)
print('PASS: OSC 10/11 color queries match current palette')
PY
