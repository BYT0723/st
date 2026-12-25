# Spec Delta: Resize Reflow — V7

Status: implemented

Source spec: `spec/SPEC-common-baseline-cleanup.md`

## Objective

Make resizing the st window reflow existing text like Alacritty: soft-wrapped
lines rewrap to the new width and rejoin when the window grows, instead of being
clipped or padded with blanks. Preserve scrollback, cursor position, glyph
attributes, hyperlinks, and wide-character pairs without adding dependencies or
runtime configuration.

## Current Behavior

- `tresize()` resizes each primary/alternate screen row and every history row
  independently to the new column count. Narrowing truncates trailing cells;
  widening appends blank cells. Soft-wrapped lines are never joined or split.
- Shrinking height frees rows shifted off the top to keep the cursor visible,
  losing that text. Growing height appends blank rows at the bottom.
- Resize clears selection and Vi selection, clamps selection/Vi coordinates,
  invalidates Vi matches, resets the scroll region, and clamps scrollback.
- `xresize()` clears all sixel images after `tresize()`. Images are not
  reflowed; resize clears them by design.
- Alternate screen uses the same truncate/pad resize path.

## New Behavior

### 1. Width reflow for primary screen and scrollback

- Treat the primary screen and its scrollback as one line buffer. A logical
  line is a maximal sequence of physical rows chained by `ATTR_WRAP` on the
  last cell of each preceding row; rows without that marker end a hard line.
- On a column change, flatten each logical line and re-chunk it to the new
  column count. Soft breaks are rewritten: continuation rows get `ATTR_WRAP` on
  their last cell, and stale `ATTR_WRAP` markers disappear when rows rejoin.
- Preserve every cell's glyph, order, and full `Glyph` attributes: colors,
  bold/faint/italic/underline/blink/reverse/invisible/struck, underline style
  and color, boxdraw flag, and OSC 8 hyperlink id.
- Wide characters stay intact pairs (`ATTR_WIDE` lead plus `ATTR_WDUMMY`).
  A pair is never split across a row boundary. If a pair does not fit in the
  remaining space of a row, move the whole pair to the next row and leave a
  wrap-padding blank at the end of the current row. That padding is not content:
  widening back reclaims it instead of leaving an extra blank gap. Real spaces
  and styled blank cells are preserved as content.
- After reflow, the viewport stays pinned to the bottom of the combined
  history + screen buffer: the last `row` reflowed lines form the active screen
  and the remaining newest lines stay in history (bounded by the existing
  `HISTSIZE` of 10000 lines; oldest history lines are dropped only when this
  limit is exceeded). If fewer than `row` lines exist, pad blank rows at the
  bottom. This keeps the shell prompt/cursor at the bottom when widening pulls
  lines down from history, and moves overflow above the cursor into scrollback
  when narrowing.
- If content below the cursor wraps beyond the remaining screen rows, keep the
  cursor line visible by keeping it within the screen; rows below the cursor
  that no longer fit are clipped at the screen bottom (screen semantics, not
  history). History and all lines up to and including the cursor are preserved
  within `HISTSIZE`.

### 2. Height behavior

- Follow Alacritty's viewport behavior: growing height reveals the newest
  scrollback lines at the top while keeping the cursor's position relative to
  the bottom (existing screen content moves down with the cursor) instead of
  appending blank rows below it. If there are not enough history lines to fill
  the new rows, the remaining rows are blank at the bottom.
- Shrinking height moves just enough top rows into scrollback to keep the
  cursor visible instead of freeing them. If the cursor still fits, top content
  stays anchored and extra rows below it are trimmed from the bottom. History
  capacity remains `HISTSIZE`; oldest history lines are dropped only on
  overflow.
- When width and height change together, apply reflow and height rules so the
  cursor stays on the same logical cell and no line above the cursor is
  silently lost.

### 3. Cursor, scrollback, selection, and alternate screen

- Map the cursor to the same logical character cell after reflow. Its column
  and row update for the new width/height; recompute `CURSOR_WRAPNEXT` so a
  pending wrap wraps at the new right edge, not the old one.
- The scrolling region resets to the full screen as today.
- `term.scr` remains valid after reflow. Resizing while scrolled back keeps the
  view anchored to the same content where possible and clamps to the new
  history bounds; reflowed scrollback remains reachable with existing scrolling
  keys and Vi mode.
- Resize still clears selection and Vi selection and invalidates Vi matches;
  scrollback searching and navigation work on reflowed history after rebuild.
- Alternate screen keeps the existing truncate/pad/no-reflow behavior because
  full-screen applications redraw on `SIGWINCH`. While the alternate screen is
  active, the primary screen and history still reflow to the new size so
  leaving the alternate screen shows correctly wrapped content. Saved cursors
  stay within bounds.
- Sixel images still clear on resize. Clear all images before any line buffer
  is freed or moved so anchored images can never point at stale lines.

## Success Criteria

- `make clean && make` succeeds with no new warnings or dependencies.
- Full `tests/*.sh` suite passes, including existing wide-character resize,
  sixel resize, Vi mode, selection, and damage redraw tests.
- New `tests/reflow-check.sh` (Xvfb + `python3-Xlib`, matching existing check
  scripts) verifies:
  - Narrowing wraps a long colored/hyperlinked line into continuation rows
    with all cells, attributes, and links preserved; widening rejoins it
    without stale blanks or padding gaps.
  - Hard line breaks remain hard; only `ATTR_WRAP` rows join.
  - A wide character at a shrink boundary moves as a pair to the next row with
    no orphan half-cell; widening reclaims the padding blank.
  - Scrollback lines reflow too; shrinking pushes overflow into history, the
    oldest line drops only past `HISTSIZE`, and scrolling/Vi search still reach
    wrapped history content.
  - Cursor row/column and wrap-pending state match the same logical cell after
    width and height changes (checked with DSR cursor-position query and next
    output).
  - Height grow reveals newest scrollback lines at the top and keeps the cursor
    anchored relative to the bottom; height shrink keeps top text in scrollback
    when needed and cursor visible, without stale content.
  - Alternate screen resize behavior is unchanged, exiting alternate returns
    reflowed primary content, selection is cleared, and sixel resize clearing
    still works.
  - Repeated resizes across extreme sizes (including 1 column/row and wide
    chars at edges) do not crash, leak, or leave wide-glyph halves.

## Boundaries

- Always: preserve payload cells and `Glyph` attributes; keep wide pairs
  intact; bound history at `HISTSIZE` and free temporary buffers; clear sixels
  before line mutation; clear/invalidate selection and Vi matches; keep
  normal/alternate screen and scrollback semantics; add focused regression
  coverage before implementation.
- Ask first: adding a config option to disable/enable reflow, reflowing the
  alternate screen, changing `HISTSIZE` or scrollback storage layout, changing
  sixel resize behavior (scaling/re-anchoring images), adding dependencies, or
  changing existing scrollback keybindings.
- Never: clip or drop text that fits within history capacity; split wide pairs;
  leave dangling sixel anchors or leaked line buffers; change unrelated protocol,
  rendering, keyboard, or Vi behavior; break existing tests to pass new ones.

## Out of Scope (Deferred)

- Reflowing or scaling sixel images (resize continues to clear them).
- Alternate-screen reflow and alternate-screen scrollback.
- Grapheme cluster/combining-mark handling (V6), BiDi, and color emoji width.
- Configurable scrollback size, runtime config file, or a reflow toggle.
- Preserving selections or Vi cursor position across reflow (selection is
  cleared as today; Vi state is clamped/rebuildable).
- Reflow under active DECSTBM margins (resize still resets the scrolling
  region to the full screen).

## Assumptions

1. Primary screen and scrollback reflow; alternate screen keeps the existing
   truncate/pad behavior and full-screen apps redraw after `SIGWINCH`.
2. Viewport and height growth follow Alacritty: width reflow keeps the
   combined history + screen buffer bottom-pinned, and growing height reveals
   scrollback lines at the top with the cursor anchored relative to the bottom
   (blank rows only fill space not covered by history).
3. Resize still clears sixel images and selection, matching current behavior.
4. `HISTSIZE = 10000` stays unchanged; shrinking width may drop oldest history
   only after the limit is exceeded.
5. Soft-wrap padding blanks created for wide characters are not content; real
   spaces and styled blanks are content.
