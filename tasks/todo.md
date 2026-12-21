# Tasks: Extended Terminal Protocols

Plan: `tasks/plan.md`

## Phase 1: Query protocols
- [x] Task 1: XTVERSION and XTWINOPS queries
  - [x] Extend tests/terminal-queries-check.sh with XTVERSION and XTWINOPS cases
  - [x] Implement XTVERSION reply and `>` guard for `q`
  - [x] Implement XTWINOPS 11/13/14/15/16/18/19/20/21 and title stack 22/23
  - [x] Cache titles on OSC 0/1/2/k/reset; honor RIS/RIS title reset
  - [x] Verify build, focused tests, and no stderr on ignored ops
- [x] Task 2: DECRQSS and XTGETTCAP table extensions
  - [x] Extend tests/terminal-queries-check.sh for new settings/capabilities
  - [x] Add DECRQSS s, t, `$|`, `"q` replies
  - [x] Add XTGETTCAP name/Su/Smulx/Setulc/kmous/kbs/smcup/rmcup/smkx/rmkx
  - [x] Verify build and exact framing

## Checkpoint: Queries
- [x] Build passes, query tests pass, worktree clean except intended changes

## Phase 2: OSC colors, shell/desktop state, pointer shapes
- [x] Task 3: OSC 10/11/12 colors
  - [x] Add tests/extended-osc-check.sh with color query/set/reset/pixel/theme checks
  - [x] Implement OSC 10/11/12 set/query/reset and background updates
  - [x] Verify color tests and existing color tests
- [x] Task 4: OSC 7/133/9;4 state parsers
  - [x] Extend extended-osc-check.sh with valid/invalid/silent/reset cases
  - [x] Implement bounded state, validation, and RIS reset
  - [x] Verify no stderr/output and terminal still works
- [x] Task 5: OSC 22 pointer shapes
  - [x] Extend extended-osc-check.sh with XFixes cursor image cases
  - [x] Implement name mapping, reset, hidden/visible updates, theme reload, RIS
  - [x] Verify cursor + theme tests

## Checkpoint: Complete
- [x] `make clean && make` clean
- [x] Full suite (13 existing + new) passes in one run
- [x] Tasks updated, diff reviewed, atomic commits, clean worktree
