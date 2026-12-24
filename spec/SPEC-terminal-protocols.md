# Spec: Terminal Protocol Completeness — V1

## Objective
Close the highest-impact protocol gaps between this st fork and complete modern terminals so full-screen TUI/CLI applications render atomically, hyperlinks work, mouse wheel/pixel reporting behave correctly, and capability probes get accurate answers instead of falling back.

Scope (approved by user, in delivery order):
1. Synchronized output (DEC private mode 2026).
2. OSC 8 hyperlinks (parse, retain per-cell link, open safely).
3. Mouse modes 1007 (alternate scroll) and 1016 (SGR-pixels).
4. Query protocols: DECRQSS, XTGETTCAP, DECRQM, DA2.

Success means each protocol above behaves as described in Success Criteria without regressing existing terminal input, shortcuts, rendering, theme handling, Vi mode, and tests.

## Assumptions
1. Mode 2026 defaults to reset (off). While set, drawing is deferred; on reset the pending frame draws immediately. If an application leaves 2026 set without resetting, pending content is still flushed after at most 200 ms so the display cannot freeze.
2. Mode 1007 defaults to reset (off), matching the DECRQM/xterm protocol default. When set, alternate-screen wheel events without modifiers translate to Up/Down keys only while no mouse tracking mode (9/1000/1002/1003) is active. Existing mouse shortcuts still apply when 1007 is reset, on the normal screen, or with modifiers held.
3. Mode 1016 defaults to reset (off). When set, mouse reports use SGR syntax with 1-based pixel coordinates inside the text area, even if 1006 was not separately set. 1006 and 1016 remain independently queryable and toggleable.
4. OSC 8 opening is intentionally limited to `http://` and `https://` URIs (case-insensitive) to avoid invoking arbitrary external URI handlers. URI opening is triggered by `Ctrl+LeftClick` on a linked cell when mouse tracking is not active, and by Vi mode `Enter` when the cursor cell has an OSC 8 link (preferred over regex URL scanning). Other OSC 8 URIs are ignored (no visible output). `id=` and other params are accepted and ignored; link hover/underline styling is deferred.
5. OSC 8 link storage is bounded: at most 1024 distinct URIs per terminal instance; repeat URIs reuse an entry, entries beyond the cap are ignored. The existing escape string buffer (512 bytes) limits a single OSC payload; OSC 8 parsing must not truncate a URI at an embedded `;`.
6. DECRQSS answers the settings this fork actually implements: SGR (`m`), scroll region (`r`), and cursor style (`SP q`). Unknown or malformed settings return invalid. SGR replies serialize the current attributes so re-applying the reply reproduces the same visible rendition.
7. XTGETTCAP answers from a static table matching this fork, not a system terminfo lookup. Required names: `TN` (configured `termname`), `Co`/`colors` (`256`), `RGB`/`Tc` (supported boolean), `cols`/`lines` (current grid size), `Ms`, `Se`, `Ss` (values from `st.info`/implementation). Boolean capabilities answer with an empty value; each requested capability gets one DCS response; malformed hex or an unknown name gets a `DCS 0 + r` response.
8. DA2 is answered with configurable `vtid2` defaulting to `CSI > 1 ; 10 ; 0 c`; DA1 (`CSI c`) keeps its existing VT102 response.
9. DECRQM reports the actual state of every implemented mode in this fork (including new 1007/1016/2026 and existing 2031); unknown modes reply `Pm = 0`; `47`/`1047`/`1049` report the single alternate-screen flag consistently; explicitly unsupported mouse modes (1001/1005/1015) are not advertised.
10. No new dependencies, no runtime config file, no changes to `HISTSIZE` or scrollback layout.

## Tech Stack
- C99 (`config.mk`, `Makefile`; X11/Xft/fontconfig/HarfBuzz already present)
- Shell test scripts using `Xvfb`, `xrdb`, `xdotool`, `xclip` (where needed), `python3`, and `python3-Xlib`

## Commands
- Build: `make clean && make`
- Full tests: for t in tests/*.sh; do "$t"; done
- Focused new tests:
  - `./tests/sync-output-check.sh`
  - `./tests/osc8-link-check.sh`
  - `./tests/mouse-modes-check.sh`
  - `./tests/terminal-queries-check.sh`
- Lint/typecheck: none configured

## Project Structure
- `st.c` — mode state handlers, DCS/OSC parsing, DECRQSS/XTGETTCAP/DECRQM responses, hyperlink table and URI resolver
- `st.h` — `Glyph`/`Term` fields and declarations needed by `st.c`/`x.c`
- `x.c` — run-loop draw deferral/flush for 2026, mouse 1007/1016 reporting, Ctrl+click hyperlink dispatch, DA2 parser prefix handling if needed
- `config.h` — `vtid2` (DA2 response) and any protocol defaults; existing `termname` remains source for XTGETTCAP `TN`
- `tests/` — four new focused shell test scripts
- `spec/SPEC-terminal-protocols.md` — this specification

## Code Style
Follow existing st C style: two-space indentation, K&R braces, static helpers near top of file, lowercase names, minimal comments explaining non-obvious protocol constraints.

```c
static void
tsetmode(int priv, int set, const int *args, int narg)
{
  ...
  case 1007: /* Alt scroll */
    MODBIT(term.mode, set, MODE_ALTSCROLL);
    break;
  ...
}
```

## Testing Strategy
Each new test follows the existing pattern: isolated `Xvfb`, `xrdb`, temporary `st`, helper `python3` child, `BIN=${BIN:-$ROOT/st}`, skip when required tools are missing, cleanup trap. Tests must be deterministic and not rely on timing-sensitive screenshots where protocol capture suffices; the 2026 rendering test uses a synchronization file plus Xlib pixel checks and a bounded timeout case.

1. `sync-output-check.sh`: helper draws a known background, enables 2026 (`CSI ? 2026 h`), writes a different full-screen color, waits on a marker file, then resets (`CSI ? 2026 l`). Assert DECRQM reports set/reset, the second frame is not visible before reset, appears after reset, and a 2026 session that never resets still becomes visible within the timeout bound.
2. `osc8-link-check.sh`: helper prints OSC 8 links with params and a URI containing `;`, terminates with BEL and ST, closes with empty URI, prints linked text and unlinked text. With a fake `xdg-open` in `PATH`, assert Ctrl+click on linked text opens exactly the URI, clicking after close/outside link does not, Vi mode `Enter` opens the link under the cursor, and non-http(s) URIs are not opened.
3. `mouse-modes-check.sh`: helper enters alternate screen, toggles 1007/1016, captures PTY input. Assert 1007 wheel up/down sends `ESC[A`/`ESC[B` (and `ESC OA`/`ESC OB` under DECCKM), only in alt screen without mouse tracking, and reset restores prior shortcut behavior; 1016 reports SGR with pixel coordinates and modifiers, works with/without 1006, and DECRQM reflects each mode independently.
4. `terminal-queries-check.sh`: helper sends DECRQSS for SGR/DECSTBM/DECSCUSR and unknown setting, XTGETTCAP for required known/boolean/multi/unknown/malformed names, DECRQM for private/ANSI/new/unknown modes, and DA2/DA1; assert exact replies and ST framing. SGR query verifies a set-and-reapply round trip.

## Boundaries
- Always: run `make clean && make` and all test scripts before commit; keep existing modes/shortcuts/tests working; clean up Xvfb/st process in tests; preserve established `treset`/resize/alt-screen semantics; free or bound any new resource.
- Ask first: changing defaults assumed above (especially 1007 default, OSC 8 allowed schemes/click modifier, DA2 identity), adding dependencies, adding runtime configuration, expanding scope to protocols listed as deferred.
- Never: commit build artifacts, break existing tests to pass new ones, open non-http(s) OSC 8 URIs, advertise unsupported modes/capabilities, modify unrelated files or scrollback size.

## Success Criteria
- Mode 2026: setting defers drawing without blocking input; reset flushes immediately; stuck-set mode flushes within 200 ms; DECRQM reports `?2026;1$y` set and `?2026;2$y` reset.
- OSC 8: open/close/params/embedded-semicolon/BEL/ST forms are parsed without visible garbage; linked cells retain URI through wrapping, scrollback copy, clearing, and Vi mode navigation; clear cell resets link; Ctrl+click opens safe URI via `xdg-open`; Vi `Enter` prefers the cell link; table stays bounded at 1024 URIs; only http/https opens.
- Mouse 1007: when set, alt-screen unmodified wheel sends cursor Up/Down honoring DECCKM, unless mouse tracking active; reset preserves existing wheel behavior; DECRQM reports `?1007;1$y`/`?1007;2$y`.
- Mouse 1016: when set, reports are `CSI < Cb ; Px ; Py M/m` with 1-based pixel coordinates inside the text area and correct modifiers/release; works independent of 1006; DECRQM reports `?1016;1$y`/`?1016;2$y`.
- DECRQSS: `DCS $ q m ST`, `DCS $ q r ST`, `DCS $ q SP q ST` return `DCS 1 $ r` with current SGR/scroll-region/cursor-style values; unknown returns `DCS 0 $ r ST`.
- XTGETTCAP: required capabilities return per-name `DCS 1 + r <hexname>=<hexvalue> ST` with 256/RGB/TN/cols/lines/values correct, booleans use empty value, unknown names return `DCS 0 + r <hexname> ST`, malformed input returns `DCS 0 + r ST` without crashing.
- DECRQM: both `CSI Ps $ p` and `CSI ? Ps $ p` reply `CSI [?] Ps ; Pm $ y` with Pm 1/2 matching actual state for implemented ANSI and private modes, 0 for unknown/unsupported, including 2031/2026/1007/1016.
- DA2: `CSI > c` and `CSI > 0 c` reply `CSI > 1 ; 10 ; 0 c`; DA1 still replies `CSI ? 6 ; 4 c`.
- Existing test scripts continue to pass, and all four new test scripts pass.

## Out of Scope (Deferred)
- OSC 8 hover underline/cursor changes, URI tooltips, `id=` grouping behavior beyond ignoring params, and safe opening of schemes other than http/https.
- Kitty keyboard protocol, xterm modifyOtherKeys, mode 1005/1015/1001 mouse protocols, mode 2027 grapheme clustering, BiDi/shaping improvements.
- Terminal graphics (sixel, kitty graphics, iTerm2 images), OSC 7/9/12/22/52-read/133/777/1337, XTVERSION, XTWINOPS, DECSCL/DECSCA/DECSLRM status reporting, resize reflow, configurable scrollback.
- Runtime/config.h knob for default alternate-scroll behavior beyond the protocol mode; this may be added later if 1007-off default is undesirable.

## Open Questions
None blocking; assumptions 1–9 above are the points to confirm or adjust at spec approval (notably: 1007 default off, Ctrl+click + http/https-only OSC 8, and DA2 identity `>1;10;0c`).
