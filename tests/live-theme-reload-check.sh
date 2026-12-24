#!/bin/sh
# Check that st reloads palette.* and Xcursor resources in place when
# RESOURCE_MANAGER changes (xrdb -load/-merge), without restarting.
#
# Needs Xvfb, xrdb, xdotool, cc and python3-Xlib.
# Run: ./tests/live-theme-reload-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:94}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool cc python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'import Xlib' 2>/dev/null ||
  { echo "SKIP: python3-Xlib not installed"; exit 0; }
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-theme.XXXXXX")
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
Xvfb "$DISPLAY_NUM" -screen 0 1280x800x24 -nolisten tcp -noreset \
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

CURSOR_TEST=0
if [ -f /usr/share/icons/Adwaita/cursors/xterm ] &&
   [ -f /usr/share/icons/Bibata-Modern-Ice/cursors/xterm ]; then
  CURSOR_TEST=1
  printf 'Xcursor.theme: Adwaita\nXcursor.size: 24\n' >>"$WORK/old.xrdb"
  printf 'Xcursor.theme: Bibata-Modern-Ice\nXcursor.size: 32\n' >>"$WORK/new.xrdb"
  cat >"$WORK/cursorprobe.c" <<'EOF'
#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
#include <stdint.h>
#include <stdio.h>
int main(void) {
  Display *d = XOpenDisplay(NULL);
  XFixesCursorImage *img;
  uint64_t h = 1469598103934665603ULL;
  int i;
  if (!d) return 1;
  img = XFixesGetCursorImage(d);
  if (!img) return 1;
  for (i = 0; i < img->width * img->height; i++) {
    h ^= (uint64_t)img->pixels[i];
    h *= 1099511628211ULL;
  }
  printf("%d %d %llx\n", img->width, img->height, (unsigned long long)h);
  XFree(img);
  XCloseDisplay(d);
  return 0;
}
EOF
  if ! cc -O1 -Wall -o "$WORK/cursorprobe" "$WORK/cursorprobe.c" \
      -lX11 -lXfixes 2>/dev/null; then
    echo "SKIP: cursor assertions (Xfixes dev unavailable)"
    CURSOR_TEST=0
  fi
else
  echo "SKIP: cursor assertions (cursor themes unavailable)"
fi

cat >"$WORK/probe.py" <<'EOF'
import sys
from Xlib import X, display

d = display.Display()
root = d.screen().root

if sys.argv[1] == 'pos':
    w = d.create_resource_object('window', int(sys.argv[2], 0))
    g = w.get_geometry()
    t = w.translate_coords(root, 0, 0)
    print('%d %d %d %d' % (t.x, t.y, g.width, g.height))
elif sys.argv[1] == 'colors':
    x, y, w, h = map(int, sys.argv[2:6])
    img = root.get_image(x, y, w, h, X.ZPixmap, 0xffffffff)
    b = img.data
    cols = set()
    for i in range(0, len(b), 4):
        cols.add('%02x%02x%02x' % (b[i + 2], b[i + 1], b[i]))
    print(' '.join(sorted(cols)))
EOF

xrdb -load "$WORK/old.xrdb"
"$BIN" -g 80x20 -e sh -c \
  'printf "\033[40m          \033[0m\033[100m          \033[0m\033[41m          \033[0m\033[101m          \033[0m\033[47m          \033[0m\033[107m          \033[0m\n"; exec cat' \
  >"$WORK/st.log" 2>&1 &
STPID=$!

WID=
i=0
while [ -z "$WID" ] && [ "$i" -lt 30 ]; do
  WID=$(xdotool search --class st 2>/dev/null | head -n 1 || true)
  [ -n "$WID" ] || sleep 0.1
  i=$((i + 1))
done
[ -n "$WID" ] || { echo "FAIL: st window did not appear"; cat "$WORK/st.log"; exit 1; }
sleep 0.8

set -- $(python3 "$WORK/probe.py" pos "$WID")
X=$1 Y=$2 W=$3 H=$4
CELL_X=$((X + 5))
CELL_Y=$((Y + 5))

window_colors() {
  python3 "$WORK/probe.py" colors "$X" "$Y" "$W" "$H"
}

expect_colors() { # label colors...
  local label=$1 colors=$2 c
  shift 2
  for c in "$@"; do
    case " $colors " in
      *" $c "*) ;;
      *) echo "FAIL: $label missing #$c"; exit 1 ;;
    esac
  done
}

xdotool mousemove "$CELL_X" "$CELL_Y"
sleep 0.1

CUR_OLD=
if [ "$CURSOR_TEST" = 1 ]; then
  CUR_OLD=$("$WORK/cursorprobe")
fi

OLD_COLORS=$(window_colors)
expect_colors startup "$OLD_COLORS" \
  171822 15161e 414868 f7768e ff899d a9b1d6 c0caf5

# ---- live update ----
xrdb -merge "$WORK/new.xrdb"
sleep 0.6
kill -0 "$STPID" 2>/dev/null || {
  echo "FAIL: st exited on theme change"; cat "$WORK/st.log"; exit 1
}
NEW_COLORS=$(window_colors)
expect_colors reload "$NEW_COLORS" \
  cacbcf b4b5b9 a1a6c5 f52a65 ff4774 6172b0 3760bf
for c in 171822 15161e 414868 f7768e ff899d a9b1d6 c0caf5; do
  case " $NEW_COLORS " in
    *" $c "*) echo "FAIL: old palette colour #$c still present"; exit 1 ;;
  esac
done
CUR_NEW=
if [ "$CURSOR_TEST" = 1 ]; then
  xdotool mousemove "$((CELL_X + 1))" "$CELL_Y"
  sleep 0.1
  CUR_NEW=$("$WORK/cursorprobe")
  [ "$CUR_NEW" != "$CUR_OLD" ] || {
    echo "FAIL: cursor did not reload ($CUR_NEW)"; exit 1
  }
  set -- $CUR_NEW
  [ "$1 $2" = "32 32" ] || {
    echo "FAIL: cursor size did not update to 32 ($1x$2)"; exit 1
  }
fi

# ---- malformed and missing resources keep the current palette/cursor ----
sed 's/^palette\.color6: .*/palette.color6: not-a-colour/' "$WORK/new.xrdb" \
  >"$WORK/bad.xrdb"
xrdb -load "$WORK/bad.xrdb"
sleep 0.4
expect_colors malformed "$(window_colors)" \
  cacbcf b4b5b9 a1a6c5 f52a65 ff4774 6172b0 3760bf
if [ "$CURSOR_TEST" = 1 ]; then
  [ "$("$WORK/cursorprobe")" = "$CUR_NEW" ] || {
    echo "FAIL: malformed xrdb changed cursor"; exit 1
  }
fi

xrdb -remove
sleep 0.4
expect_colors missing "$(window_colors)" \
  cacbcf b4b5b9 a1a6c5 f52a65 ff4774 6172b0 3760bf
if [ "$CURSOR_TEST" = 1 ]; then
  [ "$("$WORK/cursorprobe")" = "$CUR_NEW" ] || {
    echo "FAIL: missing RESOURCE_MANAGER changed cursor"; exit 1
  }
fi
kill -0 "$STPID" 2>/dev/null || {
  echo "FAIL: st died during error cases"; exit 1
}

echo "PASS: live theme reload updated full palette.*/cursor (pid $STPID)"
