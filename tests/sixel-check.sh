#!/bin/sh
# Check sixel graphics decoding, rendering, lifecycle, and robustness.
#
# Needs Xvfb, xrdb, xdotool, python3 and python3-Xlib.
# Run: ./tests/sixel-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:84}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'import Xlib' 2>/dev/null ||
  { echo "SKIP: python3-Xlib not installed"; exit 0; }
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-sixel.XXXXXX")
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

cat >"$WORK/theme.xrdb" <<'EOF'
palette.color0: #000000
palette.color1: #cc0000
palette.color2: #00cc00
palette.color3: #cccc00
palette.color4: #0000cc
palette.color5: #cc00cc
palette.color6: #00cccc
palette.color7: #cccccc
palette.color8: #555555
palette.color9: #ff5555
palette.color10: #55ff55
palette.color11: #ffff55
palette.color12: #5555ff
palette.color13: #ff55ff
palette.color14: #55ffff
palette.color15: #ffffff
palette.background: #1a1b26
palette.foreground: #c0caf5
palette.cursor: #c0caf5
palette.reverse_cursor: #1a1b26
EOF
xrdb -load "$WORK/theme.xrdb"

cat >"$WORK/probe.py" <<'PY'
import sys, time
from Xlib import X, display

d = display.Display()
root = d.screen().root


def find_st():
    for w in root.query_tree().children:
        try:
            cls = w.get_wm_class()
        except Exception:
            cls = None
        if cls and 'st' in cls:
            return w
    raise SystemExit('st window not found')


cmd = sys.argv[1]
w = find_st()
if cmd == 'size':
    g = w.get_geometry()
    print(g.width, g.height)
elif cmd == 'pixel':
    img = w.get_image(int(sys.argv[2]), int(sys.argv[3]), 1, 1,
                      X.ZPixmap, 0xffffffff)
    b = img.data
    print('%02x%02x%02x' % (b[2], b[1], b[0]))
elif cmd == 'resize':
    g = w.get_geometry()
    w.configure(width=g.width + int(sys.argv[2]),
                height=g.height + int(sys.argv[3]))
    d.sync()
elif cmd == 'remap':
    w.unmap()
    d.sync()
    time.sleep(0.1)
    w.map()
    d.sync()
else:
    raise SystemExit('unknown probe command: %s' % cmd)
PY

cat >"$WORK/child.py" <<'PY'
import os, select, sys, termios, time, tty

work = sys.argv[1]
old = termios.tcgetattr(0)
tty.setraw(0)


def wait_go(name):
    ready = os.path.join(work, name + '.ready')
    go = os.path.join(work, name + '.go')
    open(ready, 'w').close()
    while not os.path.exists(go):
        time.sleep(0.03)


def step(name, data):
    os.write(1, data)
    open(os.path.join(work, name + '.ready'), 'w').close()
    go = os.path.join(work, name + '.done.go')
    while not os.path.exists(go):
        time.sleep(0.03)


def read_reply(timeout=1.0):
    buf = b''
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([0], [], [], 0.1)
        if not r:
            continue
        chunk = os.read(0, 256)
        if not chunk:
            break
        buf += chunk
        if b'R' in buf or b'n' in buf:
            break
    return buf


def dsr(name):
    os.write(1, b'\x1b[6n')
    reply = read_reply()
    with open(os.path.join(work, name), 'wb') as f:
        f.write(reply)


def status(name):
    os.write(1, b'\x1b[5n')
    reply = read_reply()
    with open(os.path.join(work, name), 'wb') as f:
        f.write(reply)


try:
    hide = b'\x1b[?25l'
    home = b'\x1b[H'
    clear = b'\x1b[2J'

    # 1. Basic solid image + cursor advance.
    os.write(1, hide + clear + home +
             b'\x1bPq#1;2;100;0;0#1!4~\x1b\\')
    dsr('basic.dsr')
    open(os.path.join(work, 'basic.ready'), 'w').close()
    wait_go('basic.done')

    # 2. Raster attributes, RGB/HLS colors, repeat, $ and -.
    step('colors', clear + home +
         b'\x1bPq"1;1;12;12#1;2;100;0;0#2;1;120;50;100'
         b'#1!6~$#2!3~-#2!6~\x1b\\')
    wait_go('colors.done')

    # 3. P2=1 transparent over an explicit cell background.
    step('transparent', hide + clear + home +
         b'\x1b[48;2;0;0;255m    \x1b[0m' + home +
         b'\x1bP0;1;0q#3;2;100;100;0#3!2@\x1b\\')
    wait_go('transparent.done')

    # 4. P2=0 opaque over the same cell background.
    step('opaque', clear + home +
         b'\x1b[48;2;0;0;255m    \x1b[0m' + home +
         b'\x1bP0;0;0q#3;2;100;100;0#3!2@\x1b\\')
    wait_go('opaque.done')

    # 5. Main/alt screen image lists are independent, RIS clears both.
    step('main_red', hide + clear + home +
         b'\x1bPq#1;2;100;0;0#1!4~\x1b\\')
    wait_go('main_red.done')
    step('alt_green', b'\x1b[?1049h' + clear + home +
         b'\x1bPq#2;2;0;100;0#2!4~\x1b\\')
    wait_go('alt_green.done')
    step('back_main', b'\x1b[?1049l')
    wait_go('back_main.done')
    step('alt_again', b'\x1b[?1049h')
    wait_go('alt_again.done')
    step('ris', b'\x1bc' + hide)
    wait_go('ris.done')
    step('alt_after_ris', b'\x1b[?1049h')
    wait_go('alt_after_ris.done')
    step('main_after_ris', b'\x1b[?1049l')
    wait_go('main_after_ris.done')

    # 6. Redraw after expose, then ED2 clear.
    step('expose_draw', hide + clear + home +
         b'\x1bPq#1;2;100;0;0#1!4~\x1b\\')
    wait_go('expose_draw.done')
    open(os.path.join(work, 'expose_remap.ready'), 'w').close()
    wait_go('expose_remap.done')
    step('ed2_clear', clear)
    wait_go('ed2_clear.done')

    # 6b. Writing text over an image clears the overlapping image.
    step('overwrite_draw', hide + clear + home +
         b'\x1bPq#1;2;100;0;0#1!4~\x1b\\')
    wait_go('overwrite_draw.done')
    step('overwrite_text', b'\x1b[1;1H ')
    wait_go('overwrite_text.done')

    # 6c. Erase line clears overlapping sixel image.
    step('el_draw', hide + clear + home +
         b'\x1bPq#1;2;100;0;0#1!4~\x1b\\')
    wait_go('el_draw.done')
    step('el_clear', b'\x1b[1;1H\x1b[K')
    wait_go('el_clear.done')

    # 7. Text scroll moves the image with its line into scrollback.
    step('scroll_draw', home + b'\x1bPq#1;2;100;0;0#1!4~\x1b\\')
    wait_go('scroll_draw.done')
    step('scroll_now', b'\x1b[24;1H\n')
    wait_go('scroll_now.done')
    open(os.path.join(work, 'scroll_back.ready'), 'w').close()
    wait_go('scroll_back.done')
    open(os.path.join(work, 'scroll_return.ready'), 'w').close()
    wait_go('scroll_return.done')

    # 7b. A partial scroll region keeps images outside it, moves images
    # inside it, and frees images on lines erased by the scroll.
    step('scroll_partial_draw',
         home + b'\x1bPq#1;2;100;0;0#1!4~\x1b\\' +
         b'\x1b[10;1H' + b'\x1bPq#3;2;100;100;0#3!4~\x1b\\' +
         b'\x1b[12;1H' + b'\x1bPq#2;2;0;100;0#2!4~\x1b\\')
    wait_go('scroll_partial_draw.done')
    step('scroll_partial_now', b'\x1b[10;20r\x1b[15;1H\x1b[1S\x1b[r')
    wait_go('scroll_partial_now.done')

    # 8. Resize clears images.
    step('resize_draw', home + b'\x1bPq#1;2;100;0;0#1!4~\x1b\\')
    wait_go('resize_draw.done')
    open(os.path.join(work, 'resize_now.ready'), 'w').close()
    wait_go('resize_now.done')

    # 9. Malformed/oversized input is safe and valid sixel still works.
    os.write(1, clear + home +
             b'\x1bPq"1;1;5000;5000#1;2;100;0;0#1!4~\x1b\\' +
             b'\x1bPq#999;2;100;0;0#999!999999999~\x1b\\' +
             b'\x1bPq\xff\x00\x7f\x1b\\' + clear + home +
             b'\x1bPq#1;2;100;0;0#1!4~\x1b\\')
    status('malformed.status')
    open(os.path.join(work, 'malformed.ready'), 'w').close()
    wait_go('malformed.done')

    # 10. Clipping at the bottom-right edge must not crash.
    step('clip', clear + home + b'\x1b[24;80H' +
         b'\x1bPq"1;1;12;12#1;2;100;0;0#1!12~-#1!12~\x1b\\')
    wait_go('clip.done')
finally:
    termios.tcsetattr(0, termios.TCSADRAIN, old)
    time.sleep(1)
PY

"$BIN" -g 80x24 -e python3 "$WORK/child.py" "$WORK" \
  >"$WORK/st.log" 2>&1 &
STPID=$!

wait_ready() {
  name=$1
  i=0
  while [ ! -f "$WORK/$name.ready" ] && [ "$i" -lt 100 ]; do
    i=$((i + 1))
    sleep 0.1
  done
  [ -f "$WORK/$name.ready" ] || {
    echo "FAIL: child did not reach $name"; cat "$WORK/st.log"; exit 1
  }
  sleep 0.25
}
release() { touch "$WORK/$1.go"; }
probe_pixel() { python3 "$WORK/probe.py" pixel "$1" "$2"; }
expect_pixel() {
  got=$(probe_pixel "$1" "$2")
  [ "$got" = "$3" ] || {
    echo "FAIL: pixel ($1,$2) expected #$3, got #$got ($4)"; exit 1
  }
}

wait_ready basic
WID=$(xdotool search --pid "$STPID" 2>/dev/null | head -n 1 || true)
[ -n "$WID" ] || { echo "FAIL: st window not found"; cat "$WORK/st.log"; exit 1; }
set -- $(python3 "$WORK/probe.py" size)
W=$1
H=$2
CW=$((W / 80))
CH=$((H / 24))
[ "$CW" -ge 4 ] && [ "$CH" -ge 8 ] || {
  echo "FAIL: unexpected cell size ${CW}x${CH}"; exit 1
}
expect_pixel 1 1 ff0000 "basic sixel"
# 171822 is default background #1a1b26 premultiplied by alpha 0.9;
# opaque sixel pixels keep the unpremultiplied #1a1b26.
expect_pixel 5 1 171822 "basic sixel width"
ROWS=$(( (6 + CH - 1) / CH ))
EXPECT_DSR=$(printf '\033[%d;1R' "$((1 + ROWS))")
grep -qF "$EXPECT_DSR" "$WORK/basic.dsr" || {
  echo "FAIL: cursor after sixel did not advance to expected row"
  od -An -tx1 "$WORK/basic.dsr"
  exit 1
}
release basic.done
echo "PASS: basic sixel rendering and cursor advance"

wait_ready colors
expect_pixel 1 1 00ff00 "HLS color after \$ overwrite"
expect_pixel 4 1 ff0000 "RGB color"
expect_pixel 1 7 00ff00 "HLS color on next band"
expect_pixel 8 1 1a1b26 "raster declared extent background"
release colors.done
echo "PASS: sixel colors, repeat, CR, newline and raster attributes"

wait_ready transparent
expect_pixel 0 0 ffff00 "transparent sixel set pixel"
expect_pixel 1 1 0000ff "transparent sixel leaves cell background"
release transparent.done
echo "PASS: transparent sixel background"

wait_ready opaque
expect_pixel 0 0 ffff00 "opaque sixel set pixel"
expect_pixel 1 1 1a1b26 "opaque sixel paints default background"
release opaque.done
echo "PASS: opaque sixel background"

wait_ready main_red
expect_pixel 1 1 ff0000 "main screen image"
release main_red.done
wait_ready alt_green
expect_pixel 1 1 00ff00 "alt screen image"
release alt_green.done
wait_ready back_main
expect_pixel 1 1 ff0000 "main screen image restored"
release back_main.done
wait_ready alt_again
expect_pixel 1 1 171822 "alt screen image cleared on leave"
release alt_again.done
wait_ready ris
expect_pixel 1 1 171822 "RIS clears main image"
release ris.done
wait_ready alt_after_ris
expect_pixel 1 1 171822 "RIS clears alt image"
release alt_after_ris.done
wait_ready main_after_ris
release main_after_ris.done
echo "PASS: main/alt image lists and RIS clear"

wait_ready expose_draw
expect_pixel 1 1 ff0000 "image before remap"
release expose_draw.done
wait_ready expose_remap
python3 "$WORK/probe.py" remap
sleep 0.25
expect_pixel 1 1 ff0000 "image survives expose/redraw"
release expose_remap.done
wait_ready ed2_clear
expect_pixel 1 1 171822 "ED2 clears active image"
release ed2_clear.done
echo "PASS: redraw and ED2 clear"

wait_ready overwrite_draw
expect_pixel 1 1 ff0000 "image before text overwrite"
release overwrite_draw.done
wait_ready overwrite_text
expect_pixel 1 1 171822 "text overwrite clears overlapping image"
release overwrite_text.done
echo "PASS: text overwrite clears overlapping sixel image"

wait_ready el_draw
expect_pixel 1 1 ff0000 "image before erase line"
release el_draw.done
wait_ready el_clear
expect_pixel 1 1 171822 "erase line clears overlapping image"
release el_clear.done
echo "PASS: erase line clears overlapping sixel image"

wait_ready scroll_draw
expect_pixel 1 1 ff0000 "image before scroll"
release scroll_draw.done
wait_ready scroll_now
expect_pixel 1 1 171822 "full scroll moves image out of view"
release scroll_now.done
wait_ready scroll_back
xdotool key --window "$WID" ctrl+alt+k
sleep 0.35
expect_pixel 1 $((9 * CH + 1)) ff0000 "scrollback shows moved image"
release scroll_back.done
wait_ready scroll_return
xdotool key --window "$WID" ctrl+alt+j
sleep 0.35
expect_pixel 1 1 171822 "scroll forward hides moved image"
release scroll_return.done
echo "PASS: scroll moves images and scrollback shows them"

wait_ready scroll_partial_draw
expect_pixel 1 1 ff0000 "image before partial scroll"
expect_pixel 1 $((9 * CH + 1)) ffff00 "yellow image on top region line"
expect_pixel 1 $((11 * CH + 1)) 00ff00 "green image inside region"
release scroll_partial_draw.done
wait_ready scroll_partial_now
expect_pixel 1 1 ff0000 "partial scroll keeps outside image"
expect_pixel 1 $((9 * CH + 1)) 171822 "partial scroll clears erased line image"
expect_pixel 1 $((10 * CH + 1)) 00ff00 "partial scroll moves inside image"
release scroll_partial_now.done
echo "PASS: partial scroll preserves and moves images"

wait_ready resize_draw
expect_pixel 1 1 ff0000 "image before resize"
release resize_draw.done
wait_ready resize_now
python3 "$WORK/probe.py" resize 24 24
sleep 0.35
expect_pixel 1 1 171822 "resize clears images"
release resize_now.done
echo "PASS: resize clears images"

wait_ready malformed
expect_pixel 1 1 ff0000 "valid sixel after malformed input"
python3 - "$WORK/malformed.status" <<'PY'
import sys
raw = open(sys.argv[1], 'rb').read()
if b'\x1b[0n' not in raw:
    print('FAIL: terminal did not answer DSR after malformed sixel')
    sys.exit(1)
PY
release malformed.done
echo "PASS: malformed and oversized sixel input is safe"

wait_ready clip
expect_pixel $((79 * CW + 1)) $((23 * CH + 1)) ff0000 "clipped edge image"
kill -0 "$STPID" 2>/dev/null || {
  echo "FAIL: st exited on clipped sixel"; cat "$WORK/st.log"; exit 1
}
release clip.done
echo "PASS: clipped sixel at screen edge"

echo "PASS: sixel graphics"
