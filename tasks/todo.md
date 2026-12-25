# Task Todo: Resize Reflow (V7)

## Phase 1: Failing Acceptance Test

- [x] Task 1: Add `tests/reflow-check.sh`
  - Acceptance: Xvfb + python3-Xlib script exercises width/height reflow, attributes, wide chars, scrollback/Vi, cursor/wrap, alt screen, sixel clearing, and extreme resizes; fails against old clipping behavior.
  - Verify: `sh tests/reflow-check.sh` (expected RED before implementation).
  - Files: `tests/reflow-check.sh`.

## Phase 2: Core Reflow

- [x] Task 2: Width reflow of primary screen + scrollback
  - Acceptance: Logical lines wrap/unwrap to new width; full Glyph attributes/links preserved; hard breaks retained; wide lead/dummy pairs kept intact with reclaimable edge padding; history capped at HISTSIZE.
  - Verify: focused reflow tests pass; `make`.
  - Files: `st.c`.

- [x] Task 3: Cursor, pending wrap, scrollback view, Vi
  - Acceptance: Cursor maps to same logical cell row/col; `CURSOR_WRAPNEXT` retriggers at new edge; `term.scr` stays anchored/clamped; Vi selection cleared, matches invalidated/working and coords clamped.
  - Verify: cursor/Vi sections pass; `make`.
  - Files: `st.c`, `tests/reflow-check.sh`.

### Checkpoint: Width Reflow

- [x] Width reflow test sections pass.
- [x] Build succeeds and existing tests still pass.

## Phase 3: Height, Alt Screen, Safety

- [x] Task 4: Height semantics
  - Acceptance: Grow reveals newest scrollback at top with cursor relative to bottom; shrink keeps top if cursor fits else pushes top rows to history; width+height works together.
  - Verify: height test sections pass; `make`.
  - Files: `st.c`.

- [x] Task 5: Alt screen, saved cursors, sixel clearing, extreme sizes
  - Acceptance: Alt screen clips/pads without reflow while inactive primary+history still reflow; exiting alt shows reflowed primary; saved cursors in bounds; selection cleared; sixel cleared before line mutation; 1x1/extreme resizes safe and leak-free.
  - Verify: alt/sixel/extreme sections pass; `make`.
  - Files: `st.c`, `x.c`, `tests/reflow-check.sh`.

### Checkpoint: Complete

- [x] `make clean && make` succeeds.
- [x] Full `tests/*.sh` suite passes.
- [x] Spec marked implemented; todos checked; `git diff --stat` reviewed.
