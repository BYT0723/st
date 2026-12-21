# Tasks: Terminal Protocol Completeness

Plan: `tasks/plan.md`
Spec: `spec/SPEC-terminal-protocols.md`

## Phase 1: Synchronized output
- [x] Task 1: Mode 2026
  - Acceptance: 2026 defers drawing without blocking input, resets immediately, flushes within 200 ms if left set, reported by DECRQM.
  - Verify: `make clean && make`, `./tests/sync-output-check.sh`, existing tests.
  - Files: `st.c`, `st.h`, `x.c`, `tests/sync-output-check.sh`.

## Phase 2: OSC 8
- [x] Task 2: OSC 8 hyperlinks
  - Acceptance: parse/open/close/params/semicolon/BEL/ST; bounded links; survive wrap/history/clear; Ctrl+LeftClick and Vi Enter open only http/https.
  - Verify: build, `./tests/osc8-link-check.sh`, `./tests/vi-mode-check.sh`, existing tests.
  - Files: `st.h`, `st.c`, `x.c`, `tests/osc8-link-check.sh`.

## Phase 3: Mouse modes
- [x] Task 3: Modes 1007 and 1016
  - Acceptance: 1007 alt-screen wheel sends DECCKM-aware Up/Down only without active tracking; 1016 SGR pixel reports independent of 1006; DECRQM reports both.
  - Verify: build, `./tests/mouse-modes-check.sh`, existing tests.
  - Files: `st.c`, `x.c`, `tests/mouse-modes-check.sh`.

## Phase 4: Queries
- [x] Task 4: DECRQM and DA2
  - Acceptance: ANSI/private DECRQM accurate including 0 unknown; DA2 `CSI > c`/`> 0 c` returns `vtid2`; DA1 unchanged.
  - Verify: build, focused cases in `./tests/terminal-queries-check.sh`.
  - Files: `st.c`, `st.h`, `config.h`, `tests/terminal-queries-check.sh`.
- [x] Task 5: DECRQSS and XTGETTCAP
  - Acceptance: DECRQSS answers SGR/scroll region/cursor style, invalid otherwise; XTGETTCAP static table replies per name with hex values, empty booleans, failures correct.
  - Verify: build, `./tests/terminal-queries-check.sh`, existing tests.
  - Files: `st.c`, `tests/terminal-queries-check.sh`.

## Checkpoint: Complete
- [x] Full build and all test scripts pass.
- [x] Tasks updated, diff reviewed, atomic local commits, clean worktree.
