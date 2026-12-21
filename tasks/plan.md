# Implementation Plan: Common Baseline Cleanup — V5

Source spec: `spec/SPEC-common-baseline-cleanup.md`

## Overview

Remove non-common/consumerless protocol surface: drop OSC 22 pointer-shape
mapping and convert OSC 7 / 133 / 9;4 from stored internal state to silent
no-ops. Keep all other terminal behavior unchanged and update tests/spec notes.

## Architecture Decisions

- Delete removed helpers/state rather than leaving compatibility shims.
- Keep OSC 7 / 133 / 9;4 / 22 dispatch cases as early `return` no-ops so they do
  not reach the unknown-OSC stderr path.
- `createpointer()` uses configured `mouseshape` directly; no runtime override.
- Tests stop depending on XFixes/xdotool pointer assertions and verify silent
  acceptance plus unchanged OSC color behavior.

## Task List

### Phase 1: Tests

- [x] Task 1: Update `tests/extended-osc-check.sh` to remove OSC 22 pointer
      assertions/XFixes dependency and cover OSC 7/133/9;4/22 silent acceptance.
  - Acceptance: test script uses no XFixes; color set/query/reset/theme checks
    remain; state/no-op sequences produce no stderr or visible disruption.
  - Verification: script runs on current build; final assertions updated.
  - Dependencies: None.
  - Files: `tests/extended-osc-check.sh`.
  - Scope: Small.

### Checkpoint: Test contract updated

- [x] Extended OSC test script contains only common baseline assertions.

### Phase 2: Cleanup

- [x] Task 2: Remove OSC 22 cursor mapping from `x.c`, `win.h`, `st.c`.
  - Acceptance: `xsetmousecursor`, `mouse_shape`, `mouse_shape_custom`,
    `active_mouse_shape` gone; `createpointer()` uses `mouseshape`; OSC 22 and
    RIS no longer touch pointer shape; OSC 22 silently accepted.
  - Verification: build succeeds; grep confirms no removed references.
  - Dependencies: Task 1.
  - Files: `x.c`, `win.h`, `st.c`.
  - Scope: Medium.

- [x] Task 3: Remove OSC 7 / 133 / 9;4 state storage and parser helpers from
      `st.c`; keep silent no-op dispatch.
  - Acceptance: state globals/helpers/`osc_state_reset` removed; OSC 7/133/9;4
    still accepted without stderr; OSC 10/11/12 untouched.
  - Verification: build succeeds; test suite passes.
  - Dependencies: Task 2.
  - Files: `st.c`.
  - Scope: Medium.

- [x] Task 4: Update V2 spec notes to reflect removed state/pointer mapping.
  - Acceptance: `spec/SPEC-extended-protocols.md` no longer claims OSC 7/133/9;4
    state or OSC 22 mapping is active; delta spec status updated.
  - Verification: docs review; `git diff --stat`.
  - Dependencies: Tasks 2-3.
  - Files: `spec/SPEC-extended-protocols.md`, `spec/SPEC-common-baseline-cleanup.md`.
  - Scope: Small.

### Checkpoint: Complete

- [x] `make clean && make` succeeds.
- [x] Full test suite passes.
- [x] Ready for review.

## Risks and Mitigations

| Risk | Impact | Mitigation |
|------|--------|------------|
| Unknown OSC behavior changes for unrelated numbers | Low | Keep only cases 7/9/133/22 as no-ops; leave default path untouched. |
| Removing pointer helpers breaks theme reload | Medium | Keep `createpointer`/`refreshcursor`/`reloadcursors`; use `mouseshape` directly. |
| Removing state helpers leaves dangling declarations/calls | Low | Remove prototype and reset call; grep for removed symbols. |

## Open Questions

None; spec assumptions approved.
