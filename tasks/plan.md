# Implementation Plan: Sixel Graphics — V4

Source spec: `spec/SPEC-sixel-graphics.md`

## Overview

Add Sixel (DCS) decoding and X11 rendering as the first terminal graphics slice.
Sixel payloads are decoded into bounded RGBA buffers, stored per screen, and
composited into the existing double-buffered X11 renderer. Kitty graphics and
iTerm2 OSC 1337 images remain deferred.

## Architecture Decisions

- Keep decoder, image storage, and lifecycle hooks in `st.c` and rendering in
  `x.c`; no new source files, dependencies, or runtime options.
- Use fixed limits from the spec (4096×4096, 4M pixels, 256 color registers,
  16 stored images per screen) and reject/truncate oversized input safely.
- Store decoded images per screen in a small fixed-size table (main/alt have
  independent lists). Images are positioned at the cursor cell when decoded.
- Composite images into `xw.buf` via XRender/X11 truecolor primitives before the
  cursor is drawn, after restoring the old cursor line so images are not erased.
- Clear active-screen images on ED 2 and text scrolling; clear both screens on
  RIS/reset; clear all images on resize. No scrollback image persistence.

## Task List

### Phase 1: Decoder and basic rendering

- [x] Task 1: Add sixel DCS detection and bounded decoder (palette, RGB/HLS,
      raster attributes, sixel data, repeat, `$`, `-`, transparency/background)
      in `st.c`, storing decoded images per screen.
  - Acceptance: DCS `...q...` is dispatched to sixel decoder; DECRQSS/XTGETTCAP
    unchanged; malformed/oversized input is ignored/clamped safely; palette and
    pixel data honor spec limits.
  - Verification: `make` succeeds; basic sixel payload decodes without crash.
  - Dependencies: None.
  - Files: `st.c`, `st.h`.
  - Scope: Medium.

- [x] Task 2: Render stored images in the X11 pipeline at the cursor cell,
      clipped to the text area, with transparency/opaque background handling and
      cursor advanced to the row below the image.
  - Acceptance: solid/multi-color images appear at expected pixels; P2=1 leaves
    background transparent; P2=0/2 paints current background; cursor moves below
    image; redraw/expose keeps image visible.
  - Verification: `tests/sixel-check.sh` basic and color/transparency checks.
  - Dependencies: Task 1.
  - Files: `st.c`, `x.c`, `win.h`, `tests/sixel-check.sh`.
  - Scope: Medium.

### Checkpoint: Basic sixel

- [x] `make clean && make` succeeds.
- [x] Basic sixel rendering test passes.
- [x] Existing DCS query behavior remains green.

### Phase 2: Lifecycle and edge cases

- [x] Task 3: Integrate screen lifecycle: independent main/alt image lists,
      clear on ED 2, RIS/reset, text scroll, and resize; free buffers cleanly.
  - Acceptance: ED 2 clears only active screen images; RIS clears both; alt/main
    switch shows corresponding images; scroll and resize clear images; no leaks
    or stale pixels.
  - Verification: `tests/sixel-check.sh` lifecycle checks.
  - Dependencies: Tasks 1-2.
  - Files: `st.c`, `x.c`, `tests/sixel-check.sh`.
  - Scope: Medium.

- [x] Task 4: Complete malformed/oversized-input and clipping regression coverage,
      then run full suite.
  - Acceptance: malformed sixel, oversized image, edge clipping, and follow-up
    DSR/text output work; all 15 existing tests plus sixel test pass.
  - Verification: `tests/*.sh` full suite; `git diff --stat` review.
  - Dependencies: Tasks 1-3.
  - Files: `tests/sixel-check.sh`.
  - Scope: Small.

### Checkpoint: Complete

- [x] All acceptance criteria met.
- [x] Full test suite passes.
- [x] Ready for review.

## Risks and Mitigations

| Risk | Impact | Mitigation |
|------|--------|------------|
| Large sixel payloads or dimensions exhaust memory | High | Enforce spec limits before/while allocating; reject oversized images. |
| Cursor old-line redraw erases image pixels | Medium | Draw images after old-cursor line restoration and before new cursor. |
| Lifecycle hooks miss a screen switch/clear path | Medium | Centralize clear helpers and hook ED2/RIS/scroll/resize/alt screen explicitly; test each path. |
| X11 color/compositing differences | Medium | Use truecolor XRender/X11 path compatible with existing depth-32 pixmap; pixel-test with Xvfb. |

## Open Questions

None blocking; spec assumptions were approved.
