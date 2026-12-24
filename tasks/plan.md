# Implementation Plan: Sixel Scrollback and DA1 — V5

Source spec: `spec/SPEC-sixel-scrollback.md`

## Overview

Finish sixel's common terminal behavior: advertise sixel in DA1/DECID and anchor
images to terminal lines so they move with text through scrolls and remain visible
in scrollback until their line leaves the history ring. Resize still clears images.

## Architecture Decisions

- Store `Line` pointer (not a numeric row) in each `SixelImage`; resolve visible
  viewport row in `xsixel_draw()` from the `TLINE(y)` mapping.
- Add targeted `xsixel_clear_line(Line)` and call it from `tscrollup`/`tscrolldown`
  for lines being erased or recycled; preserve images on lines moving to history.
- Keep the existing bounded image limits and XRender renderer unchanged.
- Advertise sixel via `vtiden = "\033[?6;4c"` for DA1 and DECID.

## Task List

### Phase 1: DA1 and line anchoring

- [x] Task 1: Advertise sixel in DA1/DECID and update terminal query expectations.
  - Acceptance: `CSI c`, `CSI 0 c`, DECID reply `CSI ? 6 ; 4 c`; existing query tests updated.
  - Verification: `make`; `tests/terminal-queries-check.sh`.
  - Files: `config.h`, `tests/terminal-queries-check.sh`.
  - Scope: Small.

- [x] Task 2: Anchor sixel images to `Line` pointers and draw visible viewport lines
      including scrollback.
  - Acceptance: images remain attached to their line across scrolls; scrollback view
    shows images on visible lines; non-visible anchored images are skipped; resize clears.
  - Verification: `tests/sixel-check.sh` scroll/scrollback scenarios.
  - Files: `win.h`, `x.c`, `st.c`, `tests/sixel-check.sh`.
  - Scope: Medium.

### Checkpoint: Line anchoring

- [x] `make clean && make` succeeds.
- [x] DA1 and sixel scrollback tests pass.

### Phase 2: Targeted scroll cleanup and verification

- [x] Task 3: Replace blanket scroll clears with targeted line cleanup for normal,
      partial, and history-recycling scrolls.
  - Acceptance: partial scroll preserves images outside region, moves images inside
    region, frees images on erased/recycled lines; ED2/RIS/resize/alt behavior intact.
  - Verification: `tests/sixel-check.sh` full and partial-scroll scenarios.
  - Files: `st.c`, `x.c`, `win.h`, `tests/sixel-check.sh`.
  - Scope: Medium.

- [x] Task 4: Update spec notes/status and run full suite.
  - Acceptance: all `tests/*.sh` pass; build clean; spec reflects implemented behavior.
  - Verification: `for t in tests/*.sh; do sh "$t"; done`; `git diff --check`.
  - Files: `spec/SPEC-sixel-scrollback.md`, `tasks/todo.md`.
  - Scope: Small.

### Checkpoint: Complete

- [x] All acceptance criteria met; ready for review.

## Risks and Mitigations

| Risk | Impact | Mitigation |
|------|--------|------------|
| Dangling `Line` pointers after resize or history recycle | High | Clear images on resize; clear anchored images when lines are recycled/erased. |
| Missing viewport draw in scrollback | Medium | Always build `TLINE` viewport array and call `xsixel_draw` on every draw path. |
| Over-clearing images on partial scroll | Medium | Clear only lines actually leaving/recycled; preserve outside-region anchors. |

## Open Questions

None blocking; spec assumptions approved.
