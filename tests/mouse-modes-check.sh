#!/bin/sh
# Check mouse modes 1007 (alternate scroll) and 1016 (SGR-pixels): wheel
# translation on the alternate screen, pixel coordinates, and mode toggles.
#
# Needs Xvfb, xrdb, xdotool and python3.
# Run: ./tests/mouse-modes-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:90}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-mouse.XXXXXX")
STPID=
XVFBPID=
WID=
cleanup() {
  [ -n "$STPID" ] && kill "$STPID" 2>/dev/null || true
  [ -n "$XVFBPID" ] && kill "$XVFBPID" 2>/dev/null || true
  rm -rf "$WORK"
}
trap cleanup EXIT INT TERM

DISPLAY=$DISPLAY_NUM
export DISPLAY
Xvfb "$DISPLAY_NUM" -screen 0 1024x768x24 -nolisten tcp -noreset \
  >"$WORK/xvfb.log" 2>&1 &
XVFBPID=$!
i=0
until xrdb -query >/dev/null 2>&1; do
  i=$((i + 1))
  [ "$i" -lt 50 ] || { echo "FAIL: Xvfb did not start"; cat "$WORK/xvfb.log"; exit 1; }
  sleep 0.1
done

cat >"$WORK/child.py" <<'PY'
import os, sys, termios, threading, time, tty
ready, inputfile, scenario = sys.argv[1], sys.argv[2], sys.argv[3]
old = termios.tcgetattr(0)
tty.setraw(0)
def reader():
    while True:
        try:
            b = os.read(0, 1024)
        except OSError:
            break
        if not b:
            break
        with open(inputfile, 'ab') as f:
            f.write(b)
threading.Thread(target=reader, daemon=True).start()
setup = {
    'alt': b'\x1b[?1049h',
    'alt1007': b'\x1b[?1049h\x1b[?1007h',
    'alt1007app': b'\x1b[?1049h\x1b[?1007h\x1b[?1h',
    'main1007': b'\x1b[?1007h',
    'alt1007shift': b'\x1b[?1049h\x1b[?1007h',
    'alt1007track': b'\x1b[?1049h\x1b[?1007h\x1b[?1000h',
    'alt1007off': b'\x1b[?1049h\x1b[?1007h\x1b[?1007l',
    'track1016': b'\x1b[?1000h\x1b[?1016h',
    'track': b'\x1b[?1000h',
    'track1006': b'\x1b[?1000h\x1b[?1006h',
    'track10061016': b'\x1b[?1000h\x1b[?1006h\x1b[?1016h',
    'track1006reset': b'\x1b[?1000h\x1b[?1006h\x1b[?1016h\x1b[?1016l',
    'track1003_1016': b'\x1b[?1003h\x1b[?1016h',
}
os.write(1, b'\x1b[2J\x1b[H' + setup[scenario])
open(ready, 'w').close()
try:
    time.sleep(60)
finally:
    termios.tcsetattr(0, termios.TCSANOW, old)
PY

fail() { echo "FAIL: $*"; exit 1; }
wait_file() {
  i=0
  while [ ! -e "$1" ] && [ "$i" -lt 100 ]; do
    i=$((i + 1))
    sleep 0.05
  done
  [ -e "$1" ]
}
launch() {
  scenario=$1
  rm -f "$WORK/ready" "$WORK/input"
  : >"$WORK/input"
  "$BIN" -g 60x12 -e python3 "$WORK/child.py" "$WORK/ready" "$WORK/input" "$scenario" \
    >"$WORK/st.log" 2>&1 &
  STPID=$!
  wait_file "$WORK/ready" || fail "child did not become ready ($scenario)"
  WID=
  i=0
  while [ -z "$WID" ] && [ "$i" -lt 50 ]; do
    WID=$(xdotool search --pid "$STPID" 2>/dev/null | head -n 1 || true)
    [ -n "$WID" ] || sleep 0.1
    i=$((i + 1))
  done
  [ -n "$WID" ] || fail "no window ($scenario)"
  sleep 0.25
}
stop_st() {
  [ -n "$STPID" ] && kill "$STPID" 2>/dev/null || true
  wait "$STPID" 2>/dev/null || true
  STPID=
  WID=
}
hex_input() { od -An -v -tx1 <"$WORK/input" | tr -d ' \n'; }
wait_hex() {
  want=$1
  i=0
  while [ "$i" -lt 100 ]; do
    got=$(hex_input)
    [ "$got" = "$want" ] && return 0
    sleep 0.05
    i=$((i + 1))
  done
  fail "expected hex [$want], got [$(hex_input)]"
}
wait_prefix() {
  want=$1
  i=0
  while [ "$i" -lt 100 ]; do
    got=$(hex_input)
    case "$got" in
      "$want"*) return 0 ;;
    esac
    sleep 0.05
    i=$((i + 1))
  done
  fail "expected prefix [$want], got [$(hex_input)]"
}
wait_contains() {
  want=$1
  i=0
  while [ "$i" -lt 100 ]; do
    got=$(hex_input)
    case "$got" in
      *"$want"*) return 0 ;;
    esac
    sleep 0.05
    i=$((i + 1))
  done
  fail "expected substring [$want], got [$(hex_input)]"
}
wait_empty() {
  sleep 0.2
  got=$(hex_input)
  [ -z "$got" ] || fail "expected no input, got [$got]"
}
wheel() {
  button=$1
  shift
  xdotool mousemove --window "$WID" 200 100
  sleep 0.05
  if [ "$#" -gt 0 ]; then
    xdotool keydown "$@"
    xdotool click "$button"
    xdotool keyup "$@"
  else
    xdotool click "$button"
  fi
}
cell_xy() {
  eval "$(xdotool getwindowgeometry --shell "$WID")"
  CX=$(( (10 * WIDTH + WIDTH / 2) / 60 ))
  CY=$(( (5 * HEIGHT + HEIGHT / 2) / 12 ))
}
hexof() { od -An -v -tx1 | tr -d ' \n'; }

# 1007: reset by default; plain wheel scrolls scrollback, not legacy keys.
launch alt
wheel 4
wait_empty
stop_st

# 1007 on alt screen sends Up/Down, honoring DECCKM.
launch alt1007
wheel 4
wait_hex 1b5b41
: >"$WORK/input"
wheel 5
wait_hex 1b5b42
stop_st

launch alt1007app
xdotool mousemove --window "$WID" 200 100
wheel 4
wait_hex 1b4f41
stop_st

# 1007 only applies on the alternate screen and honors reset/modifiers/tracking.
launch main1007
wheel 4
wait_empty
stop_st

launch alt1007shift
xdotool mousemove --window "$WID" 200 100
sleep 0.05
xdotool keydown shift
xdotool click 4
xdotool keyup shift
wait_hex 1b5b353b327e
stop_st

launch alt1007track
xdotool mousemove --window "$WID" 200 100
sleep 0.05
xdotool click 4
wait_prefix 1b5b4d60
stop_st

launch alt1007off
wheel 4
wait_empty
stop_st

# 1016: SGR-pixel coordinates without 1006.
launch track1016
cell_xy
PX=$((CX + 1))
PY=$((CY + 1))
xdotool mousemove --window "$WID" "$CX" "$CY"
sleep 0.05
xdotool click 1
want=$(printf '\033[<0;%d;%dM\033[<0;%d;%dm' "$PX" "$PY" "$PX" "$PY" | hexof)
wait_hex "$want"
: >"$WORK/input"
xdotool keydown ctrl
xdotool click 1
xdotool keyup ctrl
want=$(printf '\033[<16;%d;%dM\033[<16;%d;%dm' "$PX" "$PY" "$PX" "$PY" | hexof)
wait_hex "$want"
stop_st

# Without 1007, 1000 keeps X10 coordinates.
launch track
cell_xy
xdotool mousemove --window "$WID" "$CX" "$CY"
sleep 0.05
xdotool click 1
wait_prefix 1b5b4d20
stop_st

# 1006 alone uses cell coordinates; 1016 overrides with pixel coordinates.
launch track1006
cell_xy
xdotool mousemove --window "$WID" "$CX" "$CY"
sleep 0.05
xdotool click 1
wait_hex 1b5b3c303b31313b364d1b5b3c303b31313b366d
: >"$WORK/input"
xdotool mousemove --window "$WID" "$CX" "$CY"
sleep 0.05
xdotool click 4
wait_hex 1b5b3c36343b31313b364d
stop_st

launch track10061016
cell_xy
xdotool mousemove --window "$WID" "$CX" "$CY"
sleep 0.05
xdotool click 1
want=$(printf '\033[<0;%d;%dM\033[<0;%d;%dm' "$((CX + 1))" "$((CY + 1))" "$((CX + 1))" "$((CY + 1))" | hexof)
wait_hex "$want"
stop_st

launch track1006reset
cell_xy
xdotool mousemove --window "$WID" "$CX" "$CY"
sleep 0.05
xdotool click 1
wait_hex 1b5b3c303b31313b364d1b5b3c303b31313b366d
stop_st

# 1016 motion reports use pixel coordinates too.
launch track1003_1016
cell_xy
xdotool mousemove --window "$WID" "$CX" "$CY"
sleep 0.2
: >"$WORK/input"
CX2=$((CX + 37))
CY2=$((CY + 23))
xdotool mousemove --window "$WID" "$CX2" "$CY2"
want=$(printf '\033[<35;%d;%dM' "$((CX2 + 1))" "$((CY2 + 1))" | hexof)
wait_contains "$want"
stop_st

echo "PASS: mouse modes 1007 and 1016"
