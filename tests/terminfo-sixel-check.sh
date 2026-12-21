#!/bin/sh
# Check that st-256color advertises the tmux Sxl terminfo extension so tmux
# enables native sixel passthrough instead of drawing its placeholder.
#
# Needs tic and infocmp.
# Run: ./tests/terminfo-sixel-check.sh
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)

for cmd in tic infocmp; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-terminfo.XXXXXX")
cleanup() { rm -rf "$WORK"; }
trap cleanup EXIT INT TERM

tic -x -o "$WORK" "$ROOT/st.info" >"$WORK/tic.log" 2>&1 || {
  echo "FAIL: tic failed to compile st.info"; cat "$WORK/tic.log"; exit 1
}

TERMINFO="$WORK" infocmp -x st-256color >"$WORK/infocmp.out" 2>"$WORK/infocmp.err" || {
  echo "FAIL: infocmp could not read st-256color"; cat "$WORK/infocmp.err"; exit 1
}

grep -q 'Sxl' "$WORK/infocmp.out" || {
  echo "FAIL: st-256color terminfo lacks Sxl (tmux sixel support)"
  exit 1
}

echo "PASS: st-256color advertises Sxl for tmux sixel support"
