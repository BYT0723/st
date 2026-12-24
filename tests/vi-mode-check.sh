#!/bin/sh
# Check Alacritty-style Vi mode: toggle, motions, scrollback, search,
# selection/yank, inline/semantic/bracket/paragraph motions and URL open.
#
# Needs Xvfb, xrdb, xdotool, xclip, python3 and python3-Xlib.
# Run: ./tests/vi-mode-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:91}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool xclip python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-vi.XXXXXX")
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

mkdir -p "$WORK/bin"
cat >"$WORK/bin/xdg-open" <<EOF
#!/bin/sh
printf '%s\n' "\$1" >"$WORK/opened"
EOF
chmod +x "$WORK/bin/xdg-open"

cat >"$WORK/child.py" <<'PY'
import os, sys, threading, time
ready, inputfile, mode = sys.argv[1], sys.argv[2], sys.argv[3]
def reader():
    data = b''
    while True:
        try:
            b = os.read(0, 1024)
        except OSError:
            break
        if not b:
            break
        data += b
        with open(inputfile, 'wb') as f:
            f.write(data)
threading.Thread(target=reader, daemon=True).start()
if mode == 'main':
    lines = [
        'alpha beta gamma',
        'delta epsilon zeta',
        '(abc) [def] {ghi}',
        '你好 http://example.com/path',
        '',
        'para one',
        'para two',
        '',
        'needle one',
        'ALPHA uppercase',
        'mixed Alpha beta',
        '  indented line',
        'tail line',
    ]
else:
    lines = ['line%02d' % i for i in range(1, 31)]
os.write(1, ('\r\n'.join(lines) + '\r\n').encode())
open(ready, 'w').close()
time.sleep(60)
PY

key() { xdotool key --window "$WID" "$@" 2>/dev/null; sleep 0.08; }
typ() { xdotool type --window "$WID" --delay 12 "$1" 2>/dev/null; sleep 0.12; }
clip() { xclip -o -selection clipboard 2>/dev/null || true; }
expect_clip() {
  got=$(clip)
  [ "$got" = "$1" ] || {
    echo "FAIL: expected clipboard [$1], got [$got]"
    exit 1
  }
}
fail() { echo "FAIL: $*"; exit 1; }
wait_ready() {
  i=0
  while [ ! -f "$1" ] && [ "$i" -lt 80 ]; do
    i=$((i + 1))
    sleep 0.1
  done
  [ -f "$1" ] || fail "child did not become ready"
}
launch_st() {
  mode=$1
  rows=$2
  rm -f "$WORK/ready" "$WORK/input" "$WORK/st.log"
  PATH="$WORK/bin:$PATH" "$BIN" -g "80x$rows" -e \
    python3 "$WORK/child.py" "$WORK/ready" "$WORK/input" "$mode" \
    >"$WORK/st.log" 2>&1 &
  STPID=$!
  wait_ready "$WORK/ready"
  i=0
  while [ -z "$WID" ] && [ "$i" -lt 50 ]; do
    WID=$(xdotool search --pid "$STPID" 2>/dev/null | head -n 1 || true)
    [ -n "$WID" ] || sleep 0.1
    i=$((i + 1))
  done
  [ -n "$WID" ] || fail "st window did not appear"
  sleep 0.35
}
stop_st() {
  [ -n "$STPID" ] && kill "$STPID" 2>/dev/null || true
  STPID=
  WID=
  sleep 0.15
}

# --- main instance: normal input, toggle, motions, search, selection, URL ---
launch_st main 20

# Normal input reaches the PTY while Vi mode is inactive.
typ 'zz'
key Return
sleep 0.25
grep -q 'zz' "$WORK/input" || fail "normal input did not reach the PTY"

# Ctrl+Shift+Space enters Vi mode and consumes keys instead of the PTY.
key ctrl+shift+space
key q
sleep 0.15
! grep -q 'q' "$WORK/input" || fail "Vi mode leaked a key to the PTY"

# Tail line cursor and Y (copy to end of line).
key k
key k
key Y
expect_clip 'tail line'
key k
key k
key 0
key Y
expect_clip 'mixed Alpha beta'
key dollar
key Y
expect_clip 'a'

# Semantic and WORD motions.
key 0
key w
key Y
expect_clip 'Alpha beta'
key b
key Y
expect_clip 'mixed Alpha beta'
key 0
key e
key Y
expect_clip 'd Alpha beta'
key e
key Y
expect_clip 'a beta'
key e
key h
key Y
expect_clip 'ta'
key 0

# Search forward (case-insensitive by default) and next/wrap.
key slash
typ 'alpha'
key Return
key Y
expect_clip 'Alpha beta'
key n
key Y
expect_clip 'alpha beta gamma'
key n
key Y
expect_clip 'ALPHA uppercase'
key n
key Y
expect_clip 'Alpha beta'

# Smartcase: uppercase pattern is case-sensitive.
key slash
typ 'ALPHA'
key Return
key Y
expect_clip 'ALPHA uppercase'
key n
key Y
expect_clip 'ALPHA uppercase'

# Invalid regex must not crash or match.
key slash
typ 'foo['
key Return
kill -0 "$STPID" 2>/dev/null || fail "st died on invalid regex"

# Search prompt editing: Ctrl+U clears, Ctrl+W deletes a word.
key slash
typ 'wrongword'
key ctrl+u
typ 'epsilon'
key Return
key Y
expect_clip 'epsilon zeta'
key slash
typ 'epsilon zzz'
key ctrl+w
key Return
key Y
expect_clip 'epsilon zeta'

# Search cancel restores cursor/scroll/pattern.
key slash
typ 'nomatchxyz'
key Escape
key Y
expect_clip 'epsilon zeta'

# Search history: Up/Down and Ctrl+P/Ctrl+N.
key g
key slash
typ 'delta'
key Return
key g
key slash
typ 'gamma'
key Return
key g
key slash
typ 'zeta'
key Return
key Y
expect_clip 'zeta'
key slash
key Up
key Return
key Y
expect_clip 'zeta'
key slash
key Up
key Up
key Return
key Y
expect_clip 'gamma'
key slash
key ctrl+p
key ctrl+p
key ctrl+n
key Return
key Y
expect_clip 'zeta'
key slash
key Up
key Up
key Down
key Return
key Y
expect_clip 'zeta'

# Inline search f/F/t/T/;/, on the URL line and bracket line.
key slash
typ 'http'
key Return
key 0
key f
key t
key Y
expect_clip 'ttp://example.com/path'
key semicolon
key Y
expect_clip 'tp://example.com/path'
key comma
key Y
expect_clip 'ttp://example.com/path'
key slash
typ 'abc'
key Return
key 0
key t
key parenright
key Y
expect_clip 'c) [def] {ghi}'

# Bracket matching and paragraph motions.
key slash
typ 'abc'
key Return
key 0
key percent
key Y
expect_clip ') [def] {ghi}'
key slash
typ 'para one'
key Return
key w
key asterisk
key Y
expect_clip 'one'
key numbersign
key Y
expect_clip 'one'
key braceright
key j
key Y
expect_clip 'needle one'
key braceleft
key k
key Y
expect_clip 'para two'

# WORD motion on punctuation line.
key slash
typ 'abc'
key Return
key 0
key W
key Y
expect_clip '[def] {ghi}'

# Indentation motion: 0 then ^.
key slash
typ 'indented'
key Return
key 0
key asciicircum
key Y
expect_clip 'indented line'

# H/M/L and G/g.
key g
key Y
expect_clip 'alpha beta gamma'
key G
key k
key k
key k
key k
key k
key k
key k
key Y
expect_clip 'tail line'
key H
key Y
expect_clip 'alpha beta gamma'
key L
key k
key k
key k
key k
key k
key k
key k
key Y
expect_clip 'tail line'
key M
key Y
expect_clip 'ALPHA uppercase'

# Character, line, block and semantic selections; Esc clears selection.
key g
key v
key l
key y
expect_clip 'al'
key v
key l
key Escape
key l
key y
expect_clip 'al'
key g
key V
key y
case "$(clip)" in
  'alpha beta gamma'*) ;;
  *) fail "line selection copied [$(clip)]" ;;
esac
key g
key ctrl+v
key l
key j
key y
case "$(clip)" in
  'al'*) ;;
  *) fail "block selection copied [$(clip)]" ;;
esac
key g
key alt+v
key y
expect_clip 'alpha'

# URL open with fake xdg-open.
key slash
typ 'example'
key Return
key Return
i=0
while [ ! -f "$WORK/opened" ] && [ "$i" -lt 40 ]; do
  i=$((i + 1))
  sleep 0.1
done
[ -f "$WORK/opened" ] || fail "URL was not opened"
[ "$(cat "$WORK/opened")" = 'http://example.com/path' ] || \
  fail "wrong URL opened: $(cat "$WORK/opened")"

# Normal search shortcuts open the same search state outside Vi mode.
key i
key ctrl+shift+f
typ 'beta'
key Return
key ctrl+shift+space
key n
key Y
expect_clip 'beta gamma'
key i
key ctrl+shift+b
typ 'delta'
key Return
key ctrl+shift+space
key n
key Y
expect_clip 'delta epsilon zeta'

# Exit with i and Ctrl+C returns input to the PTY.
key i
typ 'ok'
key Return
sleep 0.25
grep -q 'ok' "$WORK/input" || fail "i did not exit Vi mode"
key ctrl+shift+space
key ctrl+shift+space
typ 'toggled'
key Return
sleep 0.25
grep -q 'toggled' "$WORK/input" || fail "Ctrl+Shift+Space did not exit Vi mode"
key ctrl+shift+space
key ctrl+c
typ 'yo'
key Return
sleep 0.25
grep -q 'yo' "$WORK/input" || fail "Ctrl+C did not exit Vi mode"

stop_st

# --- scrollback instance: g/G, scrolling and search in history ---
launch_st scroll 10
key ctrl+shift+space
key question
typ 'line15'
key Return
key Y
expect_clip 'line15'
key z
key H
key Y
expect_clip 'line10'
key g
key Y
expect_clip 'line01'
key j
key Y
expect_clip 'line02'
key g
key ctrl+f
key Y
expect_clip 'line11'
key ctrl+d
key Y
expect_clip 'line16'
key ctrl+u
key Y
expect_clip 'line11'
key ctrl+b
key Y
expect_clip 'line01'
key ctrl+e
key Y
expect_clip 'line02'
key ctrl+y
key Y
expect_clip 'line01'

stop_st
echo "PASS: Vi mode motions, search, selection, URL and scrollback work"
