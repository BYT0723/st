# Spec Delta: Sixel Scrollback and DA1 Advertisement — V5

Status: implemented

Source spec: `spec/SPEC-sixel-graphics.md`

## Objective

Finish the common sixel behavior expected by mature terminals: images should
stay attached to their text lines as content scrolls, remain visible in
scrollback while their line exists, and be advertised in DA1 so tools can
detect sixel support. This builds on the existing bounded sixel decoder and
XRender renderer without changing the text grid model or adding dependencies.

## Current Behavior

- `SixelImage` is stored with a numeric cursor row and column.
- `tscrollup()` and `tscrolldown()` clear all active-screen images on any
  scroll, including partial scroll regions. Images are not drawn when
  `term.scr > 0` (scrollback view).
- ED 2 clears active-screen images; RIS clears both screens; resize clears all
  images.
- `vtiden` is `\033[?6c`, so DA1/DECID do not advertise sixel support.

## New Behavior

### 1. Line-anchored images

- Store each image with an anchor `Line` pointer (the current cursor line on
  the active screen) and its column, instead of a numeric row.
- At draw time, map visible viewport rows using the existing `TLINE(y)` line
  mapping and draw every image whose anchor line is visible at that row. This
  includes scrollback (`term.scr > 0`).
- Scrolling moves images with their lines automatically:
  - Full-screen and partial-region scrolls keep images on lines that remain
    in the scroll region or move into history.
  - Images on lines outside a partial scroll region are untouched.
  - Images on lines erased or recycled by scrolling are freed.
  - Images in history remain visible while their line remains in the existing
    history ring and are freed when that line is recycled or cleared.
- Lifecycle behavior remains bounded and explicit:
  - ED 2 clears active-screen images.
  - RIS/reset clears both screens.
  - Resize still clears all images.
  - Main and alternate screens keep independent image lists; alternate-screen
    images are anchored to alternate lines and use existing alternate-screen
    scrolling behavior. No new alternate scrollback is added.

### 2. DA1 sixel advertisement

- Advertise sixel attribute 4 in the primary device attributes response:
  `CSI ? 6 ; 4 c` instead of `CSI ? 6 c`.
- Apply this to DA1 (`CSI c` / `CSI 0 c`), DECID (`ESC Z`), and C1 DA1 where
  the existing `vtiden` response is used. Secondary DA (`CSI > c`) is
  unchanged.
- Advertise the tmux terminfo extension `Sxl` in `st.info` so tmux enables
  native sixel passthrough instead of rendering its text placeholder.

## Success Criteria

- `make clean && make` succeeds with no new warnings/dependencies.
- Full `tests/*.sh` suite passes (all existing tests plus updated sixel and
  terminal-query tests).
- `tests/terminal-queries-check.sh` expects `CSI ? 6 ; 4 c` for DA1/DECID and
  still verifies unchanged DA2 behavior.
- `tests/terminfo-sixel-check.sh` compiles `st.info` and verifies
  `st-256color` contains `Sxl`.
- `tests/sixel-check.sh` verifies:
  - An image anchored to a line moves with visible scrolling and remains
    visible when scrolled back into view.
  - A partial scroll region leaves an image outside the region intact while
    lines inside the region move their images.
  - Images on lines that leave the screen into history are retained and
    reappear when scrolled back; images on cleared/recycled lines disappear.
  - Existing color/transparency, clipping, malformed-input, ED2/RIS/resize
    behavior remains green.
- No unbounded image memory is added; limits from the sixel spec remain.

## Boundaries

- Always: bound image memory and line lifetimes; keep text grid, selection,
  and history ring semantics; preserve existing sixel parsing/rendering
  behavior; keep existing DA1/DECID semantics plus attribute 4.
- Ask first: adding image protocol features beyond sixel, changing scrollback
  capacity/model, adding dependencies, or changing default rendering/alpha
  behavior.
- Never: keep images alive after their anchor line is recycled/cleared, crash
  on scroll/partial-scroll/resize edge cases, break DA2 or other DCS/OSC
  behavior, or add kitty graphics/iTerm2 image support in this slice.

## Deferred

- Kitty graphics protocol and iTerm2 OSC 1337 images.
- Sixel display mode (DECSDM), pixel aspect ratio scaling, palette persistence
  across theme reload, image editing/query protocols, and more than 16 stored
  images per screen.
- Resize reflow of text/images (resize continues to clear images).

## Assumptions

1. DA1/DECID response becomes `CSI ? 6 ; 4 c`, preserving existing attribute 6
   and adding sixel attribute 4.
2. Image lifetime follows the existing line history ring: images stay with
   their anchor line and are dropped when that line is recycled or cleared; no
   separate image scrollback is introduced.
3. Resize still clears all stored images.
4. Alternate-screen images are anchored to alternate-screen lines and use the
   existing alternate-screen behavior; no new alternate scrollback is added.
