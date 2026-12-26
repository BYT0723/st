#!/bin/sh
# Check resize reflow for the primary screen and scrollback.
#
# Needs Xvfb, xrdb, xdotool, python3 and python3-Xlib.
# Run: ./tests/reflow-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:86}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}

for cmd in Xvfb xrdb xdotool python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
python3 -c 'import Xlib' 2>/dev/null ||
  { echo "SKIP: python3-Xlib not installed"; exit 0; }
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-reflow.XXXXXX")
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
palette.background: #000000
palette.foreground: #ffffff
palette.cursor: #000000
palette.reverse_cursor: #ffffff
EOF
xrdb -load "$WORK/theme.xrdb"

mkdir -p "$WORK/bin"
cat >"$WORK/bin/xdg-open" <<EOF
#!/bin/sh
printf '%s\n' "\$1" >"$WORK/opened"
EOF
chmod +x "$WORK/bin/xdg-open"
export PATH="$WORK/bin:$PATH"

cat >"$WORK/child_width.py" <<'PY'
import os, sys, time, tty

work = sys.argv[1]
tty.setraw(0)
w = lambda s: os.write(1, s.encode())


def color(i):
    return (30 + (i % 6) * 35, 40 + ((i // 6) % 6) * 35,
            50 + ((i // 36) % 6) * 35)


def sgr_bg(i):
    r, g, b = color(i)
    return '\x1b[48;2;%d;%d;%dm' % (r, g, b)


w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
for i in range(25):
    if i == 12:
        w('\x1b]8;;https://reflow.example/wrap\x1b\\')
    w(sgr_bg(i) + 'X')
    if i == 12:
        w('\x1b]8;;\x1b\\')
w('\x1b[0m\r\n')
for i, ch in enumerate('HARD', 30):
    w(sgr_bg(i) + ch)
w('\x1b[0m\r\n')
w(sgr_bg(34) + 'S' + sgr_bg(35) + ' ' + sgr_bg(36) + 'T' + '\x1b[0m\r\n')
open(os.path.join(work, 'ready'), 'w').close()
time.sleep(30)
PY

cat >"$WORK/driver_width.py" <<'PY'
import os, subprocess, sys, time
from Xlib import X, display

work = sys.argv[1]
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
    raise SystemExit('FAIL: st window not found')


def color(i):
    return (30 + (i % 6) * 35, 40 + ((i // 6) % 6) * 35,
            50 + ((i // 36) % 6) * 35)


def fail(msg):
    print('FAIL: ' + msg)
    sys.exit(1)


def grab(w):
    g = w.get_geometry()
    img = w.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffffff)
    return g, bytes(img.data)


def cell_bg(data, width, bpp, cw, ch, row, col):
    counts = {}
    for y in range(row * ch, (row + 1) * ch):
        for x in range(col * cw, (col + 1) * cw):
            o = (y * width + x) * bpp
            px = (data[o + 2], data[o + 1], data[o])
            counts[px] = counts.get(px, 0) + 1
    return max(counts, key=counts.get)


def check_color(data, width, bpp, cw, ch, row, col, idx, label):
    got = cell_bg(data, width, bpp, cw, ch, row, col)
    want = color(idx)
    if any(abs(got[i] - want[i]) > 3 for i in range(3)):
        fail('%s: cell (%d,%d) bg %r, want color %d %r' %
             (label, row, col, got, idx, want))


DEFAULT_BG = None


def check_default(data, width, bpp, cw, ch, row, col, label):
    got = cell_bg(data, width, bpp, cw, ch, row, col)
    if any(abs(got[i] - DEFAULT_BG[i]) > 3 for i in range(3)):
        fail('%s: cell (%d,%d) bg %r, want default %r' %
             (label, row, col, got, DEFAULT_BG))


def resize(w, cw, ch, cols, rows):
    w.configure(width=cols * cw, height=rows * ch)
    d.sync()
    time.sleep(0.45)


def click_cell(w, cols, rows, row, col):
    geom = w.get_geometry()
    x = (col * geom.width + geom.width // cols // 2) // cols
    y = (row * geom.height + geom.height // rows // 2) // rows
    subprocess.run(['xdotool', 'mousemove', '--window', str(w.id),
                    str(x), str(y)], check=True)
    time.sleep(0.05)
    subprocess.run(['xdotool', 'keydown', 'ctrl', 'click', '1',
                    'keyup', 'ctrl'], check=True)
    time.sleep(0.2)


def link_click(w, cols, rows, row, col):
    try:
        os.unlink(os.path.join(work, 'opened'))
    except FileNotFoundError:
        pass
    click_cell(w, cols, rows, row, col)
    path = os.path.join(work, 'opened')
    for _ in range(30):
        if os.path.exists(path):
            break
        time.sleep(0.1)
    if not os.path.exists(path):
        fail('link not opened at cell (%d,%d)' % (row, col))
    got = open(path).read().strip()
    if got != 'https://reflow.example/wrap':
        fail('unexpected opened link: %r' % got)


w = find_st()
g, data = grab(w)
width, height = g.width, g.height
cw, ch = width // 20, height // 10
bpp = len(data) // (width * height)
DEFAULT_BG = cell_bg(data, width, bpp, cw, ch, 9, 19)

# Initial 20-column layout: long line wraps onto row 1, hard line on row 2,
# styled blank line on row 3.
for c in range(20):
    check_color(data, width, bpp, cw, ch, 0, c, c, 'initial row 0')
for c in range(5):
    check_color(data, width, bpp, cw, ch, 1, c, 20 + c, 'initial row 1')
for c, idx in enumerate(range(30, 34)):
    check_color(data, width, bpp, cw, ch, 2, c, idx, 'initial HARD')
for c, idx in enumerate((34, 35, 36)):
    check_color(data, width, bpp, cw, ch, 3, c, idx, 'initial styled blank')
check_default(data, width, bpp, cw, ch, 4, 0, 'initial blank')

# Shrink 20 -> 10: the long line reflows to three rows. Bottom-pinning keeps
# the last ten lines, so the first ten columns move into history.
resize(w, cw, ch, 10, 10)
g, data = grab(w)
width, height = g.width, g.height
cw, ch = width // 10, height // 10
bpp = len(data) // (width * height)
for c in range(10):
    check_color(data, width, bpp, cw, ch, 0, c, 10 + c, 'narrow row 0')
for c in range(5):
    check_color(data, width, bpp, cw, ch, 1, c, 20 + c, 'narrow row 1')
check_default(data, width, bpp, cw, ch, 1, 5, 'narrow row 1 tail')
for c, idx in enumerate(range(30, 34)):
    check_color(data, width, bpp, cw, ch, 2, c, idx, 'narrow HARD')
for c, idx in enumerate((34, 35, 36)):
    check_color(data, width, bpp, cw, ch, 3, c, idx, 'narrow styled blank')
check_default(data, width, bpp, cw, ch, 4, 0, 'narrow blank')
link_click(w, 10, 10, 0, 2)
try:
    os.unlink(os.path.join(work, 'opened'))
except FileNotFoundError:
    pass
click_cell(w, 10, 10, 2, 1)
if os.path.exists(os.path.join(work, 'opened')):
    fail('plain cell opened a link after reflow')

# Widen back 10 -> 20: the full line and hard breaks are restored.
resize(w, cw, ch, 20, 10)
g, data = grab(w)
width, height = g.width, g.height
cw, ch = width // 20, height // 10
bpp = len(data) // (width * height)
for c in range(20):
    check_color(data, width, bpp, cw, ch, 0, c, c, 'restored row 0')
for c in range(5):
    check_color(data, width, bpp, cw, ch, 1, c, 20 + c, 'restored row 1')
for c, idx in enumerate(range(30, 34)):
    check_color(data, width, bpp, cw, ch, 2, c, idx, 'restored HARD')
for c, idx in enumerate((34, 35, 36)):
    check_color(data, width, bpp, cw, ch, 3, c, idx, 'restored styled blank')
link_click(w, 20, 10, 0, 12)
print('PASS: width reflow restores wrapped line, hard breaks, styled blanks, links')
PY

rm -f "$WORK/ready"
"$BIN" -g 20x10 -e python3 "$WORK/child_width.py" "$WORK" \
  >"$WORK/st.log" 2>&1 &
STPID=$!
i=0
while [ ! -f "$WORK/ready" ] && [ "$i" -lt 100 ]; do
  i=$((i + 1))
  sleep 0.05
done
[ -f "$WORK/ready" ] || { echo "FAIL: child did not finish"; cat "$WORK/st.log"; exit 1; }
sleep 0.3
python3 "$WORK/driver_width.py" "$WORK"
echo 'PASS: width reflow restores wrapped line, hard breaks, styled blanks, links'

kill "$STPID" 2>/dev/null || true
wait "$STPID" 2>/dev/null || true
STPID=

cat >"$WORK/extra_child.py" <<'PY'
import os, re, select, signal, sys, termios, time, tty

mode, work, tag = sys.argv[1:4]
extra = sys.argv[4] if len(sys.argv) > 4 else ''
tty.setraw(0)

def w(s):
    os.write(1, s.encode() if isinstance(s, str) else s)

def color(i):
    return (30 + (i % 6) * 35, 40 + ((i // 6) % 6) * 35, 50 + ((i // 36) % 6) * 35)

def bg(i):
    r, g, b = color(i)
    return '\x1b[48;2;%d;%d;%dm' % (r, g, b)

def touch(name):
    open(os.path.join(work, name), 'w').close()

def wait(name, timeout=20):
    path = os.path.join(work, name)
    deadline = time.time() + timeout
    while time.time() < deadline:
        if os.path.exists(path):
            return
        time.sleep(0.03)
    raise RuntimeError('timeout waiting for ' + name)

def logline(s):
    with open(os.path.join(work, tag + '.log'), 'a') as f:
        f.write(s + '\n')

def dsr():
    os.write(1, b'\x1b[6n')
    buf = b''
    deadline = time.time() + 6
    while time.time() < deadline:
        r, _, _ = select.select([0], [], [], 0.2)
        if r:
            c = os.read(0, 1)
            if not c:
                break
            buf += c
            if buf.endswith(b'R'):
                break
    m = re.search(rb'\x1b\[(\d+);(\d+)R', buf)
    if not m:
        return (-1, -1)
    return (int(m.group(1)), int(m.group(2)))

if mode == 'wide':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    for i in range(8):
        w(bg(i) + 'X')
    w(bg(8) + '宽\x1b[0m')
    touch(tag + '.ready')
    time.sleep(30)

elif mode == 'height':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    for i in range(8):
        w(bg(i) + 'X')
        if i < 7:
            w('\x1b[0m\r\n')
    w('\x1b[0m')
    if extra == 'move':
        w('\x1b[2;1H')
    touch(tag + '.ready')
    time.sleep(30)

elif mode == 'scroll':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    for i, ch in enumerate('abcdefMARKxy'):
        w(bg(i) + ch)
    w('\x1b[0m\r\n')
    for i in range(20, 25):
        w(bg(i) + 'X')
        if i < 24:
            w('\x1b[0m\r\n')
    w('\x1b[0m')
    touch(tag + '.ready')
    time.sleep(30)

elif mode == 'dsr':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    for i in range(10):
        w(bg(i) + 'X')
    w('\x1b[0m')
    touch(tag + '.ready')
    wait(tag + '.go0')
    r, c = dsr(); logline('0 %d %d' % (r, c))
    wait(tag + '.go1')
    r, c = dsr(); logline('1 %d %d' % (r, c))
    wait(tag + '.go2')
    w(bg(20) + 'Z\x1b[0m')
    r, c = dsr(); logline('2 %d %d' % (r, c))
    wait(tag + '.go3')
    r, c = dsr(); logline('3 %d %d' % (r, c))
    wait(tag + '.go4')
    w(bg(21) + 'Q\x1b[0m')
    r, c = dsr(); logline('4 %d %d' % (r, c))
    wait(tag + '.go5')
    r, c = dsr(); logline('5 %d %d' % (r, c))
    wait(tag + '.go6')
    w(bg(22) + 'W\x1b[0m')
    r, c = dsr(); logline('6 %d %d' % (r, c))
    time.sleep(30)

elif mode == 'wrap':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    for i in range(10):
        w(bg(i) + 'X')
    w('\x1b[0m')
    touch(tag + '.ready')
    wait(tag + '.go0')
    r, c = dsr(); logline('0 %d %d' % (r, c))
    wait(tag + '.go1')
    r, c = dsr(); logline('1 %d %d' % (r, c))
    wait(tag + '.go2')
    w(bg(20) + 'Q\x1b[0m')
    r, c = dsr(); logline('2 %d %d' % (r, c))
    time.sleep(30)

elif mode == 'alt':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    for i in range(15):
        w(bg(i) + 'X')
    w('\x1b[0m\x1b[?1049h\x1b[2J\x1b[H')
    for i in range(20, 28):
        w(bg(i) + 'X')
    w('\x1b[0m\x1b[?25l')
    touch(tag + '.ready')
    wait(tag + '.go1')
    w('\x1b[?1049l\x1b[?25l\x1b[0m')
    time.sleep(30)

elif mode == 'sixel':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    w('\x1bPq#1;2;100;0;0#1!30~\x1b\\')
    touch(tag + '.ready')
    time.sleep(30)

elif mode == 'prompt':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    for i in range(10):
        w(bg(i) + 'G\x1b[0m\r\n')
    for i in range(40):
        w(bg(20) + 'p')
    w('\x1b[0m\x1b[12;1H')
    for i in range(4):
        w(bg(21) + '>')
    w('\x1b[0m\x1b[12;39H')
    for i in range(2):
        w(bg(22) + 'R')
    w('\x1b[0m\x1b[12;5H')
    touch(tag + '.ready')
    wait(tag + '.go0')
    r, c = dsr(); logline('0 %d %d' % (r, c))
    time.sleep(30)

elif mode == 'debounce':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    for i in range(10):
        w(bg(i) + 'G\x1b[0m\r\n')
    for _ in range(40):
        w(bg(20) + 'p')
    w('\x1b[0m\x1b[?25l')
    winch_file = os.path.join(work, tag + '.winch')

    def on_winch(signum, frame):
        with open(winch_file, 'a') as f:
            f.write('1\n')

    signal.signal(signal.SIGWINCH, on_winch)
    touch(tag + '.ready')
    time.sleep(30)

elif mode == 'reuse':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    for i in range(12):
        w(bg(i) + 'X' * 16)
        w(bg(i) + '宽')
        if i < 11:
            w('\x1b[0m\r\n')
    w('\x1b[0m\x1b[?25l')
    touch(tag + '.ready')
    time.sleep(30)

elif mode == 'stress':
    w('\x1b[?25l\x1b[0m\x1b[2J\x1b[H')
    for i in range(6):
        w(bg(i) + 'ab宽cd')
        if i < 5:
            w('\x1b[0m\r\n')
    w('\x1b[0m')
    touch(tag + '.ready')
    time.sleep(30)
PY

cat >"$WORK/driver_extra.py" <<'PY'
import os, subprocess, sys, time
from Xlib import X, display
from Xlib.protocol import event

BIN, work = sys.argv[1:3]
child = os.path.join(work, 'extra_child.py')
disp = display.Display()
root = disp.screen().root

def fail(msg):
    print('FAIL:', msg)
    sys.exit(1)

def color(i):
    return (30 + (i % 6) * 35, 40 + ((i // 6) % 6) * 35, 50 + ((i // 36) % 6) * 35)

def find_st():
    deadline = time.time() + 5
    while time.time() < deadline:
        for w in root.query_tree().children:
            try:
                cls = w.get_wm_class()
                attrs = w.get_attributes()
            except Exception:
                continue
            if cls and 'st' in cls and attrs.map_state == X.IsViewable:
                return w
        time.sleep(0.05)
    fail('st window not found')

def grab(w):
    g = w.get_geometry()
    raw = w.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffffff).data
    return g, raw

def cell_bg(data, width, bpp, cw, ch, row, col):
    counts = {}
    for y in range(row * ch + 1, (row + 1) * ch - 1):
        for x in range(col * cw + 1, (col + 1) * cw - 1):
            o = (y * width + x) * bpp
            p = (data[o + 2], data[o + 1], data[o])
            counts[p] = counts.get(p, 0) + 1
    if not counts:
        return (0, 0, 0)
    return max(counts, key=counts.get)

def cell_ink(data, width, bpp, cw, ch, row, col):
    bg = cell_bg(data, width, bpp, cw, ch, row, col)
    n = 0
    for y in range(row * ch + 1, (row + 1) * ch - 1):
        for x in range(col * cw + 1, (col + 1) * cw - 1):
            o = (y * width + x) * bpp
            p = (data[o + 2], data[o + 1], data[o])
            if sum(abs(a - b) for a, b in zip(p, bg)) > 40:
                n += 1
    return n

def check_bg(data, width, bpp, cw, ch, row, col, idx, label):
    got = cell_bg(data, width, bpp, cw, ch, row, col)
    want = color(idx)
    if any(abs(a - b) > 3 for a, b in zip(got, want)):
        fail('%s: cell (%d,%d)=(%r), want %d %r' % (label, row, col, got, idx, want))

def check_default(data, width, bpp, cw, ch, row, col, defbg, label):
    got = cell_bg(data, width, bpp, cw, ch, row, col)
    if any(abs(a - b) > 3 for a, b in zip(got, defbg)):
        fail('%s: cell (%d,%d)=(%r), want default %r' % (label, row, col, got, defbg))

def resize(w, d, cw, ch, cols, rows, wait=0.45):
    w.configure(width=cols * cw, height=rows * ch)
    d.sync()
    time.sleep(wait)

def key(wid, *args):
    subprocess.run(['xdotool', 'key', '--window', wid] + list(args),
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.12)

def typ(wid, text):
    subprocess.run(['xdotool', 'type', '--window', wid, '--delay', '12', text],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.2)

def drag_cells(w, cw, ch, r1, c1, r2, c2):
    x1, y1 = c1 * cw + cw // 2, r1 * ch + ch // 2
    x2, y2 = c2 * cw + cw // 2, r2 * ch + ch // 2
    wid = hex(w.id)
    subprocess.run(['xdotool', 'mousemove', '--window', wid, str(x1), str(y1)],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.08)
    subprocess.run(['xdotool', 'mousedown', '1'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.08)
    subprocess.run(['xdotool', 'mousemove', '--window', wid, str(x2), str(y2)],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.08)
    subprocess.run(['xdotool', 'mouseup', '1'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.25)

def wait_file(path, timeout=10):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if os.path.exists(path):
            return
        time.sleep(0.04)
    fail('timeout waiting for ' + path)

def wait_log(tag, step, timeout=8):
    path = os.path.join(work, tag + '.log')
    deadline = time.time() + timeout
    while time.time() < deadline:
        if os.path.exists(path):
            for line in open(path):
                p = line.split()
                if len(p) == 3 and p[0] == str(step):
                    return int(p[1]), int(p[2])
        time.sleep(0.04)
    fail('timeout waiting for DSR step %s' % step)

def launch(mode, tag, cols, rows, extra=''):
    p = subprocess.Popen([BIN, '-g', '%dx%d' % (cols, rows), '-e', 'python3',
                          child, mode, work, tag, extra],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait_file(os.path.join(work, tag + '.ready'))
    time.sleep(0.35)
    return p, find_st()

def stop(p):
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(timeout=2)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
    time.sleep(0.2)

# A. Wide-character boundary: pair moves whole, padding reclaims on widening.
p, w = launch('wide', 'wide', 10, 4)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 4
bpp = len(data) // (g.width * g.height)
defbg = cell_bg(data, g.width, bpp, cw, ch, 3, 9)
for c in range(8):
    check_bg(data, g.width, bpp, cw, ch, 0, c, c, 'wide initial')
check_bg(data, g.width, bpp, cw, ch, 0, 8, 8, 'wide initial pair')
resize(w, disp, cw, ch, 9, 4)
g, data = grab(w)
cw, ch = g.width // 9, g.height // 4
bpp = len(data) // (g.width * g.height)
check_bg(data, g.width, bpp, cw, ch, 0, 0, 8, 'wide narrow pair lead')
check_bg(data, g.width, bpp, cw, ch, 0, 1, 8, 'wide narrow pair dummy')
check_default(data, g.width, bpp, cw, ch, 0, 2, defbg, 'wide narrow tail')
wid = hex(w.id)
key(wid, 'ctrl+alt+k')
g, data = grab(w)
cw, ch = g.width // 9, g.height // 4
bpp = len(data) // (g.width * g.height)
for c in range(8):
    check_bg(data, g.width, bpp, cw, ch, 0, c, c, 'wide pad row scrollback')
key(wid, 'ctrl+alt+j')
resize(w, disp, cw, ch, 10, 4)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 4
bpp = len(data) // (g.width * g.height)
for c in range(8):
    check_bg(data, g.width, bpp, cw, ch, 0, c, c, 'wide widened')
check_bg(data, g.width, bpp, cw, ch, 0, 8, 8, 'wide widened pair lead')
check_bg(data, g.width, bpp, cw, ch, 0, 9, 8, 'wide widened pair dummy')
check_default(data, g.width, bpp, cw, ch, 1, 0, defbg, 'wide widened no gap row')
stop(p)
print('PASS: wide padding moves pair and reclaims')

# B. Height grow reveals scrollback; shrink retains or trims as Alacritty does.
p, w = launch('height', 'height', 10, 5)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 5
bpp = len(data) // (g.width * g.height)
defbg = cell_bg(data, g.width, bpp, cw, ch, 4, 9)
for r, idx in enumerate(range(3, 8)):
    check_bg(data, g.width, bpp, cw, ch, r, 0, idx, 'height initial')
resize(w, disp, cw, ch, 10, 8)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 8
bpp = len(data) // (g.width * g.height)
for r in range(8):
    check_bg(data, g.width, bpp, cw, ch, r, 0, r, 'height grow 1')
resize(w, disp, cw, ch, 10, 10)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 10
bpp = len(data) // (g.width * g.height)
for r in range(8):
    check_bg(data, g.width, bpp, cw, ch, r, 0, r, 'height grow 2')
for r in (8, 9):
    check_default(data, g.width, bpp, cw, ch, r, 0, defbg, 'height grow blank bottom')
resize(w, disp, cw, ch, 10, 6)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 6
bpp = len(data) // (g.width * g.height)
for r, idx in enumerate(range(2, 8)):
    check_bg(data, g.width, bpp, cw, ch, r, 0, idx, 'height shrink')
wid = hex(w.id)
key(wid, 'ctrl+alt+k')
g, data = grab(w)
cw, ch = g.width // 10, g.height // 6
bpp = len(data) // (g.width * g.height)
for r, idx in enumerate(range(6)):
    check_bg(data, g.width, bpp, cw, ch, r, 0, idx, 'height scrollback retained')
key(wid, 'ctrl+alt+j')
stop(p)

p, w = launch('height', 'heightfit', 10, 8, 'move')
g, data = grab(w)
cw, ch = g.width // 10, g.height // 8
resize(w, disp, cw, ch, 10, 5)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 5
bpp = len(data) // (g.width * g.height)
for r in range(5):
    check_bg(data, g.width, bpp, cw, ch, r, 0, r, 'height fit shrink')
wid = hex(w.id)
key(wid, 'ctrl+alt+k')
g, data = grab(w)
cw, ch = g.width // 10, g.height // 5
bpp = len(data) // (g.width * g.height)
for r in range(5):
    check_bg(data, g.width, bpp, cw, ch, r, 0, r, 'height fit shrink top anchored')
stop(p)
print('PASS: height grow reveals history and shrink keeps cursor visible')

# C. Scrollback reflows, remains reachable, and Vi search finds wrapped text.
p, w = launch('scroll', 'scroll', 12, 4)
g, data = grab(w)
cw, ch = g.width // 12, g.height // 4
resize(w, disp, cw, ch, 6, 4)
g, data = grab(w)
cw, ch = g.width // 6, g.height // 4
bpp = len(data) // (g.width * g.height)
defbg = cell_bg(data, g.width, bpp, cw, ch, 3, 5)
for r, idx in enumerate(range(21, 25)):
    check_bg(data, g.width, bpp, cw, ch, r, 0, idx, 'scroll initial narrow')
wid = hex(w.id)
key(wid, 'ctrl+alt+k')
g, data = grab(w)
cw, ch = g.width // 6, g.height // 4
bpp = len(data) // (g.width * g.height)
for c in range(6):
    check_bg(data, g.width, bpp, cw, ch, 0, c, c, 'scrollback reflow row0')
    check_bg(data, g.width, bpp, cw, ch, 1, c, c + 6, 'scrollback reflow row1')
check_bg(data, g.width, bpp, cw, ch, 2, 0, 20, 'scrollback hard line')
check_bg(data, g.width, bpp, cw, ch, 3, 0, 21, 'scrollback screen top')
key(wid, 'ctrl+alt+j')
key(wid, 'ctrl+shift+space')
key(wid, 'g')
key(wid, 'slash')
typ(wid, 'MARK')
key(wid, 'Return')
time.sleep(0.2)
if subprocess.run(['sh', '-c', 'command -v xclip >/dev/null 2>&1']).returncode == 0:
    key(wid, 'Y')
    out = subprocess.run(['xclip', '-o', '-selection', 'clipboard'],
                         capture_output=True, text=True, timeout=5).stdout
    if 'MARK' not in out:
        fail('Vi search on reflowed history yanked %r' % out)
stop(p)
print('PASS: scrollback reflows and Vi search reaches wrapped history')

# D. Cursor DSR coordinates and pending wrap after width changes.
p, w = launch('dsr', 'dsr', 10, 4)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 4
bpp = len(data) // (g.width * g.height)
defbg = cell_bg(data, g.width, bpp, cw, ch, 3, 9)
key_go = lambda n: open(os.path.join(work, 'dsr.go%d' % n), 'w').close()
key_go(0)
if wait_log('dsr', 0) != (1, 10):
    fail('DSR initial pending col')
resize(w, disp, cw, ch, 12, 4)
g, data = grab(w)
cw, ch = g.width // 12, g.height // 4
key_go(1)
if wait_log('dsr', 1) != (1, 11):
    fail('DSR widened pending cleared and advanced')
key_go(2)
if wait_log('dsr', 2) != (1, 12):
    fail('DSR after Z')
resize(w, disp, cw, ch, 6, 4)
key_go(3)
if wait_log('dsr', 3) != (1, 6):
    fail('DSR shrunk insertion point')
key_go(4)
if wait_log('dsr', 4) != (1, 6):
    fail('DSR pending at new right edge')
resize(w, disp, cw, ch, 8, 4)
key_go(5)
if wait_log('dsr', 5) != (1, 5):
    fail('DSR widened pending cleared again')
key_go(6)
if wait_log('dsr', 6) != (1, 6):
    fail('DSR after W')
time.sleep(0.2)
g, data = grab(w)
cw, ch = g.width // 8, g.height // 4
bpp = len(data) // (g.width * g.height)
for c, idx in enumerate((8, 9, 20, 21, 22)):
    check_bg(data, g.width, bpp, cw, ch, 0, c, idx, 'DSR row0 reflowed tail')
for c in range(5, 8):
    check_default(data, g.width, bpp, cw, ch, 0, c, defbg, 'DSR row0 tail blank')
check_default(data, g.width, bpp, cw, ch, 1, 0, defbg, 'DSR row1 blank')
stop(p)

p, w = launch('wrap', 'wrap', 10, 4)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 4
wrap_go = lambda n: open(os.path.join(work, 'wrap.go%d' % n), 'w').close()
wrap_go(0)
if wait_log('wrap', 0) != (1, 10):
    fail('wrap DSR initial')
resize(w, disp, cw, ch, 5, 4)
wrap_go(1)
if wait_log('wrap', 1) != (1, 5):
    fail('wrap DSR pending kept at new right edge')
wrap_go(2)
if wait_log('wrap', 2) != (2, 2):
    fail('wrap DSR next output wrapped')
time.sleep(0.2)
g, data = grab(w)
cw, ch = g.width // 5, g.height // 4
bpp = len(data) // (g.width * g.height)
for c, idx in enumerate(range(5, 10)):
    check_bg(data, g.width, bpp, cw, ch, 0, c, idx, 'wrap old row intact')
check_bg(data, g.width, bpp, cw, ch, 1, 0, 20, 'wrap next output row')
stop(p)
print('PASS: DSR cursor mapping and pending wrap across widths')

# E. Alternate screen stays clipped; hidden primary reflows; selection clears.
p, w = launch('alt', 'alt', 10, 4)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 4
bpp = len(data) // (g.width * g.height)
defbg = cell_bg(data, g.width, bpp, cw, ch, 3, 9)
for c in range(8):
    check_bg(data, g.width, bpp, cw, ch, 0, c, 20 + c, 'alt initial')
drag_cells(w, cw, ch, 0, 0, 0, 2)
g, data = grab(w)
sel_bg = cell_bg(data, g.width, bpp, cw, ch, 0, 1)
if sel_bg == color(21):
    fail('mouse drag did not create a visible selection')
resize(w, disp, cw, ch, 6, 4)
g, data = grab(w)
cw, ch = g.width // 6, g.height // 4
bpp = len(data) // (g.width * g.height)
for c in range(6):
    check_bg(data, g.width, bpp, cw, ch, 0, c, 20 + c, 'alt clipped narrow')
check_default(data, g.width, bpp, cw, ch, 1, 0, defbg, 'alt no reflow row1')
open(os.path.join(work, 'alt.go1'), 'w').close()
time.sleep(0.5)
g, data = grab(w)
cw, ch = g.width // 6, g.height // 4
bpp = len(data) // (g.width * g.height)
for c in range(6):
    check_bg(data, g.width, bpp, cw, ch, 0, c, 6 + c, 'alt exit primary reflow row0')
for c in range(3):
    check_bg(data, g.width, bpp, cw, ch, 1, c, 12 + c, 'alt exit primary reflow row1')
for c in (3, 4, 5):
    check_default(data, g.width, bpp, cw, ch, 1, c, defbg, 'alt exit row1 tail')
check_default(data, g.width, bpp, cw, ch, 2, 0, defbg, 'alt exit blank row2')
wid = hex(w.id)
key(wid, 'ctrl+alt+k')
g, data = grab(w)
cw, ch = g.width // 6, g.height // 4
bpp = len(data) // (g.width * g.height)
for c in range(6):
    check_bg(data, g.width, bpp, cw, ch, 0, c, c, 'alt exit history reflow row0')
key(wid, 'ctrl+alt+j')
stop(p)

p, w = launch('sixel', 'sixel', 20, 4)
g, data = grab(w)
cw, ch = g.width // 20, g.height // 4
bpp = len(data) // (g.width * g.height)
defbg = cell_bg(data, g.width, bpp, cw, ch, 3, 19)
red_before = 0
for y in range(g.height):
    for x in range(g.width):
        o = (y * g.width + x) * bpp
        r, gg, b = data[o + 2], data[o + 1], data[o]
        if r > 150 and gg < 100 and b < 100:
            red_before += 1
if not red_before:
    fail('sixel image did not draw red pixels')
resize(w, disp, cw, ch, 16, 4)
g, data = grab(w)
bpp = len(data) // (g.width * g.height)
red_after = 0
for y in range(g.height):
    for x in range(g.width):
        o = (y * g.width + x) * bpp
        r, gg, b = data[o + 2], data[o + 1], data[o]
        if r > 150 and gg < 100 and b < 100:
            red_after += 1
if red_after:
    fail('sixel pixels remained after resize')
stop(p)
print('PASS: alt screen clips, primary reflows, selection clears, sixel clears')

# F. Extreme resizes stay alive and render.
p, w = launch('stress', 'stress', 10, 4)
g, data = grab(w)
cw, ch = g.width // 10, g.height // 4
for cols, rows in [(1, 1), (1, 5), (5, 1), (2, 2), (20, 4), (3, 20),
                   (10, 4), (1, 1), (2, 1), (40, 2), (4, 4), (10, 4)] * 2:
    resize(w, disp, cw, ch, cols, rows, 0.18)
    if p.poll() is not None:
        fail('st exited during extreme resize %dx%d' % (cols, rows))
    try:
        grab(w)
    except Exception as e:
        fail('could not grab after resize %dx%d: %r' % (cols, rows, e))
if p.poll() is not None:
    fail('st exited during stress loop')
stop(p)
print('PASS: extreme repeated resizes stay alive')

# G. Bottom-pinned viewport keeps rows after the cursor and maps the cursor
# to its reflowed row (shell prompts redraw relative to that cursor).
p, w = launch('prompt', 'prompt', 40, 12)
g, data = grab(w)
cw, ch = g.width // 40, g.height // 12
bpp = len(data) // (g.width * g.height)
defbg = cell_bg(data, g.width, bpp, cw, ch, 11, 10)
resize(w, disp, cw, ch, 12, 12)
open(os.path.join(work, 'prompt.go0'), 'w').close()
if wait_log('prompt', 0) != (9, 5):
    fail('prompt reflow cursor position mismatch')
time.sleep(0.2)
g, data = grab(w)
cw, ch = g.width // 12, g.height // 12
bpp = len(data) // (g.width * g.height)
for row, idx in enumerate(range(6, 10)):
    check_bg(data, g.width, bpp, cw, ch, row, 0, idx, 'prompt greeting reflow')
for row in range(4, 7):
    check_bg(data, g.width, bpp, cw, ch, row, 0, 20, 'prompt line1 reflow')
for col in range(4):
    check_bg(data, g.width, bpp, cw, ch, 7, col, 20, 'prompt line1 tail')
for col in range(4, 12):
    check_default(data, g.width, bpp, cw, ch, 7, col, defbg, 'prompt line1 tail blank')
for col in range(4):
    check_bg(data, g.width, bpp, cw, ch, 8, col, 21, 'prompt line2 reflow')
for col in range(4, 12):
    check_default(data, g.width, bpp, cw, ch, 8, col, defbg, 'prompt line2 gap')
for row in (9, 10):
    for col in range(12):
        check_default(data, g.width, bpp, cw, ch, row, col, defbg, 'prompt line2 wrapped gap')
for col in (2, 3):
    check_bg(data, g.width, bpp, cw, ch, 11, col, 22, 'prompt line2 right prompt')
for col in (0, 1):
    check_default(data, g.width, bpp, cw, ch, 11, col, defbg, 'prompt line2 right gap')
stop(p)
print('PASS: bottom-pinned prompt reflow')

# I. Width/height resize reuses fitting history rows without changing them.
p, w = launch('reuse', 'reuse', 30, 8)
wid = hex(w.id)
g, data = grab(w)
cw, ch = g.width // 30, g.height // 8
bpp = len(data) // (g.width * g.height)
defbg = cell_bg(data, g.width, bpp, cw, ch, 7, 29)

def check_reuse_rows(data, width, row_lo, count, label):
    for off in range(count):
        idx = row_lo + off
        check_bg(data, width, bpp, cw, ch, off, 0, idx, label + ' cell')
        check_bg(data, width, bpp, cw, ch, off, 16, idx, label + ' wide lead')
        check_bg(data, width, bpp, cw, ch, off, 17, idx, label + ' wide dummy')
        if cell_ink(data, width, bpp, cw, ch, off, 16) == 0 and \
                cell_ink(data, width, bpp, cw, ch, off, 17) == 0:
            fail('%s: wide glyph missing at row %d' % (label, off))

for r in range(8):
    check_bg(data, g.width, bpp, cw, ch, r, 0, r + 4, 'reuse initial row')
    check_bg(data, g.width, bpp, cw, ch, r, 17, r + 4, 'reuse initial wide')
    check_default(data, g.width, bpp, cw, ch, r, 29, defbg, 'reuse initial tail')

resize(w, disp, cw, ch, 24, 8)
g, data = grab(w)
cw, ch = g.width // 24, g.height // 8
bpp = len(data) // (g.width * g.height)
check_reuse_rows(data, g.width, 4, 8, 'reuse shrunk screen')
for r in range(8):
    for col in (18, 20, 23):
        check_default(data, g.width, bpp, cw, ch, r, col, defbg, 'reuse shrunk tail')

key(wid, 'ctrl+alt+k')
time.sleep(0.15)
g, data = grab(w)
bpp = len(data) // (g.width * g.height)
check_reuse_rows(data, g.width, 0, 8, 'reuse shrunk scrollback')
key(wid, 'ctrl+alt+j')
time.sleep(0.15)

resize(w, disp, cw, ch, 30, 8)
g, data = grab(w)
cw, ch = g.width // 30, g.height // 8
bpp = len(data) // (g.width * g.height)
check_reuse_rows(data, g.width, 4, 8, 'reuse widened screen')
for r in range(8):
    for col in (18, 23, 29):
        check_default(data, g.width, bpp, cw, ch, r, col, defbg, 'reuse widened tail')
key(wid, 'ctrl+alt+k')
time.sleep(0.15)
g, data = grab(w)
bpp = len(data) // (g.width * g.height)
check_reuse_rows(data, g.width, 0, 8, 'reuse widened scrollback')
key(wid, 'ctrl+alt+j')
time.sleep(0.15)

resize(w, disp, cw, ch, 30, 12, 0.2)
g, data = grab(w)
cw, ch = g.width // 30, g.height // 12
bpp = len(data) // (g.width * g.height)
check_reuse_rows(data, g.width, 0, 12, 'reuse height grow')
resize(w, disp, cw, ch, 30, 8, 0.2)
g, data = grab(w)
cw, ch = g.width // 30, g.height // 8
bpp = len(data) // (g.width * g.height)
check_reuse_rows(data, g.width, 4, 8, 'reuse height shrink')
stop(p)
print('PASS: reused history rows preserve content and wide pairs')

# H. Rapid live resize debounces shell SIGWINCH until the size settles.
p, w = launch('debounce', 'debounce', 40, 12)
g, data = grab(w)
cw, ch = g.width // 40, g.height // 12
bpp = len(data) // (g.width * g.height)
defbg = cell_bg(data, g.width, bpp, cw, ch, 11, 10)
winch_file = os.path.join(work, 'debounce.winch')

def winch_count():
    try:
        return len(open(winch_file).read().splitlines())
    except FileNotFoundError:
        return 0

base = winch_count()
for _ in range(3):
    resize(w, disp, cw, ch, 12, 12, 0.03)
    resize(w, disp, cw, ch, 40, 12, 0.03)
time.sleep(0.5)
if winch_count() != base:
    fail('rapid resize delivered intermediate SIGWINCH')
g, data = grab(w)
cw, ch = g.width // 40, g.height // 12
bpp = len(data) // (g.width * g.height)
for row in range(10):
    check_bg(data, g.width, bpp, cw, ch, row, 0, row, 'debounce greeting row')
for col in range(40):
    check_bg(data, g.width, bpp, cw, ch, 10, col, 20, 'debounce prompt row')
for col in (0, 20, 39):
    check_default(data, g.width, bpp, cw, ch, 11, col, defbg, 'debounce blank tail')
resize(w, disp, cw, ch, 20, 12, 0.5)
deadline = time.time() + 2
while winch_count() == base and time.time() < deadline:
    time.sleep(0.03)
if winch_count() != base + 1:
    fail('settled resize did not deliver exactly one SIGWINCH')
stop(p)
print('PASS: rapid resize debounces shell resize notifications')

# J. A burst of resized-away-and-back events must still repaint the final view.
p, w = launch('reuse', 'burst', 30, 8)
g, data = grab(w)
cw, ch = g.width // 30, g.height // 8
bpp = len(data) // (g.width * g.height)
defbg = cell_bg(data, g.width, bpp, cw, ch, 7, 29)
for _ in range(50):
    w.configure(width=24 * cw, height=8 * ch)
    w.configure(width=30 * cw, height=8 * ch)
disp.sync()
time.sleep(0.4)
g, data = grab(w)
cw, ch = g.width // 30, g.height // 8
bpp = len(data) // (g.width * g.height)
for r in range(8):
    check_bg(data, g.width, bpp, cw, ch, r, 0, r + 4, 'burst final row')
    check_bg(data, g.width, bpp, cw, ch, r, 17, r + 4, 'burst final wide')
    check_default(data, g.width, bpp, cw, ch, r, 29, defbg, 'burst final tail')
stop(p)
print('PASS: burst resizes repaint the final view')

PY

python3 "$WORK/driver_extra.py" "$BIN" "$WORK"
echo 'PASS: resize reflow checks'
