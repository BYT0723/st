# Implementation Plan: Terminal Protocol Completeness

Source spec: `spec/SPEC-terminal-protocols.md`

## Overview
Add synchronized output (mode 2026), OSC 8 hyperlinks, alternate scroll (1007) and SGR-pixels mouse reporting (1016), and the query protocols DECRQSS, XTGETTCAP, DECRQM, and DA2 to st without regressing existing terminal behavior.

## Architecture Decisions
- Mode flags live in the existing `term.mode` bitfield; `tsetmode` toggles them and `DECRQM` reports them. Mode 2026 gating stays in the `run()` drawing path in `x.c`, with a bounded flush deadline so a missed reset cannot freeze output.
- OSC 8 keeps active-link state in `Term`; each `Glyph` references a bounded intern table (1024 URIs) by small integer id. Raw OSC payloads are parsed before destructive `strparse()`, preserving embedded semicolons.
- Mouse mode behavior extends `mousereport()` (1016 SGR-pixel coords) and the wheel event paths (1007 alt-screen cursor keys honoring DECCKM), leaving existing mouse shortcuts and selection untouched unless the new modes are active.
- DCS handlers for DECRQSS and XTGETTCAP parse the raw string buffer in `strhandle()`; existing CSI handling gains generalized DECRQM and a `>` private prefix path for DA2. Shared URI-open helper extracted from `viopenurl()`.
- Defaults match spec: 2026/1007/1016 off, `vtid2 = "\033[>1;10;0c"`, OSC 8 opens only http/https via Ctrl+LeftClick or Vi Enter.

## Task List

### Phase 1: Synchronized output
- [x] Task 1: Implement mode 2026
  - Acceptance: DECSET 2026 defers drawing without blocking input; DECRST flushes immediately; a missed reset still flushes within 200 ms; DECRQM reports state; default reset.
  - Verify: build, `./tests/sync-output-check.sh`, existing tests.
  - Files: `st.c`, `st.h`, `x.c`, `tests/sync-output-check.sh`.

### Phase 2: OSC 8 hyperlinks
- [x] Task 2: Parse/store OSC 8 links and open them
  - Acceptance: open/close/params/embedded-semicolon/BEL/ST parsed; bounded 1024-URI intern table; links survive wrap/history/clear semantics; Ctrl+LeftClick and Vi Enter open only http/https via `xdg-open`; other URIs ignored.
  - Verify: build, `./tests/osc8-link-check.sh`, `./tests/vi-mode-check.sh`, existing tests.
  - Files: `st.h`, `st.c`, `x.c`, `tests/osc8-link-check.sh`.

### Phase 3: Mouse modes
- [x] Task 3: Add modes 1007 and 1016
  - Acceptance: 1007 alt-screen unmodified wheel sends DECCKM-aware Up/Down only without active mouse tracking; 1016 sends SGR reports with 1-based text-area pixel coordinates independent of 1006; DECRQM reports both; defaults off.
  - Verify: build, `./tests/mouse-modes-check.sh`, existing tests.
  - Files: `st.c`, `x.c`, `tests/mouse-modes-check.sh`.

### Phase 4: Query protocols
- [x] Task 4: Generalize DECRQM and add DA2
  - Acceptance: ANSI/private DECRQM replies `CSI [?] Ps ; Pm $ y` with accurate states and 0 for unsupported; DA2 answers `CSI > c`/`CSI > 0 c` with `vtid2`; DA1 unchanged.
  - Verify: build, focused cases in `./tests/terminal-queries-check.sh`.
  - Files: `st.c`, `st.h`, `config.h`, `tests/terminal-queries-check.sh`.
- [x] Task 5: Add DECRQSS and XTGETTCAP
  - Acceptance: DECRQSS answers SGR/scroll-region/cursor-style and returns invalid for unknown; XTGETTCAP answers static capabilities per name with hex encoding, empty boolean values, invalid/unknown failures.
  - Verify: build, `./tests/terminal-queries-check.sh`, existing tests.
  - Files: `st.c`, `tests/terminal-queries-check.sh`.

### Checkpoint: Complete
- [x] `make clean && make` succeeds; all existing and new test scripts pass.
- [x] Update `tasks/plan.md`/`tasks/todo.md`, review diff for out-of-scope changes, commit atomically, leave worktree clean.

## Risks and Mitigations
| Risk | Impact | Mitigation |
|------|--------|------------|
| Draw gating deadlocks output | Frozen display on missed 2026 reset | Arm bounded 200 ms deadline and test no-reset path |
| Glyph layout growth / link failures | Rendering regression or broken links across scroll | Keep id width small, reset cleared cells, test wrap/history/clear |
| Mouse changes break shortcuts/selection | Existing TUI/input behavior regressions | Gate on modes and active tracking state, run existing tests |
| Query reply framing errors | Apps still misdetect capabilities | Byte-exact assertions including ST framing and SGR round trip |
| Protocol changes touching shared parser | ESC/string regressions | Parse raw buffers without changing existing OSC paths; run full suite |

## Open Questions
- None blocking; spec assumptions approved (1007 default off, OSC 8 http/https + Ctrl+click, DA2 `>1;10;0c`).
