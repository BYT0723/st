# Spec Delta: Extended Terminal Protocols — V2

Status: implemented

Source spec: `spec/SPEC-terminal-protocols.md`

## Objective

Fill the next tier of terminal ecosystem protocols deferred by V1:

1. Version and window queries: `XTVERSION`, common read-only `XTWINOPS`.
2. Broader `DECRQSS` and static `XTGETTCAP` tables.
3. Shell/desktop OSC integrations: `OSC 12` runtime cursor color; `OSC 7`, `OSC 133`,
   `OSC 9;4` and `OSC 22` are accepted as silent no-ops.
4. Runtime color setting/reset: `OSC 10/11` set plus `110/111/112` resets.

The goal is protocol compatibility for interactive CLI/TUI applications while keeping st's
minimal architecture and avoiding speculative UI features.

## Current Behavior

- `CSI > q` (`XTVERSION`) and all `CSI ... t` (`XTWINOPS`) are ignored/unknown.
- `DECRQSS` supports only SGR (`m`), scroll region (`r`) and cursor style (`SP q`).
- `XTGETTCAP` serves a small static table (`TN`, `Co`/`colors`, `RGB`/`Tc`, `cols`,
  `lines`, `Ms` when writes are enabled, `Se`, `Ss`).
- `OSC 10/11` are query-only (`?`). `OSC 12` is unsupported. `OSC 7`, `OSC 133`,
  `OSC 9;4`, `OSC 22` are unsupported and fall through to the unknown-OSC stderr path.
- Cursor color uses the configured `defaultcs` palette entry but cannot be changed at
  runtime. Mouse pointer shape uses the configured `mouseshape`; window/icon titles are
  not cached for later reporting.

## New Behavior

### 1. XTVERSION

- Requests: `CSI > q` and `CSI > 0 q` (wildcard/default parameter `0`).
- Reply: DCS `>|st(0.8.4) ST` (`\033P>|st(<VERSION>)\033\\`), using the build
  `VERSION` value.
- Non-zero parameters to `CSI > Ps q` are ignored (no reply).
- Unknown `>`-prefixed CSI sequences remain no-ops (V1 fix preserved).

### 2. XTWINOPS (read-only subset)

Implement query operations only. Reply formats match xterm (height/width order):

| Request | Reply |
| --- | --- |
| `CSI 11 t` | `CSI 1 t` (st does not track iconified state; reports normal state) |
| `CSI 13 t` | `CSI 3 ; x ; y t` (window origin translated to root) |
| `CSI 14 t` | `CSI 4 ; height ; width t` (text area pixels = `win.th`, `win.tw`) |
| `CSI 15 t` | `CSI 5 ; height ; width t` (X display screen pixels) |
| `CSI 16 t` | `CSI 6 ; height ; width t` (cell pixels = `win.ch`, `win.cw`) |
| `CSI 18 t` | `CSI 8 ; rows ; cols t` (text area = `term.row`, `term.col`) |
| `CSI 19 t` | `CSI 9 ; rows ; cols t` (same grid dimensions) |
| `CSI 20 t` | `OSC L <icon label> ST` (`\033]L...\033\\`) |
| `CSI 21 t` | `OSC l <window title> ST` (`\033]l...\033\\`) |
| `CSI 22 [; 0\|1\|2] t` | Push icon+window / icon / window title onto title stack |
| `CSI 23 [; 0\|1\|2] t` | Pop icon+window / icon / window title from title stack |

- Title stack depth is 10 each for icon and window titles. Push on a full stack is
  ignored; pop on an empty stack is a no-op. Pushing/popping updates both the cached
  titles and the actual X11 window/icon names (via `xsettitle`/`xseticontitle`).
- Current titles are cached and updated by `OSC 0/1/2` (and old `OSC k` window title).
  Initial/default title reports the configured default title (st uses `"st"` unless
  started with `-T`). `RIS`/`resettitle` resets cached titles to the default and clears
  title stacks.
- Parameter selects: `0` (or omitted) = both icon and window; `1` = icon only; `2` =
  window only. Other parameters are ignored. Optional xterm third stack-index parameter
  is not implemented.
- All mutating window operations (`1-10`, `22/23` are stack operations only,
  `>= 24` DECSLPP resize) and unknown `CSI ... t` forms are silently ignored: no reply
  and no stderr unknown-sequence warning.

### 3. DECRQSS extensions

Existing `m` (SGR), `r` (DECSTBM), and `SP q` (DECSCUSR) remain unchanged. Add truthful
read-only settings reflecting st state:

| Setting | Reply payload | Meaning |
| --- | --- | --- |
| `s` | `1;<cols>s` | DECSLRM margins: full width (no left/right margins supported) |
| `t` | `<rows>t` | DECSLPP lines per page = current rows |
| `$|` | `<cols>$|` | DECSCPP columns per page = current columns |
| `"q` | `0"q` | DECSCA protected attribute: always unprotected (0) |

- Valid reply wrapper remains `DCS 1 $ r <payload> ST`; unknown or malformed settings
  still return `DCS 0 $ r ST`.
- Settings requiring unimplemented state (`"p` DECSCL, `$~` DECSSDT, `$}` DECSASD, and
  VT5xx extensions) remain invalid.

### 4. XTGETTCAP extended static table

Extend the static table (no system terminfo lookup) with values matching this fork:

| Name(s) | Value |
| --- | --- |
| `TN`, `name` | `termname` (`"st-256color"`) |
| `Co`, `colors` | `"256"` |
| `RGB`, `Tc` | boolean (empty value) |
| `Su` | boolean (empty value; underline color supported) |
| `cols` | current `term.col` (decimal) |
| `lines` | current `term.row` (decimal) |
| `Smulx` | `\033[4:%p1%dm` |
| `Setulc` | `\033[58:2::%p1%d:%p2%d:%p3%dm` |
| `Ms` | `\033]52;%p1%s;%p2%s\007` (only when writes are enabled) |
| `Se` | `\033[2 q` |
| `Ss` | `\033[%p1%d q` |
| `kmous` | `\033[M` |
| `kbs` | `\177` |
| `smcup`, `rmcup` | `\033[?1049h`, `\033[?1049l` |
| `smkx`, `rmkx` | `\033[?1h\033=`, `\033[?1l\033>` |

- Existing per-name response behavior is preserved: one DCS reply per requested name;
  known names reply `DCS 1 + r <hexname>=<hexvalue> ST` (uppercase hex, empty value for
  booleans); unknown valid name replies `DCS 0 + r <hexname> ST`; malformed hex or list
  framing replies `DCS 0 + r ST`. `Ms` succeeds only when `osc52` allows writes
  (`OSC52_ONLY_COPY` or `OSC52_COPY_PASTE`).

### 5. OSC 7 — current working directory

- `OSC 7` payloads are accepted and ignored silently: no cwd state is stored, no
  filesystem access is performed, and no stderr or terminal text is produced.
- Valid, invalid, truncated, or malformed payloads all behave the same way.

### 6. OSC 133 — semantic prompt markers

- `OSC 133` semantic prompt payloads are accepted and ignored silently: no marker or
  exit status is stored, and no prompt navigation UI is added.
- Unknown markers and malformed payloads are ignored silently.

### 7. OSC 9;4 — progress reporting

- `OSC 9;4` progress payloads are accepted and ignored silently: no progress state or
  percent is stored, and no progress UI is added.
- Unknown states and malformed payloads are ignored silently (no stderr, no terminal
  text output).

### 8. OSC 10/11 setting and 110/111 resets

- `OSC 10 ; color-spec ST/BEL` sets the default foreground palette entry
  (`defaultfg`) via the existing X color parser (`xsetcolorname`); `OSC 11 ; spec` sets
  default background (`defaultbg`).
- `OSC 10 ; ?` / `OSC 11 ; ?` queries keep existing reply format
  (`\033]10;rgb:rrrr/gggg/bbbb\a`, same for 11).
- `OSC 110` resets default foreground to the configured/theme default;
  `OSC 111` resets default background. Reset restores the theme when xrdb theme colors
  are active (same `getcolorname` fallback as palette reset).
- Successful foreground/background changes trigger a full redraw. Background changes
  also update the X11 window background/border and GC foreground pixels. Invalid color
  specs leave current colors unchanged.
- Color overrides are runtime-only: an xrdb/theme reload reapplies theme colors, matching
  existing palette behavior.

### 9. OSC 12 cursor color and 112 reset

- `OSC 12 ; color-spec ST/BEL` sets the cursor color entry (`defaultcs`) and redraws.
- `OSC 12 ; ?` replies `\033]12;rgb:rrrr/gggg/bbbb\a` with current cursor color.
- `OSC 112` resets cursor color to the configured/theme default; reset on theme reload
  follows existing `getcolorname` behavior.
- Invalid spec leaves cursor color unchanged.

### 10. OSC 22 mouse pointer shape

- `OSC 22` pointer-shape payloads are accepted and ignored silently: no pointer
  mapping or runtime cursor change is performed, and no stderr is produced.
- The configured `mouseshape` remains the only pointer-shape source, including across
  `RIS` and cursor-theme reloads.

## Success Criteria

- `make clean && make` builds cleanly with no new warnings or dependencies.
- `tests/terminal-queries-check.sh` extended and passing:
  - XTVERSION exact `DCS >|st(0.8.4) ST` reply for `>q` and `>0q`, no reply for `>1q`.
  - XTWINOPS exact replies for 11, 13, 14, 15, 16, 18, 19 verified against Xvfb/window
    geometry and `-g 60x12`; title queries 20/21 and stack push/pop 22/23 with OSC 0/1/2
    updates; mutating/unknown t forms produce no reply and no stderr warning.
  - DECRQSS new settings `s`, `t`, `$|`, `"q` exact replies; existing m/r/SP q and
    invalid/roundtrip behavior unchanged.
  - XTGETTCAP all newly added names including boolean empty values, decimal dynamic
    `cols`/`lines`, multi-name responses, `name` alias, unknown/malformed failures.
- `tests/extended-osc-check.sh` (isolated display, default `:86`) passing:
  - OSC 10/11/12 setting, querying (`?` exact RGB reply), 110/111/112 reset; rendered
    background pixel change for OSC 11 (and xrdb theme reload restores theme color);
    invalid color spec does not change query reply; existing palette/color tests
    unaffected.
  - OSC 7, OSC 133 (A/B/C/D params/exit), OSC 9;4 (states 0-4, clamp, malformed), and
    OSC 22 (valid/invalid names) accepted as silent no-ops with no visible output, no
    unknown-OSC stderr, and subsequent terminal rendering/input continues working.
    No XFixes or pointer-image assertions are required.
- Full suite: `tests/*.sh` all PASS.

## OSC 52 Clipboard (Follow-up)

- `enum osc52_mode` in `st.h` has `OSC52_DISABLED`, `OSC52_ONLY_COPY`,
  `OSC52_ONLY_PASTE`, and `OSC52_COPY_PASTE`; `config.h` defaults to
  `OSC52_ONLY_COPY`.
- Only focused windows (`MODE_FOCUSED`) handle OSC 52. Selector `c` or empty
  (sent by tmux) targets CLIPBOARD; `p` and `s` target PRIMARY; unknown selectors
  are ignored.
- `ONLY_COPY` and `COPY_PASTE` allow clipboard writes; `ONLY_PASTE` and
  `COPY_PASTE` allow `?` reads. Other operations are ignored without decoding
  or replying.
- Writes update only the requested selection (no PRIMARY/CLIPBOARD mirroring).
  Reads are bounded to 16 MiB including INCR transfers and reply with
  `ESC ] 52 ; <selector> ; <base64> BEL`; refused or oversized reads reply empty.
  Reads time out after 2 seconds without selection progress, reply empty, and
  ignore late selection replies; read progress refreshes the timeout.
  Writes are limited by the 16 MiB `STR_BUF_MAX` parser buffer (about 12 MiB of
  decoded data); oversized OSC strings are dropped and reported on stderr.
- Focus loss drops writes and queries. Existing Vi/mouse copy paths are unchanged.
- `make install` and XTGETTCAP advertise `Ms` only when `osc52` allows writes;
  for other modes `make install` omits `Ms` while keeping `Sxl`.
- `tests/osc52-check.sh` covers all four modes, default mode, focus gating,
  selection targeting, reads, 5 MiB transfers, oversized sequence diagnostics,
  read timeouts with late replies, conditional `Ms`, and install terminfo;
  `tests/*.sh` all PASS.

## Boundaries

- Always: validate length-bounded input; update only `st.c`/`st.h`/`x.c`/`win.h`/
  `config.h`/tests/spec/tasks as needed; keep default behavior unchanged unless
  requested; add focused regression tests before implementation.
- Ask first: adding dependencies, changing existing OSC/DCS response formats, adding
  UI (prompt navigation, progress bar, cwd display).
- Never: system terminfo filesystem lookups, arbitrary URI/file opening, unbounded
  title/pointer/stack allocations, modifying unrelated vi/selection/key handling.

## Out of Scope (Deferred)

- Kitty keyboard protocol and `modifyOtherKeys`.
- Terminal graphics (sixel, kitty graphics, iTerm2 inline images).
- OSC 9 notifications (non-progress), OSC 777, OSC 1337.
- Resize reflow, configurable scrollback, grapheme/BiDi/color emoji rendering.
- XTWINOPS mutating operations (resize/move/iconify/maximize) and optional third
  parameter for indexed title stack access.
- Persisting OSC 10/11/12/palette overrides in xrdb or across theme reloads.
- Prompt navigation UI for OSC 133, progress UI for OSC 9;4, cwd UI for OSC 7.
- Runtime pointer-shape mapping via OSC 22 (configured `mouseshape` only).

## Open Questions

None blocking. Assumptions requiring approval:

1. `OSC 7`, `OSC 133`, `OSC 9;4`, and `OSC 22` are silently accepted as no-ops
   (no stored state, no pointer mapping, no stderr) since st has no corresponding UI
   and they are not a common baseline across mature terminals.
2. Configured `mouseshape` remains the only pointer-shape source; no runtime X11
   cursor mapping is maintained.
3. `DECRQSS` additions report fixed truthful st state (`s` full-width margins, `t` rows,
   `$|` columns, `"q` unprotected); settings for unimplemented modes remain invalid.
4. `XTWINOPS 15` reports the X display screen dimensions in pixels; `14/16/18/19/20/21`
   report st text-area/grid/title state.
