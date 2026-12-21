# Implementation Plan: Extended Terminal Protocols

Source spec: `spec/SPEC-extended-protocols.md`

## Overview
Add the next tier of terminal compatibility: XTVERSION, common XTWINOPS
read-only queries with title stacks, truthful DECRQSS/XTGETTCAP table
extensions, OSC 10/11/12 color setting and reset, state-only OSC 7/133/9;4
shell/desktop reporting, and OSC 22 mouse pointer shapes.

## Architecture Decisions
- Keep protocol parsing in `st.c` using the existing OSC/DCS/CSI paths. New
  OSC handlers are added beside the existing OSC cases before the unknown
  string fallback.
- XTVERSION uses the existing DCS raw-string path (`dcsstring`) and a reply
  constructed from `VERSION`; XTWINOPS uses the existing `csihandle` switch
  with `case 't'`, keeping all mutating ops silently ignored.
- Window-size/title data needed by XTWINOPS comes from existing `win` and
  `Term` state plus small bounded title caches in `st.c`. Terminal-title X
  properties continue to be updated through `xsettitle`/`xseticontitle`.
- XTGETTCAP/DECRQSS remain static, honest tables in `st.c`; they do not read
  system terminfo. No new dependencies.
- OSC color setting calls the existing `xsetcolorname`; background changes
  also update X window background/border and GC foreground in `x.c`.
- OSC 22 maps documented X11 cursorfont names to `XC_*` constants in `x.c`;
  reset restores configured `mouseshape`. Cursor theme reload uses the active
  shape and only replaces `xw.vpointer`.
- OSC 7/133/9;4 and their bounded state live in `Term`/static `st.c` state,
  reset on RIS, with no UI. Invalid input is ignored silently.

## Task List

### Phase 1: Query protocols
- [x] Task 1: Add XTVERSION and common XTWINOPS queries
  - Acceptance: `CSI > q` and `CSI > 0 q` answer `DCS >|st(<VERSION>) ST`, nonzero ignored; XTWINOPS 11/13/14/15/16/18/19/20/21 report exact values; 22/23 push/pop icon/window titles on bounded depth-10 stacks, update X titles, honor OSC 0/1/2/k and reset on RIS; mutating/unknown `t` ops ignored with no stderr; unknown `>`-prefixed CSI still ignored.
  - Verify: extend `tests/terminal-queries-check.sh` with exact replies and geometry asserts; run it plus `color-scheme-notify-check.sh`, `dsr-status-check.sh`; `make`.
  - Files: `st.c`, `st.h`, `x.c`, `win.h`, `tests/terminal-queries-check.sh`.
- [x] Task 2: Extend DECRQSS and XTGETTCAP tables
  - Acceptance: DECRQSS answers `s` -> `1;<cols>s`, `t` -> `<rows>t`, `$|` -> `<cols>$|`, `"q` -> `0"q` plus existing `m`/`r`/` q`; unknown/unimplemented invalid. XTGETTCAP adds `name`, `Su`, `Smulx`, `Setulc`, `kmous`, `kbs`, `smcup`, `rmcup`, `smkx`, `rmkx` with exact static values; per-name framing, uppercase hex, booleans, malformed/unknown behavior unchanged.
  - Verify: extend `tests/terminal-queries-check.sh` for every new setting/capability and exact bytes; `make`.
  - Files: `st.c`, `tests/terminal-queries-check.sh`.

### Checkpoint: Queries
- [x] Build passes, query tests pass, `git status --short` only expected files.

### Phase 2: OSC colors, shell/desktop state, pointer shapes
- [x] Task 3: Add OSC 10/11/12 setting, queries, and resets
  - Acceptance: OSC 10/11 set default fg/bg via `xsetcolorname`, update background/border/GC and redraw; 110/111 reset to theme/configured default; OSC 12 sets cursor color, `OSC 12;?` reports current cursor color, 112 resets; invalid specs leave colors unchanged; existing OSC 10/11 `?` replies stay exact; theme reload restores theme colors.
  - Verify: add `tests/extended-osc-check.sh` (default display `:86`) covering RGB queries, pixel background change, reset, invalid spec, and xrdb reload restore; run `osc-color-query-check.sh`.
  - Files: `st.c`, `x.c`, `win.h`, `tests/extended-osc-check.sh`.
- [x] Task 4: Accept OSC 7, OSC 133, and OSC 9;4 state reports
  - Acceptance: OSC 7 validates `file://host/path` and stores bounded cwd; OSC 133 accepts A/B/C/D with optional k=v params and D exit status; OSC 9;4 handles states 0/1/2/3/4 with percent rules/clamping; valid input produces no stderr/text output, malformed input safely ignored, RIS resets stored state.
  - Verify: extend `tests/extended-osc-check.sh` to send valid/invalid sequences and assert silent handling plus terminal still renders input; `make`.
  - Files: `st.c`, `tests/extended-osc-check.sh`.
- [x] Task 5: Add OSC 22 mouse pointer shapes
  - Acceptance: documented X11 cursor names select matching `XC_*` cursors (aliases as listed in spec); empty/`default` resets configured `mouseshape`; unknown names ignored; visible pointer changes immediately, hidden pointer updates when shown; cursor theme reload preserves active shape; RIS resets to default and frees replaced cursors.
  - Verify: extend `tests/extended-osc-check.sh` with XFixes cursor image checks for change, reset, hidden/visible, RIS; run `reload`/theme tests.
  - Files: `st.c`, `x.c`, `win.h`, `tests/extended-osc-check.sh`.

### Checkpoint: Complete
- [x] `make clean && make` succeeds cleanly.
- [x] All 13 existing tests plus extended query/OSC test pass in one full run.
- [x] Task checklist updated, diff reviewed for scope, atomic commits on feature branch, worktree clean.

## Risks and Mitigations
| Risk | Impact | Mitigation |
|------|--------|------------|
| Title caches drift from X properties | Wrong XTWINOPS 20/21/title stack state | Update caches in every title setter (OSC 0/1/2/k, reset, push/pop) and test round trips |
| Color override breaks theme reload/background | Wrong pixels or stale border | Update bg/border/GC on set and reset; verify xrdb reload restores theme |
| Cursor use-after-free or hidden pointer overwritten | X errors/crash or pointer keeps old shape | Free only replaced cursor, respect `xw.pointerisvisible`, test via XFixes and hide/show |
| OSC parser state corruption from new params | Existing OSC 8/10/11/52/133 unknown behavior regressions | Parse from existing args with bounds checks; run all existing tests |
| XTWINOPS geometry mismatch | Apps mis-size layout | Use existing `win.*`/`display` dimensions and assert exact bytes under `-g 60x12` |

## Open Questions
- None blocking; spec assumptions approved (state-only OSC 7/133/9;4, fixed cursor name table, fixed DECRQSS settings).
