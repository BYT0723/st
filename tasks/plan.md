# Implementation Plan: Resize Reflow (V7)

Source spec: `spec/SPEC-resize-reflow.md`

## Overview

Replace the primary screen's destructive resize path with an Alacritty-style
logical-line reflow covering visible rows and scrollback, while keeping the alt
screen on the existing truncate/pad path. Preserve glyph attributes, wide pairs,
cursor logical position and pending wrap, scrollback bounds, and Vi state.

## Architecture Decisions

- Keep reflow in `st.c` as static helpers around a single flattened cell buffer;
  no new files, dependencies, config, or runtime toggles.
- Represent logical lines by removing `ATTR_WRAP` row links during flattening,
  then rebuild rows and rewrite wrap markers for the new column count.
- Rebuild the history ring and primary screen as one ordered list: reflowed
  logical lines first, then choose history vs screen by bottom-pinning the last
  `row` lines while keeping the cursor row visible. Drop oldest only past
  `HISTSIZE`.
- Treat wide-character boundary padding as layout, not content: omit the stale
  blank/dummy at line ends while flattening and insert fresh wrap padding when a
  wide pair would straddle the right edge on rebuild.
- Resize the alt line array with legacy truncate/pad semantics; when alt is
  active, reflow the inactive primary buffer and its shared history, then
  restore active-screen state.
- Clear all sixel images before freeing or reordering any `Line` pointers.
- Keep existing selection/Vi invalidation and coordinate clamping around resize;
  recompute cursor `WRAPNEXT` and map scrollback `term.scr` monotonically.

## Task List

### Phase 1: Failing Acceptance Test

- [x] Task 1: Add `tests/reflow-check.sh` with Xvfb + python3-Xlib coverage for
  width/height reflow, attributes, wide chars, scrollback/Vi, cursor/wrap,
  alt screen, sixel clearing, and extreme resizes.
  - Acceptance: harness runs and reports existing clipping/non-reflow failures.
  - Verify: `sh tests/reflow-check.sh` fails on current binary.
  - Files: `tests/reflow-check.sh`

### Phase 2: Core Reflow

- [x] Task 2: Implement width reflow for primary screen and history with logical
  line flattening/rechunking, attribute preservation, wide-pair integrity, and
  history cap.
  - Acceptance: long lines wrap/unwrap, hard breaks stay, wide pairs never split.
  - Verify: focused sections of `tests/reflow-check.sh` pass; `make`.
  - Files: `st.c`

- [x] Task 3: Map cursor and pending wrap, valid `term.scr`, Vi coordinates and
  matches across width reflow.
  - Acceptance: cursor sits on same logical cell, `CURSOR_WRAPNEXT` fires at new
  right edge, scrolled-back view stays anchored/clamped, Vi search reaches
  reflowed scrollback.
  - Verify: cursor/Vi sections of `tests/reflow-check.sh` pass; `make`.
  - Files: `st.c`, `tests/reflow-check.sh`

### Checkpoint: Width Reflow

- [x] Width reflow tests pass and existing tests build/run.

### Phase 3: Height, Alt Screen, Safety

- [x] Task 4: Implement Alacritty-aligned height grow/shrink semantics on top of
  the reflowed primary list, including combined width+height changes.
  - Acceptance: grow reveals newest history at top with bottom/cursor pinned;
  shrink keeps cursor visible and retains moved lines in scrollback.
  - Verify: height sections of `tests/reflow-check.sh` pass; `make`.
  - Files: `st.c`

- [x] Task 5: Keep alt screen on legacy resize while reflowing inactive primary
  and history; preserve saved cursor bounds, clear selection, and clear sixel
  before line mutation.
  - Acceptance: alt clips/pads unchanged, exiting alt reveals reflowed primary,
  images cleared safely, extreme 1x1/1xN/Nx1 resizes are stable.
  - Verify: alt/sixel/edge sections of `tests/reflow-check.sh` pass; `make`.
  - Files: `st.c`, `x.c`

### Checkpoint: Complete

- [x] `make clean && make` succeeds.
- [x] Full `tests/*.sh` suite passes.
- [x] Spec status updated; plan/todo checkboxes completed; clean `git diff --stat`.

## Risks and Mitigations

| Risk | Impact | Mitigation |
|------|--------|------------|
| Dangling sixel anchors after line moves/frees | Crash/use-after-free | Call `xsixel_clear_all()` before mutating any line buffer; clear in `x.c` resize ordering too. |
| Wide pair split or stale wrap padding | Corrupt cells/render | Flatten by logical glyph pairs, discard only layout padding, emit blanks when pair crosses edge. |
| History ring corruption/cursor mismatch | Lost lines/wrong scrollback | Rebuild ring explicitly from ordered reflowed lines; test wrap/unwrap and overflow. |
| Alt active path mixes buffers/cursors | Wrong screen after exit alt | Use explicit primary/alt handling and test enter/exit alt after resize. |
| Extreme dimensions cause OOB | Crash under 1 col/row | Clamp all layout loops and test repeated 1x1 and opposite extremes. |

## Open Questions

None; behavior decisions were settled in the approved V7 spec.
