# Spec Delta: Common Baseline Cleanup — V5

Status: implemented

Source spec: `spec/SPEC-extended-protocols.md`

## Objective

Remove protocol surface that is not shared by the mainstream terminals
(Alacritty, Ghostty, foot, Konsole) and has no consumer in st:

1. Remove runtime mouse-pointer-shape mapping (`OSC 22`).
2. Remove internal state storage for `OSC 7`, `OSC 133`, and `OSC 9;4` while
   keeping them silently accepted as no-ops.

Keep the common baseline already shipped: synchronization output, OSC 8
hyperlinks, mouse reporting, queries, extended OSC colors, kitty keyboard +
modifyOtherKeys, and sixel graphics.

## Current Behavior

- `OSC 22 ; <name>` maps 25 cursor names to X11 `XC_*` cursors and changes the
  active pointer immediately; RIS resets it to the configured `mouseshape`.
- `OSC 7` stores a validated `file://` cwd URI, `OSC 133` stores a prompt mark
  and exit status, and `OSC 9;4` stores progress state/percent. None of this
  state is exposed through a UI, query, or command; only RIS resets it.
- Unknown OSC numbers reach the stderr `erresc` path.

## New Behavior

- Remove `xsetmousecursor()`, `mouse_shape`, `mouse_shape_custom`, and
  `active_mouse_shape()` from `x.c`/`win.h`. `createpointer()` always uses the
  configured `mouseshape`. Remove the OSC 22 and RIS reset calls.
- `OSC 22` is silently accepted as a no-op: no pointer change, no stderr.
- Remove `OSC_STATE_MAX`, the OSC state variables, parser helpers, and
  `osc_handle_state()` from `st.c`; remove the `osc_state_reset()` call from
  `treset()`. `OSC 7`, `OSC 133`, and `OSC 9;4` are silently accepted as no-ops
  regardless of parameters.
- Keep all other OSC handling unchanged, including `OSC 10/11/12` set/query/reset.
- Update `tests/extended-osc-check.sh`:
  - Remove pointer-shape test scripts, XFixes dependency, and OSC 22
    cursor-image assertions.
  - Keep color set/query/reset and theme-reload checks.
  - Keep state-sequence acceptance checks and include representative `OSC 7`,
    `OSC 133`, `OSC 9;4`, and `OSC 22` sequences; verify no stderr/visible
    disruption and that terminal still renders and responds normally.
- Update the V2 extended-protocols spec notes after implementation so it no
  longer claims OSC 7/133/9;4 state or OSC 22 mapping is active.

## Success Criteria

- `make clean && make` succeeds with no new warnings/dependencies.
- All existing test scripts pass; `tests/extended-osc-check.sh` passes without
  XFixes or OSC 22 assertions.
- Sending `OSC 22`, `OSC 7`, `OSC 133`, and `OSC 9;4` causes no stderr output
  and no visual/state change; `OSC 10/11/12` behavior is unchanged.
- Pointer shape remains the configured `mouseshape` across OSC 22 and RIS.
- No references to removed pointer/state helpers remain in `st.c`, `x.c`,
  `win.h`, or tests.

## Boundaries

- Always: preserve all other protocol behavior byte-for-byte; keep changes
  limited to the removed OSC 22/state paths and their tests/spec notes.
- Ask first: removing any other protocol, changing pointer defaults or theme
  behavior, or adding new dependencies.
- Never: change keyboard/sixel/query/color behavior, break unknown-OSC handling
  for unrelated numbers, or modify unrelated input/rendering code.

## Out of Scope (Deferred)

- V6 Unicode/grapheme correctness (mode 2027, combining marks, emoji width).
- V7 resize reflow.
- V5 sixel completion (scrollback-aware image movement and DA1 sixel
  advertisement) remains a separate follow-up delta.
- Kitty graphics, iTerm2 OSC 1337 images, notifications, legacy mouse modes.

## Open Questions

None blocking. Assumptions:

1. `OSC 22` becomes a silent no-op (accepted, ignored) rather than reverting to
   the unknown-OSC stderr warning.
2. `OSC 7`, `OSC 133`, and `OSC 9;4` remain silently accepted no-ops.
3. Configured `mouseshape` remains the only pointer-shape source.
