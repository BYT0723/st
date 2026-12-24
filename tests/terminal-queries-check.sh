#!/bin/sh
# Check terminal query protocols: DECRQM, DA1/DA2, DECRQSS and XTGETTCAP.
#
# Needs Xvfb, xrdb and python3.
# Run: ./tests/terminal-queries-check.sh [display]
set -eu

DISPLAY_NUM=${1:-:87}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN:-$ROOT/st}
VERSION=$(sed -n 's/^VERSION *= *//p' "$ROOT/config.mk")

for cmd in Xvfb xrdb python3; do
  command -v "$cmd" >/dev/null || { echo "SKIP: $cmd not installed"; exit 0; }
done
[ -x "$BIN" ] || { echo "FAIL: $BIN missing; build st first"; exit 1; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/st-queries.XXXXXX")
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

cat >"$WORK/probe.py" <<'PY'
import os
import select
import sys
import termios
import time
import tty

out = sys.argv[1]
results = []


def recv_reply():
    data = b''
    deadline = time.monotonic() + 2.0
    while time.monotonic() < deadline:
        r, _, _ = select.select([0], [], [], 0.2)
        if not r:
            break
        chunk = os.read(0, 4096)
        if not chunk:
            break
        data += chunk
    return data


def query(name, seq):
    os.write(1, seq)
    results.append((name, recv_reply()))


def send(seq):
    os.write(1, seq)
    time.sleep(0.05)


def drain():
    while select.select([0], [], [], 0.05)[0]:
        os.read(0, 4096)


old = termios.tcgetattr(0)
try:
    tty.setraw(0)
    results.append(('term_env', os.environ.get('TERM', '').encode()))
    results.append(('colorterm_env', os.environ.get('COLORTERM', '').encode()))

    query('da1', b'\x1b[c')
    query('da1_0', b'\x1b[0c')
    query('decid', b'\x1bZ')
    query('da2', b'\x1b[>c')
    query('da2_0', b'\x1b[>0c')
    query('da2_1', b'\x1b[>1c')
    query('xtversion', b'\x1b[>q')
    query('xtversion_0', b'\x1b[>0q')
    query('xtversion_1', b'\x1b[>1q')
    query('xtwinops_11', b'\x1b[11t')
    query('xtwinops_13', b'\x1b[13t')
    query('xtwinops_14', b'\x1b[14t')
    query('xtwinops_15', b'\x1b[15t')
    query('xtwinops_16', b'\x1b[16t')
    query('xtwinops_18', b'\x1b[18t')
    query('xtwinops_19', b'\x1b[19t')
    query('xtwinops_20', b'\x1b[20t')
    query('xtwinops_21', b'\x1b[21t')
    send(b'\x1b[8;30;100t')
    send(b'\x1b[77t')
    query('xtwinops_18_after_ignored', b'\x1b[18t')

    for m in (2026, 1007, 1016, 2031, 47, 1047, 1049):
        query('priv_default_%d' % m, b'\x1b[?%d$p' % m)
    for m in (25, 7):
        query('priv_default_%d' % m, b'\x1b[?%d$p' % m)
    for m in (9999, 1001, 1005, 1015, 1048):
        query('priv_default_%d' % m, b'\x1b[?%d$p' % m)
    for m in (4, 2, 12, 20, 999):
        query('ansi_default_%d' % m, b'\x1b[%d$p' % m)

    for m in (1, 5, 6, 7, 25, 9, 1000, 1002, 1003, 1004, 1006, 1007, 1016,
              1034, 47, 1047, 1049, 2004, 2026):
        send(b'\x1b[?%dh' % m)
        drain()
        query('priv_set_%d' % m, b'\x1b[?%d$p' % m)
        send(b'\x1b[?%dl' % m)
        drain()
        query('priv_reset_%d' % m, b'\x1b[?%d$p' % m)

    send(b'\x1b[?2031h')
    drain()
    query('priv_set_2031', b'\x1b[?2031$p')
    send(b'\x1b[?2031l')
    drain()
    query('priv_reset_2031', b'\x1b[?2031$p')

    for m in (2, 4, 12, 20):
        send(b'\x1b[%dh' % m)
        drain()
        query('ansi_set_%d' % m, b'\x1b[%d$p' % m)
        send(b'\x1b[%dl' % m)
        drain()
        query('ansi_reset_%d' % m, b'\x1b[%d$p' % m)

    send(b'\x1b[>4;2m')
    drain()
    query('decqss_sgr_after_gt_m', b'\x1bP$qm\x1b\\')

    send(b'\x1b[>4h')
    drain()
    query('ansi_after_gt_h', b'\x1b[4$p')

    query('decqss_sgr_default', b'\x1bP$qm\x1b\\')
    send(b'\x1b[0;1;3;4:3;38;2;12;34;56;48;5;200;58:2::10:20:30m')
    query('decqss_sgr_set', b'\x1bP$qm\x1b\\')
    reply = results[-1][1]
    if reply.startswith(b'\x1bP1$r') and reply.endswith(b'm\x1b\\'):
        os.write(1, b'\x1b[' + reply[5:-3] + b'm')
        time.sleep(0.02)
        os.write(1, b'\x1bP$qm\x1b\\')
    results.append(('decqss_sgr_roundtrip', recv_reply()))
    send(b'\x1b[0m')

    send(b'\x1b[2;10r')
    query('decqss_region', b'\x1bP$qr\x1b\\')
    send(b'\x1b[r')
    query('decqss_region_default', b'\x1bP$qr\x1b\\')

    query('decqss_cursor_default', b'\x1bP$q q\x1b\\')
    send(b'\x1b[4 q')
    query('decqss_cursor_set', b'\x1bP$q q\x1b\\')
    send(b'\x1b[2 q')
    query('decqss_cursor_reset', b'\x1bP$q q\x1b\\')

    query('decqss_unknown', b'\x1bP$q"p\x1b\\')
    query('decqss_empty', b'\x1bP$q\x1b\\')
    query('decqss_extra', b'\x1bP$qmm\x1b\\')
    query('decqss_s', b'\x1bP$qs\x1b\\')
    query('decqss_t', b'\x1bP$qt\x1b\\')
    query('decqss_cpp', b'\x1bP$q$|\x1b\\')
    query('decqss_deca', b'\x1bP$q"q\x1b\\')

    for name, h in (('tn', '544E'), ('co', '436F'), ('colors', '636f6c6f7273'),
                    ('name', '6E616D65'), ('rgb', '524742'), ('tc', '5463'),
                    ('cols', '636F6C73'), ('lines', '6C696E6573'),
                    ('ms', '4D73'), ('se', '5365'), ('ss', '5373'),
                    ('su', '5375'), ('smulx', '536D756C78'),
                    ('setulc', '536574756C63'), ('kmous', '6B6D6F7573'),
                    ('kbs', '6B6273'), ('smcup', '736D637570'),
                    ('rmcup', '726D637570'), ('smkx', '736D6B78'),
                    ('rmkx', '726D6B78')):
        query('xtgettcap_' + name, b'\x1bP+q' + h.encode() + b'\x1b\\')
    query('xtgettcap_unknown', b'\x1bP+q666f6f\x1b\\')
    query('xtgettcap_multi', b'\x1bP+q544E;436F;524742;666F6F\x1b\\')
    query('xtgettcap_odd', b'\x1bP+q544\x1b\\')
    query('xtgettcap_badhex', b'\x1bP+qZZ\x1b\\')
    query('xtgettcap_empty', b'\x1bP+q\x1b\\')
    query('xtgettcap_trailing', b'\x1bP+q544E;\x1b\\')
    longname = b'A' * 511
    query('xtgettcap_long',
          b'\x1bP+q' + longname.hex().encode() + b'\x1b\\')

    send(b'\x1b]0;Base\x07')
    os.write(1, b'\x1b]2;' + b'A' * (4 * 1024 * 1024 + 1024) + b'\x07')
    time.sleep(0.5)
    query('title_after_oversize', b'\x1b[20t')

    send(b'\x1b]0;Battle Title\x07')
    query('title_20_set', b'\x1b[20t')
    query('title_21_set', b'\x1b[21t')
    send(b'\x1b[22;0t')
    send(b'\x1b]2;Second Window\x07')
    send(b'\x1b]1;Second Icon\x07')
    query('title_20_pushed', b'\x1b[20t')
    query('title_21_pushed', b'\x1b[21t')
    send(b'\x1b[23;0t')
    query('title_20_pop', b'\x1b[20t')
    query('title_21_pop', b'\x1b[21t')
    send(b'\x1b[22;1t')
    send(b'\x1b]1;Icon Only\x07')
    send(b'\x1b[23;1t')
    query('title_20_iconpop', b'\x1b[20t')
    query('title_21_iconpop', b'\x1b[21t')
    send(b'\x1b[22;2t')
    send(b'\x1b]2;Win Only\x07')
    send(b'\x1b[23;2t')
    query('title_20_winpop', b'\x1b[20t')
    query('title_21_winpop', b'\x1b[21t')
    send(b'\x1bc')
    query('title_20_ris', b'\x1b[20t')
    query('title_21_ris', b'\x1b[21t')
    send(b'\x1b[23;0t')
    query('title_21_ris_pop', b'\x1b[21t')
    query('xtwinops_18_after_ris', b'\x1b[18t')
    query('rep_huge', b'x\x1b[999999999b\x1b[5n')

    # Invalid parser input and C1/cancel handling.
    send(b'\x1b[0m\x1b[4;58:5:999mX\x1b[0m')
    send(b'\x1b[' + b'38;' * 15 + b'38m')
    send(b'\x1b[5;5H\x1b[-1S\x1b[-1T\x1b[-1L\x1b[-1M\x1b[-1X')
    query('dsr_after_bad', b'\x1b[6n')
    send(b'\x1b[0m\x1b[2J\x1b[1;10H\x1b[1\x18Z')
    query('dsr_after_can', b'\x1b[6n')
    send(b'\x1b[3;4H')
    query('c1_csi_dsr', b'\xc2\x9b6n')
    query('alive_after_bad', b'\x1b[c')

    with open(out, 'w') as f:
        for name, data in results:
            f.write('%s %s\n' % (name, data.hex()))

finally:
    termios.tcsetattr(0, termios.TCSADRAIN, old)
PY

"$BIN" -T st -g 60x12 -e python3 "$WORK/probe.py" "$WORK/replies" >"$WORK/st.log" 2>&1 &
STPID=$!

i=0
while [ ! -s "$WORK/replies" ] && kill -0 "$STPID" 2>/dev/null && [ "$i" -lt 1800 ]; do
  sleep 0.05
  i=$((i + 1))
done
kill "$STPID" 2>/dev/null || true
wait "$STPID" 2>/dev/null || true
STPID=

[ -s "$WORK/replies" ] || { echo "FAIL: no replies captured"; cat "$WORK/st.log"; exit 1; }

python3 - "$WORK/replies" "$WORK/st.log" "$VERSION" <<'PY'
import sys
version = sys.argv[3].encode()

lines = open(sys.argv[1]).read().splitlines()
got = {}
for line in lines:
    name, _, hexdata = line.partition(' ')
    got[name] = bytes.fromhex(hexdata)

errors = []


def expect(name, want):
    if name not in got:
        errors.append('%s: missing reply' % name)
    elif got[name] != want:
        errors.append('%s: expected %r, got %r' % (name, want, got[name]))


def expect_priv(name, m, pm):
    expect(name, b'\x1b[?%d;%d$y' % (m, pm))


def expect_ansi(name, m, pm):
    expect(name, b'\x1b[%d;%d$y' % (m, pm))


expect('da1', b'\x1b[?6;4c')
expect('da1_0', b'\x1b[?6;4c')
expect('decid', b'\x1b[?6;4c')
expect('da2', b'\x1b[>1;10;0c')
expect('da2_0', b'\x1b[>1;10;0c')
expect('da2_1', b'')
expect('dsr_after_bad', b'\x1b[5;5R')
expect('dsr_after_can', b'\x1b[1;11R')
expect('c1_csi_dsr', b'\x1b[3;4R')
expect('alive_after_bad', b'\x1b[?6;4c')
expect('xtversion', b'\x1bP>|st(' + version + b')\x1b\\')
expect('xtversion_0', b'\x1bP>|st(' + version + b')\x1b\\')
expect('xtversion_1', b'')
expect('xtwinops_11', b'\x1b[1t')
expect('xtwinops_13', b'\x1b[3;0;0t')
expect('xtwinops_15', b'\x1b[5;480;640t')
expect('xtwinops_18', b'\x1b[8;12;60t')
expect('xtwinops_19', b'\x1b[9;12;60t')
expect('xtwinops_20', b'\x1b]Lst\x1b\\')
expect('xtwinops_21', b'\x1b]lst\x1b\\')
expect('xtwinops_18_after_ignored', b'\x1b[8;12;60t')
expect('title_20_set', b'\x1b]LBattle Title\x1b\\')
expect('title_21_set', b'\x1b]lBattle Title\x1b\\')
expect('title_20_pushed', b'\x1b]LSecond Icon\x1b\\')
expect('title_21_pushed', b'\x1b]lSecond Window\x1b\\')
expect('title_20_pop', b'\x1b]LBattle Title\x1b\\')
expect('title_21_pop', b'\x1b]lBattle Title\x1b\\')
expect('title_20_iconpop', b'\x1b]LBattle Title\x1b\\')
expect('title_21_iconpop', b'\x1b]lBattle Title\x1b\\')
expect('title_20_winpop', b'\x1b]LBattle Title\x1b\\')
expect('title_21_winpop', b'\x1b]lBattle Title\x1b\\')
expect('title_20_ris', b'\x1b]Lst\x1b\\')
expect('title_21_ris', b'\x1b]lst\x1b\\')
expect('title_21_ris_pop', b'\x1b]lst\x1b\\')
expect('xtwinops_18_after_ris', b'\x1b[8;12;60t')
expect('xtgettcap_long', b'\x1bP0+r\x1b\\')
expect('title_after_oversize', b'\x1b]LBase\x1b\\')
expect('rep_huge', b'\x1b[0n')

import re


def parse_geom(name, code):
    m = re.match(rb'\x1b\[%d;(\d+);(\d+)t$' % code, got.get(name, b''))
    if not m:
        errors.append('%s: malformed geometry reply %r' % (name, got.get(name)))
        return None
    return int(m.group(1)), int(m.group(2))


cell = parse_geom('xtwinops_16', 6)
if cell:
    expect('xtwinops_14', b'\x1b[4;%d;%dt' % (12 * cell[0], 60 * cell[1]))

for m in (2026, 1007, 1016, 2031, 47, 1047, 1049):
    expect_priv('priv_default_%d' % m, m, 2)
expect_priv('priv_default_25', 25, 1)
expect_priv('priv_default_7', 7, 1)
for m in (9999, 1001, 1005, 1015, 1048):
    expect_priv('priv_default_%d' % m, m, 0)
for m, pm in ((4, 2), (2, 2), (12, 1), (20, 2), (999, 0)):
    expect_ansi('ansi_default_%d' % m, m, pm)

for m in (1, 5, 6, 7, 25, 9, 1000, 1002, 1003, 1004, 1006, 1007, 1016,
          1034, 47, 1047, 1049, 2004, 2026):
    expect_priv('priv_set_%d' % m, m, 1)
    expect_priv('priv_reset_%d' % m, m, 2)

expect_priv('priv_set_2031', 2031, 1)
expect_priv('priv_reset_2031', 2031, 2)

for m in (2, 4, 12, 20):
    expect_ansi('ansi_set_%d' % m, m, 1)
    expect_ansi('ansi_reset_%d' % m, m, 2)

sgr_set = (b'0;1;3;4:3;38;2;12;34;56;48;5;200;'
           b'58:2::10:20:30m')
expect('decqss_sgr_after_gt_m', b'\x1bP1$r0m\x1b\\')
expect_ansi('ansi_after_gt_h', 4, 2)
expect('decqss_sgr_default', b'\x1bP1$r0m\x1b\\')
expect('decqss_sgr_set', b'\x1bP1$r' + sgr_set + b'\x1b\\')
expect('decqss_sgr_roundtrip', b'\x1bP1$r' + sgr_set + b'\x1b\\')
expect('decqss_region', b'\x1bP1$r2;10r\x1b\\')
expect('decqss_region_default', b'\x1bP1$r1;12r\x1b\\')
expect('decqss_cursor_default', b'\x1bP1$r2 q\x1b\\')
expect('decqss_cursor_set', b'\x1bP1$r4 q\x1b\\')
expect('decqss_cursor_reset', b'\x1bP1$r2 q\x1b\\')
for name in ('decqss_unknown', 'decqss_empty', 'decqss_extra'):
    expect(name, b'\x1bP0$r\x1b\\')
expect('decqss_s', b'\x1bP1$r1;60s\x1b\\')
expect('decqss_t', b'\x1bP1$r12t\x1b\\')
expect('decqss_cpp', b'\x1bP1$r60$|\x1b\\')
expect('decqss_deca', b'\x1bP1$r0"q\x1b\\')


def hx(data):
    return data.hex().upper().encode()


def xt_ok(name, value):
    return b'\x1bP1+r' + hx(name.encode()) + b'=' + hx(value) + b'\x1b\\'


def xt_bool(name):
    return b'\x1bP1+r' + hx(name.encode()) + b'=\x1b\\'


def xt_fail(name):
    return b'\x1bP0+r' + hx(name.encode()) + b'\x1b\\'


expect('term_env', b'st-256color')
expect('colorterm_env', b'truecolor')
expect('xtgettcap_tn', xt_ok('TN', b'st-256color'))
expect('xtgettcap_name', xt_ok('name', b'st-256color'))
expect('xtgettcap_su', xt_bool('Su'))
expect('xtgettcap_smulx', xt_ok('Smulx', b'\x1b[4:%p1%dm'))
expect('xtgettcap_setulc', xt_ok('Setulc', b'\x1b[58:2::%p1%d:%p2%d:%p3%dm'))
expect('xtgettcap_kmous', xt_ok('kmous', b'\x1b[M'))
expect('xtgettcap_kbs', xt_ok('kbs', b'\x7f'))
expect('xtgettcap_smcup', xt_ok('smcup', b'\x1b[?1049h'))
expect('xtgettcap_rmcup', xt_ok('rmcup', b'\x1b[?1049l'))
expect('xtgettcap_smkx', xt_ok('smkx', b'\x1b[?1h\x1b='))
expect('xtgettcap_rmkx', xt_ok('rmkx', b'\x1b[?1l\x1b>'))
expect('xtgettcap_co', xt_ok('Co', b'256'))
expect('xtgettcap_colors', xt_ok('colors', b'256'))
expect('xtgettcap_rgb', xt_bool('RGB'))
expect('xtgettcap_tc', xt_bool('Tc'))
expect('xtgettcap_cols', xt_ok('cols', b'60'))
expect('xtgettcap_lines', xt_ok('lines', b'12'))
expect('xtgettcap_ms', xt_ok('Ms', b'\x1b]52;%p1%s;%p2%s\x07'))
expect('xtgettcap_se', xt_ok('Se', b'\x1b[2 q'))
expect('xtgettcap_ss', xt_ok('Ss', b'\x1b[%p1%d q'))
expect('xtgettcap_unknown', xt_fail('foo'))
expect('xtgettcap_multi', xt_ok('TN', b'st-256color') + xt_ok('Co', b'256') +
       xt_bool('RGB') + xt_fail('foo'))
for name in ('xtgettcap_odd', 'xtgettcap_badhex', 'xtgettcap_empty',
             'xtgettcap_trailing'):
    expect(name, b'\x1bP0+r\x1b\\')

if errors:
    print('FAIL:')
    for e in errors:
        print('  ' + e)
    sys.exit(1)
print('PASS: DECRQM, DA1/DA2, DECRQSS and XTGETTCAP replies are correct')
PY
