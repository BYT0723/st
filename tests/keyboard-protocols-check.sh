#!/bin/sh
# Check kitty keyboard protocol and xterm modifyOtherKeys state and key encoding.
#
# Needs Xvfb, xrdb, xdotool and python3.
# Run: ./tests/keyboard-protocols-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:85}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-keys.XXXXXX")
STPID=
GRABPID=
XVFBPID=
WID=
cleanup() {
  [ -n "$STPID" ] && kill "$STPID" 2>/dev/null || true
  [ -n "$GRABPID" ] && kill "$GRABPID" 2>/dev/null || true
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
ready, inputfile, setup = sys.argv[1], sys.argv[2], sys.argv[3]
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
os.write(1, setup.encode('latin1'))
open(ready, 'w').close()
try:
    time.sleep(60)
finally:
    termios.tcsetattr(0, termios.TCSANOW, old)
PY

cat >"$WORK/grab.py" <<'PY'
import ctypes, os, sys, time
ready, done = sys.argv[1], sys.argv[2]
x11 = ctypes.CDLL("libX11.so.6")
x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
x11.XDefaultRootWindow.restype = ctypes.c_ulong
x11.XGrabKeyboard.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int,
    ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
x11.XGrabKeyboard.restype = ctypes.c_int
x11.XUngrabKeyboard.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
x11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
d = x11.XOpenDisplay(None)
root = x11.XDefaultRootWindow(d)
if x11.XGrabKeyboard(d, root, 0, 1, 1, 0) != 0:
    raise SystemExit("grab failed")
x11.XSync(d, 0)
open(ready, "w").close()
while not os.path.exists(done):
    time.sleep(0.01)
x11.XUngrabKeyboard(d, 0)
x11.XSync(d, 0)
x11.XCloseDisplay(d)
PY

fail() { echo "FAIL: $*"; exit 1; }
xdo() { xdotool "$@" 2>/dev/null; }
hexof() { od -An -v -tx1 | tr -d ' \n'; }
hx() { printf '%b' "$1" | hexof; }
wait_file() {
  i=0
  while [ ! -e "$1" ] && [ "$i" -lt 100 ]; do
    i=$((i + 1))
    sleep 0.05
  done
  [ -e "$1" ]
}
launch() {
  setup=$1
  stop_st
  rm -f "$WORK/ready" "$WORK/input"
  : >"$WORK/input"
  "$BIN" -g 60x12 -e python3 "$WORK/child.py" "$WORK/ready" "$WORK/input" "$setup" \
    >"$WORK/st.log" 2>&1 &
  STPID=$!
  wait_file "$WORK/ready" || fail "child did not become ready"
  WID=
  i=0
  while [ -z "$WID" ] && [ "$i" -lt 50 ]; do
    WID=$(xdo search --pid "$STPID" 2>/dev/null | head -n 1 || true)
    [ -n "$WID" ] || sleep 0.1
    i=$((i + 1))
  done
  [ -n "$WID" ] || fail "no window"
  xdo windowfocus --sync "$WID"
  sleep 0.25
}
stop_st() {
  if [ -n "$STPID" ]; then
    kill "$STPID" 2>/dev/null || true
    wait "$STPID" 2>/dev/null || true
  fi
  STPID=
  WID=
}
clear_input() { : >"$WORK/input"; }
grab_start() {
  rm -f "$WORK/grabbed" "$WORK/release"
  python3 "$WORK/grab.py" "$WORK/grabbed" "$WORK/release" &
  GRABPID=$!
  wait_file "$WORK/grabbed" || fail "grab helper did not start"
}
grab_stop() {
  : >"$WORK/release"
  wait "$GRABPID" || true
  GRABPID=
}
hex_input() { hexof <"$WORK/input"; }
wait_hex() {
  want=$1
  i=0
  while [ "$i" -lt 100 ]; do
    got=$(hex_input)
    [ "$got" = "$want" ] && return 0
    sleep 0.05
    i=$((i + 1))
  done
  fail "expected hex [$want], got [$(hex_input)]; stderr: $(cat "$WORK/st.log")"
}
key() { xdo key "$1"; sleep 0.12; }
key_seq() {
  # Send one key event sequence and assert the exact resulting bytes.
  seq=$1
  expect=$2
  clear_input
  key "$seq"
  wait_hex "$(hx "$expect")"
}
check_no_stderr() {
  if grep -q "unknown csi\\|unknown private\\|erresc" "$WORK/st.log"; then
    fail "unexpected stderr: $(cat "$WORK/st.log")"
  fi
}

# --- Control sequences and state ---
launch "$(printf '\033[?u\033[=1;1u\033[?u\033[=2;2u\033[?u\033[=2;3u\033[?u\033[=127;1u\033[?u\033[=1;1u\033[>2u\033[?u\033[>4u\033[?u\033[<u\033[?u\033[<u\033[?u')"
sleep 0.2
want=$(hx '\033[?0u\033[?1u\033[?3u\033[?1u\033[?63u\033[?2u\033[?4u\033[?2u\033[?0u')
wait_hex "$want"
stop_st

launch "$(printf '\033[?1049h\033[=1;1u\033[?u\033[?1049l\033[=2;1u\033[?u\033[?1049h\033[?u\033c\033[?u\033[?4m\033[>4;1m\033[?4m\033[>4;2m\033[?4m\033[>4;3m\033[?4m\033[>4m\033[?4m\033[>4:1;2m\033[?4m\033[?5m')"
sleep 0.2
want=$(hx '\033[?1u\033[?2u\033[?1u\033[?0u\033[>4;0m\033[>4;1m\033[>4;2m\033[>4;3m\033[>4;0m\033[>4;2m')
wait_hex "$want"
check_no_stderr
stop_st

# --- Legacy regression ---
launch ""
key_seq a 'a'
key_seq ctrl+c '\003'
key_seq alt+a '\033a'
key_seq Up '\033[A'
key_seq Return '\r'
key_seq Tab '\t'
key_seq BackSpace '\177'
stop_st

# --- Kitty disambiguate (flag 1) ---
launch "$(printf '\033[=1;1u')"
sleep 0.1
key_seq Escape '\033[27u'
key_seq ctrl+c '\033[99;5u'
key_seq alt+a '\033[97;3u'
key_seq ctrl+shift+a '\033[97;6u'
key_seq shift+Up '\033[1;2A'
key_seq Return '\r'
key_seq Tab '\t'
key_seq BackSpace '\177'
key_seq shift+a 'A'
key_seq a 'a'
clear_input
# xdotool --window uses XTest when its target is focused, and XTest drops a
# second keydown for a held key. Move focus to PointerRoot so it uses
# XSendEvent to exercise the repeat KeyPress path.
xdo windowfocus 1
sleep 0.05
xdo keydown --window "$WID" Up
sleep 0.05
xdo keydown --window "$WID" Up
sleep 0.05
xdo keyup --window "$WID" Up
sleep 0.15
wait_hex "$(hx '\033[A\033[A')"
stop_st

# --- Kitty all keys + text + alternates (8+16+4) ---
launch "$(printf '\033[=28;1u')"
sleep 0.1
key_seq a '\033[97;1;97u'
key_seq shift+a '\033[57441;2u\033[97:65;2;65u'
key_seq ctrl+shift+a '\033[57442;5u\033[57441;6u\033[97:65;6u'
key_seq Return '\033[13u'
key_seq BackSpace '\033[127u'
clear_input
xdo key shift+Up
sleep 0.15
wait_hex "$(hx '\033[57441;2u\033[1;2A')"
clear_input
xdo keydown shift
sleep 0.1
wait_hex "$(hx '\033[57441;2u')"
xdo keyup shift
sleep 0.1
clear_input
stop_st

# --- Kitty report_events (1+2) ---
launch "$(printf '\033[=3;1u')"
sleep 0.1
clear_input
xdo keydown ctrl
xdo keydown a
xdo keyup ctrl
xdo keyup a
sleep 0.15
wait_hex "$(hx '\033[97;5u\033[97;1:3u')"
clear_input
xdo keydown ctrl
xdo keydown a
xdo keyup a
xdo keyup ctrl
sleep 0.15
wait_hex "$(hx '\033[97;5u\033[97;5:3u')"
clear_input
xdo windowfocus 1
sleep 0.05
xdo keydown --window "$WID" Up
sleep 0.1
xdo keydown --window "$WID" Up
sleep 0.1
xdo keyup --window "$WID" Up
sleep 0.15
got=$(hex_input)
want=$(hx '\033[A\033[1;1:2A\033[1;1:3A')
[ "$got" = "$want" ] || fail "repeat event expected [$want], got [$got]"
xdo windowfocus --sync "$WID"
sleep 0.05
clear_input
xdo key Return
sleep 0.15
wait_hex "$(hx '\r')"
stop_st

# Enter release only with report_all_keys (flag 8)
launch "$(printf '\033[=11;1u')"
sleep 0.1
clear_input
xdo key Return
sleep 0.15
wait_hex "$(hx '\033[13u\033[13;1:3u')"
clear_input
xdo keydown Shift_L
sleep 0.1
xdo keydown Shift_R
sleep 0.1
xdo keyup Shift_L
sleep 0.1
xdo keyup Shift_R
sleep 0.15
wait_hex "$(hx '\033[57441;2u\033[57447;2u\033[57441;2:3u\033[57447;1:3u')"
stop_st

# A modifier release stolen by another client (e.g. WM shortcut grab) must not
# leave that modifier stuck on later key events.
launch "$(printf '\033[=3;1u')"
sleep 0.1
clear_input
xdo keydown Super_L
sleep 0.1
grab_start
xdo keyup Super_L
sleep 0.1
grab_stop
sleep 0.1
clear_input
xdo key 3
sleep 0.15
wait_hex "$(hx '3')"
clear_input
xdo key 6
sleep 0.15
wait_hex "$(hx '6')"
stop_st

# --- Kitty serials (1+32) ---
launch "$(printf '\033[=33;1u')"
sleep 0.1
key_seq ctrl+a '\033[97;5;;1u'
clear_input
xdo key Up
wait_hex "$(hx '\033[1;1;;2A')"
clear_input
xdo key shift+Up
wait_hex "$(hx '\033[1;2;;3A')"
key_seq a 'a'
stop_st

# --- xterm modifyOtherKeys level 1 ---
launch "$(printf '\033[>4;1m')"
sleep 0.1
key_seq alt+a '\033[27;3;97~'
key_seq ctrl+a '\001'
key_seq shift+a 'A'
key_seq alt+shift+a '\033[27;4;65~'
key_seq alt+Tab '\033[27;3;9~'
stop_st

# --- xterm modifyOtherKeys level 2 ---
launch "$(printf '\033[>4;2m')"
sleep 0.1
key_seq shift+a '\033[27;2;65~'
key_seq ctrl+a '\033[27;5;97~'
key_seq alt+a '\033[27;3;97~'
key_seq a 'a'
key_seq shift+Tab '\033[27;2;9~'
key_seq Up '\033[A'
stop_st

# --- xterm modifyOtherKeys level 3 ---
launch "$(printf '\033[>4;3m')"
sleep 0.1
key_seq a '\033[27;1;97~'
key_seq space '\033[27;1;32~'
key_seq shift+a '\033[27;2;65~'
key_seq ctrl+a '\033[27;5;97~'
stop_st

# --- Kitty flags take precedence over modifyOtherKeys ---
launch "$(printf '\033[>4;3m\033[=1;1u')"
sleep 0.1
key_seq alt+a '\033[97;3u'
stop_st

# RIS resets both protocols to legacy.
launch "$(printf '\033[>4;3m\033[=1;1u\033c')"
sleep 0.1
key_seq ctrl+a '\001'
key_seq alt+a '\033a'
stop_st

echo "PASS: keyboard protocols"
