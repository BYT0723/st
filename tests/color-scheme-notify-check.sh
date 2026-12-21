#!/bin/sh
# Check DEC mode 2031, color-scheme query (996) and theme-change notifications.
# Needs Xvfb, xrdb and python3.
# Run: ./tests/color-scheme-notify-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:96}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-scheme.XXXXXX")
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

cat >"$WORK/dark.xrdb" <<'EOF'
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
cat >"$WORK/light.xrdb" <<'EOF'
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

cat >"$WORK/child.py" <<'EOF'
import os
import select
import sys
import termios
import time
import tty

log, ready1, ready3 = sys.argv[1:4]


def note(msg):
    with open(log, 'a') as f:
        f.write(msg + '\n')


def touch(path):
    open(path, 'w').close()


def read_avail(timeout):
    r, _, _ = select.select([0], [], [], max(0, timeout))
    if not r:
        return b''
    data = os.read(0, 4096)
    if not data:
        raise EOFError('pty closed')
    return data


def expect(query, expected, label, timeout=3):
    if query:
        os.write(1, query)
    buf = b''
    deadline = time.time() + timeout
    while expected not in buf:
        if time.time() >= deadline:
            raise AssertionError('%s: timed out waiting for %r, got %r' %
                                 (label, expected, buf))
        buf += read_avail(deadline - time.time())
    return buf


old = termios.tcgetattr(0)
try:
    tty.setraw(0)
    expect(b'\x1b[?2031$p', b'\x1b[?2031;2$y', 'DECRQM before enable')
    expect(b'\x1b[?996n', b'\x1b[?997;1n', '996 dark')
    os.write(1, b'\x1b[?2031h')
    expect(b'', b'\x1b[?997;1n', 'initial report on enable')
    os.write(1, b'\x1b[?2031h')
    buf = expect(b'\x1b[?2031$p', b'\x1b[?2031;1$y', 'DECRQM after enable')
    assert b'\x1b[?997;' not in buf, \
        'duplicate initial report on repeated enable: %r' % buf
    expect(b'\x1b[?996n', b'\x1b[?997;1n', '996 enabled dark')
    touch(ready1)
    expect(b'', b'\x1b[?997;2n', 'unsolicited light notification')
    expect(b'\x1b[?996n', b'\x1b[?997;2n', '996 light')
    os.write(1, b'\x1b[?2031l')
    expect(b'\x1b[?2031$p', b'\x1b[?2031;2$y', 'DECRQM after disable')
    expect(b'\x1b[?996n', b'\x1b[?997;2n', '996 disabled light')
    touch(ready3)
    extra = b''
    deadline = time.time() + 1.5
    while time.time() < deadline:
        extra += read_avail(deadline - time.time())
    assert b'\x1b[?997;' not in extra, \
        'notification received while mode disabled: %r' % extra
    expect(b'\x1b[?996n', b'\x1b[?997;1n', '996 disabled dark')
    note('PASS: mode 2031, 996 query and live 997 notifications work')
except Exception as e:
    note('FAIL: %s' % e)
    sys.exit(1)
finally:
    termios.tcsetattr(0, termios.TCSADRAIN, old)
EOF

wait_ready() {
  path=$1
  i=0
  while [ ! -f "$path" ]; do
    kill -0 "$STPID" 2>/dev/null || {
      wait "$STPID" 2>/dev/null || true
      cat "$WORK/result.log" 2>/dev/null || true
      echo "FAIL: child exited before $(basename "$path")"
      exit 1
    }
    i=$((i + 1))
    [ "$i" -lt 100 ] || { echo "FAIL: timed out waiting for $(basename "$path")"; cat "$WORK/result.log" 2>/dev/null || true; exit 1; }
    sleep 0.05
  done
}

xrdb -load "$WORK/dark.xrdb"
"$BIN" -e python3 "$WORK/child.py" "$WORK/result.log" "$WORK/ready1" "$WORK/ready3" \
  >"$WORK/st.log" 2>&1 &
STPID=$!

wait_ready "$WORK/ready1"
xrdb -merge "$WORK/light.xrdb"
wait_ready "$WORK/ready3"
xrdb -load "$WORK/dark.xrdb"
wait "$STPID" || true
STPID=

if grep -q '^PASS:' "$WORK/result.log" 2>/dev/null; then
  cat "$WORK/result.log"
else
  cat "$WORK/result.log" 2>/dev/null || echo "FAIL: no result from child"
  [ -s "$WORK/st.log" ] && cat "$WORK/st.log"
  exit 1
fi
