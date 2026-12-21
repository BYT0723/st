# Spec Delta: Sixel Graphics — V4

Status: implemented

Source spec: `spec/SPEC-terminal-protocols.md`

## Objective

Add the first terminal graphics protocol: Sixel (DCS) decoding and rendering in the
existing X11 terminal. This gives tools such as chafa/img2sixel/neofetch inline image
output without changing the text grid model or adding dependencies.

This is the first graphics slice; kitty graphics and iTerm2 OSC 1337 images remain
separate follow-up work.

## Current Behavior

- DCS strings are parsed and passed to `dcsstring()`, which only handles DECRQSS (`$q`)
  and XTGETTCAP (`+q`); all other DCS payloads, including sixel, are ignored.
- `tputc()` buffers DCS/OSC strings in a dynamically growing `strescseq` buffer.
- The renderer is X11/Xft double-buffered (`xw.buf` pixmap, `XftDraw`, `XCopyArea` in
  `xfinishdraw()`). There is no image storage or image drawing path.

## New Behavior

### 1. Sixel DCS parsing

Accept standard sixel DCS:

```
ESC P [P1 ; P2 ; P3] q <sixel-data> ST
```

- Parameters are optional (defaults: P1=0, P2=0, P3=0). P1 aspect ratio is accepted
  and ignored (square pixels); P2 background mode is honored (`1` transparent, `0`/`2`
  opaque background); P3 horizontal grid is accepted and ignored.
- Data grammar:
  - `?`..`~`: sixel value `ch - 0x3f`, six vertical pixels LSB at top.
  - `!Pn`: repeat the following sixel character Pn times (clamped/bounded).
  - `"Pan;Pad;Ph;Pv`: raster attributes; Ph/Pv set the declared image extent used for
    clipping/bounds. Invalid/zero values ignored; aspect ratio ignored.
  - `#Pc`: select color register Pc (0..255).
  - `#Pc;Pu;Px;Py;Pz`: define register; Pu=2 RGB percent (0..100), Pu=1 HLS (hue
    0..360, lightness/saturation 0..100). Values are clamped to valid ranges.
  - `$`: graphics carriage return (x=0, same band); `-`: next band (x=0, y+=6).
  - Unknown/invalid bytes and malformed parameter numbers are ignored safely.
- Default color registers: initialize registers 0..15 to a standard 16-color palette
  (black, blue, red, green, magenta, cyan, yellow, white, then dark/bright variants) and
  other registers to black; defining a register overrides it.
- Bounds: max image width/height 4096 pixels; max decoded pixels 4,194,304; max 256
  color registers; max 16 stored images per screen. An image exceeding bounds is
  rejected/truncated safely without allocating beyond the limits or crashing. Existing
  escape-string buffer growth remains, but decoded pixel allocation is bounded.
- `dcsstring()` detects sixel DCS (digits/semicolons followed by `q`) after checking
  `$q`/`+q`; other DCS remains ignored.

### 2. Rendering and screen lifecycle

- Decode into an RGBA/ARGB pixel buffer with per-pixel transparency (`P2=1` leaves
  unset/zero pixels transparent; `P2=0`/`2` writes the current default background
  color for zero bits).
- Placement: at the current text cursor cell, mapped to pixels as
  `win.hborderpx + col*win.cw`, `win.vborderpx + row*win.ch`. Clip to the terminal text
  area (`win.tw`/`win.th` and window bounds); no automatic screen scrolling for
  oversized images.
- Cursor after display: move to column 0 of the row below the image, clamped to the
  last screen row (rows = ceil(image_height / win.ch)).
- Store images per screen (main and alternate screen have independent image lists, so
  switching alt screen shows the corresponding images). Draw stored images into
  `xw.buf` during redraw after text drawing and before the cursor, so the cursor remains
  visible; use XRender alpha compositing (or equivalent truecolor drawing) for
  transparent pixels.
- Clearing/reset:
  - `CSI 2 J` (ED full clear) clears images on the active screen.
  - `RIS`/`treset` clears images on both screens.
  - Resize clears stored images (no scaling/reflow).
  - Image drawing must survive expose/redraw while the image is stored.
- Scrollback and DA1:
  - Store each image anchored to its cursor `Line` pointer and column; draw it at the
    visible viewport row found through the existing `TLINE(y)` mapping, including
    scrollback (`term.scr > 0`).
  - Writing text over cells covered by an image clears the overlapping image; wide
    characters clear both covered cells.
  - Full and partial scrolls move images with their lines; images on lines outside a
    partial scroll region stay put; images on erased/recycled lines are freed. Images
    remain visible while their line is in the history ring and are dropped when that
    line is recycled.
  - DA1, DECID and C1 DA1 advertise sixel attribute 4 using `CSI ? 6 ; 4 c`.
- No new runtime configuration, dependencies, or changes to text grid/selection/scrollback
  layout. Existing rendering/alpha/theme behavior stays intact.

### 3. Deferred

- Kitty graphics protocol, iTerm2 OSC 1337 images, animated/multi-frame graphics.
- DECSDM sixel display mode state and automatic vertical screen scrolling; pixel aspect
  ratio scaling.
- Image editing/query protocols, palette persistence across theme reload, and more than
  16 simultaneously stored images per screen.

## Success Criteria

- `make clean && make` succeeds with no new warnings/dependencies.
- All 15 existing test scripts pass unchanged.
- New `tests/sixel-check.sh` (isolated Xvfb, default display `:84`) passes:
  - Simple solid sixel image renders at the cursor cell with expected pixel color
    (screenshot pixel checks via python3-Xlib).
  - Multi-color image with raster attributes, repeat `!N`, `$`, `-`, RGB and HLS color
    definitions renders expected colored regions; clipping at screen edge/bounds does
    not crash.
  - Transparent (`P2=1`) vs opaque (`P2=0/2`) background behavior is verified against a
    known terminal background; text cursor moves to the row below the image.
  - `CSI 2 J` clears the active-screen image; `RIS` clears images on both screens;
    main/alternate screen image lists are independent and switching shows the right
    image.
  - Malformed/oversized sixel input is ignored safely and the terminal still answers a
    DSR status query and renders text.
- `tests/*.sh` full suite passes (15 existing + new sixel test).

## Boundaries

- Always: bound decoded pixel memory/registers/images; validate all DCS parameters;
  preserve existing text/OSC/DCS behavior when no sixel is present; clean up image
  buffers on clear/reset/exit; add regression tests before implementation.
- Ask first: adding image protocol features beyond sixel, changing scrollback model,
  adding dependencies, or changing default background/alpha semantics.
- Never: allocate unbounded image buffers, crash on malformed sixel, break DECRQSS/
  XTGETTCAP DCS handling, or modify unrelated terminal input/rendering behavior.

## Open Questions

None blocking. Assumptions requiring approval:

1. First graphics slice is sixel only; kitty graphics and OSC 1337 are deferred.
2. Images are placed at the current cursor cell, clipped to the visible text area, and
   cleared on resize/RIS/ED2; scrolling moves images with their anchored lines and
   images are dropped when their line leaves the history ring; no automatic screen
   scrolling.
3. Decoded image limits are 4096x4096, 4M pixels, 256 color registers, 16 stored images
   per screen; P1/P3 are accepted but ignored (square pixels, no grid scaling).
4. Cursor advances to the row below the image (clamped to screen bottom); P2=1 is
   transparent and P2=0/2 uses the current default background color.
