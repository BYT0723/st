#!/bin/sh
# Check font configuration: -s overrides the shared font size and embedded
# pixelsize in -f no longer changes the cell size.
#
# Needs Xvfb, xrdb, xdotool and python3.
# Run: ./tests/font-config-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:89}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-font.XXXXXX")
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
Xvfb "$DISPLAY_NUM" -screen 0 1024x768x24 -nolisten tcp -noreset \
  >"$WORK/xvfb.log" 2>&1 &
XVFBPID=$!
i=0
until xrdb -query >/dev/null 2>&1; do
  i=$((i + 1))
  [ "$i" -lt 50 ] || { echo "FAIL: Xvfb did not start"; cat "$WORK/xvfb.log"; exit 1; }
  sleep 0.1
done

launch_geom() {
  "$BIN" -g 80x24 "$@" -e sleep 15 >"$WORK/st.log" 2>&1 &
  STPID=$!
  i=0
  WID=
  while [ -z "$WID" ] && [ "$i" -lt 50 ]; do
    WID=$(xdotool search --pid "$STPID" 2>/dev/null | head -n 1 || true)
    [ -n "$WID" ] || sleep 0.1
    i=$((i + 1))
  done
  if [ -z "$WID" ]; then
    echo "FAIL: st window did not appear" >&2
    cat "$WORK/st.log" >&2
    exit 1
  fi
  sleep 0.25
  eval "$(xdotool getwindowgeometry --shell "$WID")"
  printf '%s %s\n' "$WIDTH" "$HEIGHT"
  kill "$STPID" 2>/dev/null || true
  wait "$STPID" 2>/dev/null || true
  STPID=
}

fail() { echo "FAIL: $*"; exit 1; }

set -- $(launch_geom)
DEF_W=$1
DEF_H=$2
[ "$DEF_W" -gt 0 ] && [ "$DEF_H" -gt 0 ] || fail "invalid default geometry ${DEF_W}x${DEF_H}"

set -- $(launch_geom -s 30)
BIG_W=$1
BIG_H=$2
[ "$BIG_W" -gt "$DEF_W" ] && [ "$BIG_H" -gt "$DEF_H" ] || \
  fail "-s 30 did not enlarge cells: default ${DEF_W}x${DEF_H}, got ${BIG_W}x${BIG_H}"

set -- $(launch_geom -f "CaskaydiaCove Nerd Font:pixelsize=40")
EMB_W=$1
EMB_H=$2
[ "$EMB_W" = "$DEF_W" ] && [ "$EMB_H" = "$DEF_H" ] || \
  fail "embedded pixelsize in -f changed size: default ${DEF_W}x${DEF_H}, got ${EMB_W}x${EMB_H}"

set -- $(launch_geom -f "Noto Sans Mono CJK SC")
[ "$1" -gt 0 ] && [ "$2" -gt 0 ] || fail "-f family override failed to start"

if "$BIN" -s nope -e true >"$WORK/invalid.log" 2>&1; then
  fail "invalid -s value was accepted"
fi
grep -q 'invalid font size' "$WORK/invalid.log" || {
  cat "$WORK/invalid.log"
  fail "missing invalid font size error"
}

echo "PASS: font family/size config and CLI overrides work"
