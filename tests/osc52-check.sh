#!/bin/sh
# Check OSC 52 clipboard modes, selection targeting, focus gating and reads.
#
# Needs Xvfb, xrdb, xclip, python3-Xlib, cc and make.
# Run: ./tests/osc52-check.sh [display]
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

for cmd in Xvfb xrdb xclip python3 cc make; do
	if ! command -v "$cmd" >/dev/null 2>&1; then
		echo "SKIP: $cmd not found"
		exit 0
	fi
done
if ! python3 -c 'import Xlib' >/dev/null 2>&1; then
	echo "SKIP: python3-Xlib not found"
	exit 0
fi

grep -Eq '^enum osc52_mode osc52 = OSC52_ONLY_COPY;$' "$ROOT/config.h" || {
	echo "FAIL: default osc52 must be OSC52_ONLY_COPY"
	exit 1
}

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-osc52.XXXXXX")
STPID=
XVFBPID=
cleanup() {
	[ -n "${STPID:-}" ] && kill "$STPID" 2>/dev/null || true
	[ -n "${XVFBPID:-}" ] && kill "$XVFBPID" 2>/dev/null || true
	wait 2>/dev/null || true
	rm -rf "$WORK"
}
trap cleanup EXIT INT TERM HUP

if [ "${1:-}" ]; then
	case "$1" in
	:*) DISP=$1 ;;
	*) DISP=:$1 ;;
	esac
else
	: >"$WORK/display"
	Xvfb -displayfd 3 -screen 0 640x480x24 -nolisten tcp -noreset \
		3>"$WORK/display" >/dev/null 2>&1 &
	XVFBPID=$!
	i=0
	while [ ! -s "$WORK/display" ] && kill -0 "$XVFBPID" 2>/dev/null &&
		[ "$i" -lt 100 ]; do
		sleep 0.05
		i=$((i + 1))
	done
	if [ ! -s "$WORK/display" ]; then
		echo "FAIL: Xvfb did not start"
		exit 1
	fi
	read -r DNUM <"$WORK/display"
	DISP=":$DNUM"
fi
DISPLAY=$DISP
export DISPLAY

i=0
until xrdb -query >/dev/null 2>&1; do
	i=$((i + 1))
	if [ "$i" -ge 100 ]; then
		echo "FAIL: X server $DISPLAY not ready"
		exit 1
	fi
	sleep 0.05
done

mkdir -p "$WORK/src"
cp "$ROOT/Makefile" "$ROOT/config.mk" "$ROOT"/*.c "$ROOT"/*.h \
	"$ROOT/st.1" "$ROOT/st.info" "$WORK/src/"
cp -R "$ROOT/colorschemes" "$WORK/src/"

cat >"$WORK/probe.py" <<'PY'
import base64
import os
import select
import subprocess
import sys
import termios
import time
import tty
from Xlib import X, Xatom, XK, display
from Xlib.ext import xtest

mode, result_path = sys.argv[1], sys.argv[2]
can_write = mode in ("OSC52_ONLY_COPY", "OSC52_COPY_PASTE")
can_read = mode in ("OSC52_ONLY_PASTE", "OSC52_COPY_PASTE")
finished = False


def finish(ok, msg):
    global finished
    finished = True
    with open(result_path, "w") as f:
        f.write(("PASS " if ok else "FAIL ") + msg + "\n")
    sys.exit(0 if ok else 1)


def require(cond, msg):
    if not cond:
        raise AssertionError(msg)


def drain_input(delay=0.05):
    deadline = time.monotonic() + delay
    while True:
        rem = deadline - time.monotonic()
        if rem <= 0:
            return
        r, _, _ = select.select([0], [], [], rem)
        if not r:
            return
        if not os.read(0, 65536):
            return


read_buf = b""


def read_reply(timeout=0.5):
    global read_buf
    deadline = time.monotonic() + timeout
    while True:
        idx = read_buf.find(b"\x1b]52;")
        if idx > 0:
            raise AssertionError("unexpected terminal input before OSC 52 reply: %r" %
                                 read_buf[:80])
        if idx == 0:
            end = read_buf.find(b"\x07", 5)
            if end >= 0:
                body = read_buf[5:end].decode("ascii")
                read_buf = read_buf[end + 1:]
                sel, b64 = body.split(";", 1)
                return (sel, base64.b64decode(b64, validate=True))
        rem = deadline - time.monotonic()
        if rem <= 0:
            break
        r, _, _ = select.select([0], [], [], rem)
        if not r:
            break
        chunk = os.read(0, 65536)
        if not chunk:
            break
        read_buf += chunk
    if b"\x1b]52;" in read_buf:
        raise AssertionError("incomplete OSC 52 reply")
    if read_buf:
        raise AssertionError("unexpected terminal input: %r" % read_buf[:80])
    return None


def get_sel(name):
    p = subprocess.run(
        ["xclip", "-selection", name, "-o"],
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        timeout=2,
    )
    if p.returncode != 0:
        return None
    return p.stdout.decode("utf-8", "replace")


def set_sel(name, data):
    p = subprocess.run(
        ["xclip", "-selection", name, "-i"],
        input=data.encode("utf-8"),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        timeout=3,
    )
    require(p.returncode == 0, "xclip failed to set %s" % name)
    deadline = time.monotonic() + 1.0
    while time.monotonic() < deadline:
        if get_sel(name) == data:
            return
        time.sleep(0.02)
    raise AssertionError("selection %s was not seeded" % name)


def wait_sel(name, data, timeout=1.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if get_sel(name) == data:
            return
        time.sleep(0.02)
    raise AssertionError(
        "expected %s %r, got %r" % (name, data[:32], (get_sel(name) or "")[:32])
    )


def write_osc(sel, data):
    b64 = base64.b64encode(data.encode("utf-8")).decode("ascii")
    payload = ("\x1b]52;%s;%s\x07" % (sel, b64)).encode("ascii")
    view = memoryview(payload)
    while view:
        view = view[os.write(1, view):]


def query_xtgettcap(name_hex):
    drain_input(0.05)
    os.write(1, b"\x1bP+q" + name_hex + b"\x1b\\")
    buf = b""
    deadline = time.monotonic() + 1.0
    while time.monotonic() < deadline:
        idx = buf.find(b"\x1bP")
        if idx >= 0:
            end = buf.find(b"\x1b\\", idx + 2)
            if end >= 0:
                return buf[idx:end + 2]
        rem = deadline - time.monotonic()
        r, _, _ = select.select([0], [], [], rem)
        if not r:
            break
        chunk = os.read(0, 65536)
        if not chunk:
            break
        buf += chunk
    raise AssertionError("missing XTGETTCAP reply: %r" % buf[:80])


def paste_shortcut(d):
    ctrl = d.keysym_to_keycode(XK.string_to_keysym("Control_L"))
    shift = d.keysym_to_keycode(XK.string_to_keysym("Shift_L"))
    v = d.keysym_to_keycode(XK.string_to_keysym("v"))
    for mod in (ctrl, shift):
        xtest.fake_input(d, X.KeyPress, mod)
    xtest.fake_input(d, X.KeyPress, v)
    xtest.fake_input(d, X.KeyRelease, v)
    for mod in (shift, ctrl):
        xtest.fake_input(d, X.KeyRelease, mod)
    d.sync()


def read_input(count, timeout=2.0):
    data = b""
    deadline = time.monotonic() + timeout
    while len(data) < count:
        rem = deadline - time.monotonic()
        if rem <= 0:
            break
        r, _, _ = select.select([0], [], [], rem)
        if not r:
            break
        chunk = os.read(0, 65536)
        if not chunk:
            break
        data += chunk
    return data


def run_checks():
    owner_path = os.path.join(os.path.dirname(os.path.abspath(result_path)),
                              "owner.py")
    d = display.Display()
    win = d.create_resource_object("window", int(os.environ["WINDOWID"]))
    deadline = time.monotonic() + 2.0
    while time.monotonic() < deadline:
        try:
            if win.get_attributes().map_state == X.IsViewable:
                break
        except Exception:
            pass
        time.sleep(0.02)
    else:
        raise AssertionError("st window did not become viewable")

    def focus_st():
        win.set_input_focus(X.RevertToParent, X.CurrentTime)
        d.sync()
        time.sleep(0.2)

    focus_st()

    if os.environ.get("OSC52_PROBE_TIMEOUT0"):
        drain_input(0.05)
        os.write(1, b"\x1b]52;c;?\x07\x1b]52;c;?\x07")
        replies = [read_reply(2.0), read_reply(2.0)]
        require(replies == [("c", b""), ("c", b"")],
                "%s: back-to-back timeout replies %r" % (mode, replies))
        return

    ms_reply = query_xtgettcap(b"4D73")
    if can_write:
        expected_ms = (b"\x1bP1+r4D73=" +
                       b"\x1b]52;%p1%s;%p2%s\x07".hex().upper().encode() +
                       b"\x1b\\")
        require(ms_reply == expected_ms,
                "%s: XTGETTCAP Ms reply %r" % (mode, ms_reply))
    else:
        require(ms_reply == b"\x1bP0+r4D73\x1b\\",
                "%s: XTGETTCAP Ms unexpectedly available: %r" %
                (mode, ms_reply))

    if mode == "OSC52_DISABLED":
        paste_text = "paste-direct"
        set_sel("clipboard", paste_text)
        drain_input(0.05)
        paste_shortcut(d)
        got = read_input(len(paste_text))
        require(got == paste_text.encode(),
                "%s: direct paste produced %r" % (mode, got))

        incr_text = "paste-incr-0123456789-abcdefghij"
        owner = subprocess.Popen(
            [sys.executable, owner_path, "clipboard", incr_text, "0",
             "paste-incr"],
            stdout=subprocess.PIPE,
            text=True,
        )
        try:
            require(owner.stdout.readline().strip() == "READY",
                    "%s: paste INCR owner did not start" % mode)
            drain_input(0.05)
            paste_shortcut(d)
            got = read_input(len(incr_text), timeout=3.0)
            require(got == incr_text.encode(),
                    "%s: INCR paste produced %r" % (mode, got))
        finally:
            owner.terminate()
            owner.wait(timeout=2)
            owner.stdout.close()

    seed_clip = "clip-seed-" + mode
    seed_prim = "prim-seed-" + mode
    set_sel("clipboard", seed_clip)
    set_sel("primary", seed_prim)

    write_osc("c", "clip-write")
    if can_write:
        wait_sel("clipboard", "clip-write")
    else:
        time.sleep(0.2)
    exp_clip = "clip-write" if can_write else seed_clip
    exp_prim = seed_prim
    require(get_sel("clipboard") == exp_clip,
            "%s: c write changed clipboard to %r" % (mode, get_sel("clipboard")))
    require(get_sel("primary") == exp_prim,
            "%s: c write touched primary" % mode)

    write_osc("p", "prim-write")
    if can_write:
        wait_sel("primary", "prim-write")
    else:
        time.sleep(0.2)
    exp_prim = "prim-write" if can_write else seed_prim
    require(get_sel("clipboard") == exp_clip,
            "%s: p write touched clipboard" % mode)
    require(get_sel("primary") == exp_prim,
            "%s: p write changed primary to %r" % (mode, get_sel("primary")))

    write_osc("s", "sec-write")
    if can_write:
        wait_sel("primary", "sec-write")
    else:
        time.sleep(0.2)
    exp_prim = "sec-write" if can_write else seed_prim
    require(get_sel("clipboard") == exp_clip,
            "%s: s write touched clipboard" % mode)
    require(get_sel("primary") == exp_prim,
            "%s: s write changed primary to %r" % (mode, get_sel("primary")))

    write_osc("", "empty-target-write")
    if can_write:
        wait_sel("clipboard", "empty-target-write")
    else:
        time.sleep(0.2)
    exp_clip = "empty-target-write" if can_write else exp_clip
    require(get_sel("clipboard") == exp_clip,
            "%s: empty target write changed clipboard to %r" %
            (mode, get_sel("clipboard")))
    require(get_sel("primary") == exp_prim,
            "%s: empty target write touched primary" % mode)

    write_osc("x", "ignored-target")
    time.sleep(0.2)
    require(get_sel("clipboard") == exp_clip and get_sel("primary") == exp_prim,
            "%s: unknown OSC 52 target modified selections" % mode)

    read_clip = "clip-read-" + mode
    read_prim = "prim-read-" + mode
    set_sel("clipboard", read_clip)
    set_sel("primary", read_prim)

    def query_sel(sel, expected, allowed):
        drain_input(0.03)
        os.write(1, ("\x1b]52;%s;?\x07" % sel).encode("ascii"))
        reply = read_reply(8.0 if allowed else 0.3)
        if allowed:
            require(reply is not None,
                    "%s: OSC 52 read %s got no reply" % (mode, sel))
            require(reply == (sel, expected.encode("utf-8")),
                    "%s: OSC 52 read %s replied %r" % (mode, sel, reply))
        else:
            require(reply is None,
                    "%s: OSC 52 read %s unexpectedly replied %r" %
                    (mode, sel, reply))

    query_sel("c", read_clip, can_read)
    query_sel("p", read_prim, can_read)
    query_sel("s", read_prim, can_read)

    drain_input(0.03)
    os.write(1, b"\x1b]52;x;?\x07")
    require(read_reply(0.3) is None,
            "%s: unknown OSC 52 read target replied" % mode)

    if can_read:
        large = "L" * (5 * 1024 * 1024)
        set_sel("clipboard", large)
        query_sel("c", large, True)

    focus_clip = "focus-clip-" + mode
    focus_prim = "focus-prim-" + mode
    set_sel("clipboard", focus_clip)
    set_sel("primary", focus_prim)

    root = d.screen().root
    root.set_input_focus(X.RevertToParent, X.CurrentTime)
    d.sync()
    time.sleep(0.25)

    write_osc("c", "unfocused-write")
    time.sleep(0.25)
    require(get_sel("clipboard") == focus_clip,
            "%s: unfocused window accepted OSC 52 write" % mode)

    drain_input(0.03)
    os.write(1, b"\x1b]52;c;?\x07")
    require(read_reply(0.35) is None,
            "%s: unfocused window answered OSC 52 query" % mode)

    focus_st()
    write_osc("c", "focused-write")
    if can_write:
        wait_sel("clipboard", "focused-write")
    else:
        time.sleep(0.2)
    exp_clip = "focused-write" if can_write else focus_clip
    require(get_sel("clipboard") == exp_clip,
            "%s: focused write result %r" % (mode, get_sel("clipboard")))
    require(get_sel("primary") == focus_prim,
            "%s: focused clipboard write touched primary" % mode)

    if can_write:
        large_write = "W" * (5 * 1024 * 1024)
        set_sel("clipboard", "large-write-seed-" + mode)
        write_osc("c", large_write)
        wait_sel("clipboard", large_write, timeout=8.0)
        require(get_sel("primary") == focus_prim,
                "%s: large clipboard write touched primary" % mode)
    if mode == "OSC52_ONLY_COPY":
        set_sel("clipboard", "overflow-seed-" + mode)
        write_osc("c", "X" * (13 * 1024 * 1024))
        time.sleep(1.0)
        require(get_sel("clipboard") == "overflow-seed-" + mode,
                "%s: oversized OSC 52 write changed clipboard" % mode)

    if can_read:
        focus_st()
        owner = subprocess.Popen(
            [sys.executable, owner_path, "clipboard", "refused", "0.1",
             "none"],
            stdout=subprocess.PIPE,
            text=True,
        )
        try:
            require(owner.stdout.readline().strip() == "READY",
                    "%s: refusing selection owner did not start" % mode)
            drain_input(0.05)
            os.write(1, b"\x1b]52;c;?\x07")
            reply = read_reply(1.0)
            require(reply == ("c", b""),
                    "%s: refused OSC 52 read reply %r" % (mode, reply))
        finally:
            owner.terminate()
            owner.wait(timeout=2)
            owner.stdout.close()

        owner = subprocess.Popen(
            [sys.executable, owner_path, "clipboard", "parallel-paste", "0",
             "pending-paste"],
            stdout=subprocess.PIPE,
            text=True,
        )
        try:
            require(owner.stdout.readline().strip() == "READY",
                    "%s: parallel paste owner did not start" % mode)
            drain_input(0.05)
            os.write(1, b"\x1b]52;c;?\x07")
            time.sleep(0.1)
            paste_shortcut(d)
            got = read_input(len("parallel-paste"), timeout=2.0)
            require(got == b"parallel-paste",
                    "%s: paste dropped during pending OSC 52 read: %r" %
                    (mode, got))
            reply = read_reply(5.0)
            require(reply == ("c", b""),
                    "%s: pending OSC 52 read reply %r" % (mode, reply))
        finally:
            owner.terminate()
            owner.wait(timeout=2)
            owner.stdout.close()

        owner = subprocess.Popen(
            [sys.executable, owner_path, "primary", "race-primary", "0.6"],
            stdout=subprocess.PIPE,
            text=True,
        )
        try:
            require(owner.stdout.readline().strip() == "READY",
                    "%s: slow selection owner did not start" % mode)
            tmp = d.screen().root.create_window(
                0, 0, 1, 1, 0, d.screen().root_depth, X.InputOutput)
            clipboard = d.intern_atom("CLIPBOARD")
            tmp.set_selection_owner(clipboard, X.CurrentTime)
            d.sync()
            tmp.destroy()
            d.sync()
            require(d.get_selection_owner(clipboard) == 0,
                    "%s: clipboard still has an owner" % mode)
            drain_input(0.05)
            os.write(1, b"\x1b]52;p;?\x07")
            time.sleep(0.15)
            paste_shortcut(d)
            reply = read_reply(2.0)
            require(reply == ("p", b"race-primary"),
                    "%s: OSC 52 read disrupted by failed paste: %r" %
                    (mode, reply))
        finally:
            owner.terminate()
            owner.wait(timeout=2)
            owner.stdout.close()

        owner = subprocess.Popen(
            [sys.executable, owner_path, "clipboard", "late-timeout", "3"],
            stdout=subprocess.PIPE,
            text=True,
        )
        try:
            require(owner.stdout.readline().strip() == "READY",
                    "%s: late selection owner did not start" % mode)
            drain_input(0.05)
            os.write(1, b"\x1b]52;c;?\x07")
            reply = read_reply(5.0)
            require(reply == ("c", b""),
                    "%s: silent selection owner reply %r" % (mode, reply))
            require(read_reply(2.0) is None,
                    "%s: late selection response produced input" % mode)
        finally:
            owner.terminate()
            owner.wait(timeout=2)
            owner.stdout.close()

        owner = subprocess.Popen(
            [sys.executable, owner_path, "clipboard", "partial-incr", "0",
             "stall-incr"],
            stdout=subprocess.PIPE,
            text=True,
        )
        try:
            require(owner.stdout.readline().strip() == "READY",
                    "%s: partial INCR owner did not start" % mode)
            drain_input(0.05)
            os.write(1, b"\x1b]52;c;?\x07")
            reply = read_reply(5.0)
            require(reply == ("c", b""),
                    "%s: partial INCR timeout reply %r" % (mode, reply))
        finally:
            owner.terminate()
            owner.wait(timeout=2)
            owner.stdout.close()

        old_owner = subprocess.Popen(
            [sys.executable, owner_path, "clipboard", "stale-old", "3"],
            stdout=subprocess.PIPE,
            text=True,
        )
        new_owner = None
        try:
            require(old_owner.stdout.readline().strip() == "READY",
                    "%s: stale selection owner did not start" % mode)
            drain_input(0.05)
            os.write(1, b"\x1b]52;c;?\x07")
            reply = read_reply(6.0)
            require(reply == ("c", b""),
                    "%s: stale selection owner timeout reply %r" % (mode, reply))
            new_owner = subprocess.Popen(
                [sys.executable, owner_path, "clipboard", "fresh-new", "1.4"],
                stdout=subprocess.PIPE,
                text=True,
            )
            require(new_owner.stdout.readline().strip() == "READY",
                    "%s: fresh selection owner did not start" % mode)
            drain_input(0.05)
            os.write(1, b"\x1b]52;c;?\x07")
            reply = read_reply(8.0)
            require(reply == ("c", b"fresh-new"),
                    "%s: late response contaminated next read: %r" %
                    (mode, reply))
        finally:
            for proc in (new_owner, old_owner):
                if proc is not None:
                    proc.terminate()
                    proc.wait(timeout=2)
                    proc.stdout.close()

        owner = subprocess.Popen(
            [sys.executable, owner_path, "clipboard", "wrong-prop-late",
             "3", "wrong-prop"],
            stdout=subprocess.PIPE,
            text=True,
        )
        try:
            require(owner.stdout.readline().strip() == "READY",
                    "%s: wrong-property owner did not start" % mode)
            drain_input(0.05)
            os.write(1, b"\x1b]52;c;?\x07")
            reply = read_reply(5.0)
            require(reply == ("c", b""),
                    "%s: wrong-property timeout reply %r" % (mode, reply))
            require(read_reply(2.0) is None,
                    "%s: wrong-property response produced input" % mode)
        finally:
            owner.terminate()
            owner.wait(timeout=2)
            owner.stdout.close()

        old_owner = subprocess.Popen(
            [sys.executable, owner_path, "clipboard", "stale-none", "3",
             "none"],
            stdout=subprocess.PIPE,
            text=True,
        )
        new_owner = None
        try:
            require(old_owner.stdout.readline().strip() == "READY",
                    "%s: late-none owner did not start" % mode)
            drain_input(0.05)
            os.write(1, b"\x1b]52;c;?\x07")
            reply = read_reply(6.0)
            require(reply == ("c", b""),
                    "%s: late-none timeout reply %r" % (mode, reply))
            new_owner = subprocess.Popen(
                [sys.executable, owner_path, "clipboard", "fresh-after-none",
                 "1.4"],
                stdout=subprocess.PIPE,
                text=True,
            )
            require(new_owner.stdout.readline().strip() == "READY",
                    "%s: fresh owner after none did not start" % mode)
            drain_input(0.05)
            os.write(1, b"\x1b]52;c;?\x07")
            reply = read_reply(8.0)
            require(reply == ("c", b"fresh-after-none"),
                    "%s: late None response aborted next read: %r" %
                    (mode, reply))
        finally:
            for proc in (new_owner, old_owner):
                if proc is not None:
                    proc.terminate()
                    proc.wait(timeout=2)
                    proc.stdout.close()

        after_timeout = "after-timeout-" + mode
        set_sel("clipboard", after_timeout)
        query_sel("c", after_timeout, True)


old_termios = termios.tcgetattr(0)
try:
    tty.setraw(0)
    run_checks()
    finish(True, mode)
except SystemExit:
    raise
except BaseException as e:
    finish(False, "%s: %s: %s" % (mode, type(e).__name__, e))
finally:
    termios.tcsetattr(0, termios.TCSANOW, old_termios)
PY

cat >"$WORK/owner.py" <<'PY'
import sys
import time
from Xlib import X, Xatom, display
from Xlib.protocol import event

name, text, delay = sys.argv[1], sys.argv[2], float(sys.argv[3])
behavior = sys.argv[4] if len(sys.argv) > 4 else "normal"
d = display.Display()
screen = d.screen()
win = screen.root.create_window(0, 0, 1, 1, 0, screen.root_depth, X.InputOutput)
sel = Xatom.PRIMARY if name == "primary" else d.intern_atom("CLIPBOARD")
win.set_selection_owner(sel, X.CurrentTime)
d.sync()
print("READY", flush=True)


def send_notify(req, selection, target, prop, timestamp):
    notified = event.SelectionNotify(
        requestor=req,
        selection=selection,
        target=target,
        property=prop,
        time=timestamp,
    )
    d.send_event(req, notified, event_mask=0, propagate=False)
    d.sync()


state = None
while True:
    e = d.next_event()
    if behavior == "paste-incr" and e.type == X.PropertyNotify and state:
        if (e.window == state["req"] and e.atom == state["prop"] and
                e.state == X.PropertyDelete and not state["done"]):
            data = state["data"]
            if state["offset"] < len(data):
                chunk = data[state["offset"]:state["offset"] + 4]
                state["offset"] += len(chunk)
                state["req"].change_property(
                    state["prop"], state["target"], 8, chunk)
            else:
                state["req"].change_property(
                    state["prop"], state["target"], 8, b"")
                state["done"] = True
            d.sync()
        continue
    if e.type != X.SelectionRequest:
        continue
    prop = e.property or e.target
    if behavior == "paste-incr":
        req = e.requestor
        try:
            req.change_attributes(event_mask=X.PropertyChangeMask)
            req.change_property(prop, d.intern_atom("INCR"), 32,
                                [len(text.encode("utf-8"))])
        except Exception:
            prop = 0
        send_notify(req, e.selection, e.target, prop, e.time)
        if prop:
            state = {
                "req": req,
                "prop": prop,
                "target": e.target,
                "data": text.encode("utf-8"),
                "offset": 0,
                "done": False,
            }
        continue
    if behavior == "stall-incr":
        try:
            e.requestor.change_property(
                prop, d.intern_atom("INCR"), 32, [len(text.encode("utf-8"))])
        except Exception:
            prop = 0
        send_notify(e.requestor, e.selection, e.target, prop, e.time)
        if prop:
            time.sleep(0.2)
            try:
                e.requestor.change_property(
                    prop, e.target, 8, text.encode("utf-8"))
            except Exception:
                pass
            d.sync()
        continue
    if behavior == "pending-paste":
        if e.property != e.selection:
            continue
        prop = e.property
        try:
            e.requestor.change_property(
                prop, e.target, 8, text.encode("utf-8"))
        except Exception:
            prop = 0
        send_notify(e.requestor, e.selection, e.target, prop, e.time)
        continue
    time.sleep(delay)
    if behavior == "none":
        send_notify(e.requestor, e.selection, e.target, 0, e.time)
        continue
    if behavior == "wrong-prop":
        wrong = e.target
        try:
            e.requestor.change_property(
                wrong, e.target, 8, text.encode("utf-8"))
        except Exception:
            wrong = 0
        send_notify(e.requestor, e.selection, e.target, wrong, e.time)
        continue
    try:
        e.requestor.change_property(prop, e.target, 8, text.encode("utf-8"))
    except Exception:
        prop = 0
    send_notify(e.requestor, e.selection, e.target, prop, e.time)
PY

if command -v tic >/dev/null 2>&1 && command -v infocmp >/dev/null 2>&1; then
	CHECK_TERMINFO=1
else
	CHECK_TERMINFO=0
fi

for mode in OSC52_DISABLED OSC52_ONLY_COPY OSC52_ONLY_PASTE OSC52_COPY_PASTE; do
	cp "$ROOT/config.h" "$WORK/src/config.h"
	case "$mode" in
	OSC52_ONLY_COPY) expr='(OSC52_ONLY_COPY)' ;;
	OSC52_COPY_PASTE) expr='3' ;;
	*) expr="$mode" ;;
	esac
	sed -i "s|^enum osc52_mode osc52 = .*|enum osc52_mode   osc52 = $expr; /* osc52 mode */|" \
		"$WORK/src/config.h"
	grep -Fq "enum osc52_mode   osc52 = $expr; /* osc52 mode */" \
		"$WORK/src/config.h" || {
		echo "FAIL: could not select $mode in config.h"
		exit 1
	}
	touch "$WORK/src/config.h"
	rm -f "$WORK/src/st" "$WORK/src/st.o" "$WORK/src/x.o"
	if ! make -C "$WORK/src" >"$WORK/build-$mode.log" 2>&1; then
		echo "FAIL: build $mode"
		sed -n '1,100p' "$WORK/build-$mode.log"
		exit 1
	fi
	cp "$WORK/src/st" "$WORK/st-$mode"
	if [ "$CHECK_TERMINFO" = 1 ]; then
		dest="$WORK/dest-$mode"
		rm -rf "$dest"
		if ! make -C "$WORK/src" install DESTDIR="$dest" CFLAGS=-O0 \
			>"$WORK/install-$mode.log" 2>&1; then
			echo "FAIL: install $mode"
			sed -n '1,100p' "$WORK/install-$mode.log"
			exit 1
		fi
		ti="$dest/usr/local/share/terminfo"
		if ! TERMINFO="$ti" infocmp -x st-256color \
			>"$WORK/ti-$mode.out" 2>"$WORK/ti-$mode.err"; then
			echo "FAIL: infocmp $mode"
			cat "$WORK/ti-$mode.err"
			exit 1
		fi
		grep -q 'Sxl' "$WORK/ti-$mode.out" || {
			echo "FAIL: $mode terminfo lacks Sxl"
			exit 1
		}
		if grep -q 'Ms=' "$WORK/ti-$mode.out"; then
			have_ms=yes
		else
			have_ms=no
		fi
		case "$mode" in
		OSC52_ONLY_COPY|OSC52_COPY_PASTE) want_ms=yes ;;
		*) want_ms=no ;;
		esac
		if [ "$have_ms" != "$want_ms" ]; then
			echo "FAIL: $mode terminfo Ms=$have_ms (want $want_ms)"
			exit 1
		fi
	fi
done

t0src="$WORK/t0src"
cp -R "$WORK/src" "$t0src"
rm -f "$t0src/st" "$t0src"/*.o
sed -i 's/^#define OSC52_TIMEOUT_MS 2000$/#define OSC52_TIMEOUT_MS 0/' "$t0src/x.c"
grep -q '^#define OSC52_TIMEOUT_MS 0$' "$t0src/x.c" || {
	echo "FAIL: could not set zero OSC52 timeout"
	exit 1
}
if ! make -C "$t0src" >"$WORK/build-timeout0.log" 2>&1; then
	echo "FAIL: build timeout0"
	sed -n '1,100p' "$WORK/build-timeout0.log"
	exit 1
fi
cp "$t0src/st" "$WORK/st-timeout0"

for mode in OSC52_DISABLED OSC52_ONLY_COPY OSC52_ONLY_PASTE OSC52_COPY_PASTE; do
	result="$WORK/result-$mode"
	rm -f "$result"
	"$WORK/st-$mode" -T st-osc52 -g 80x24 -e python3 "$WORK/probe.py" \
		"$mode" "$result" >"$WORK/st-$mode.out" 2>"$WORK/st-$mode.err" &
	STPID=$!
	i=0
	while [ ! -s "$result" ] && kill -0 "$STPID" 2>/dev/null &&
		[ "$i" -lt 1600 ]; do
		sleep 0.05
		i=$((i + 1))
	done
	if [ ! -s "$result" ]; then
		echo "FAIL: $mode timed out"
		cat "$WORK/st-$mode.err"
		exit 1
	fi
	echo "$mode: $(cat "$result")"
	i=0
	while kill -0 "$STPID" 2>/dev/null && [ "$i" -lt 100 ]; do
		sleep 0.02
		i=$((i + 1))
	done
	kill "$STPID" 2>/dev/null || true
	wait "$STPID" 2>/dev/null || true
	STPID=
	if ! grep -q '^PASS ' "$result"; then
		cat "$WORK/st-$mode.err"
		exit 1
	fi
	if [ "$mode" = OSC52_ONLY_COPY ] &&
		! grep -q 'erresc: string sequence too long' "$WORK/st-$mode.err"; then
		echo "FAIL: $mode did not report oversized OSC string"
		cat "$WORK/st-$mode.err"
		exit 1
	fi
done

result="$WORK/result-timeout0"
rm -f "$result"
OSC52_PROBE_TIMEOUT0=1 "$WORK/st-timeout0" -T st-osc52 -g 80x24 \
	-e python3 "$WORK/probe.py" OSC52_COPY_PASTE "$result" \
	>"$WORK/st-timeout0.out" 2>"$WORK/st-timeout0.err" &
STPID=$!
i=0
while [ ! -s "$result" ] && kill -0 "$STPID" 2>/dev/null &&
	[ "$i" -lt 400 ]; do
	sleep 0.05
	i=$((i + 1))
done
if [ ! -s "$result" ]; then
	echo "FAIL: timeout0 timed out"
	cat "$WORK/st-timeout0.err"
	exit 1
fi
echo "TIMEOUT0: $(cat "$result")"
i=0
while kill -0 "$STPID" 2>/dev/null && [ "$i" -lt 100 ]; do
	sleep 0.02
	i=$((i + 1))
done
kill "$STPID" 2>/dev/null || true
wait "$STPID" 2>/dev/null || true
STPID=
if ! grep -q '^PASS ' "$result"; then
	cat "$WORK/st-timeout0.err"
	exit 1
fi

echo "PASS: osc52-check"
