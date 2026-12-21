# Implementation Plan: Keyboard Input Protocols — V3

Source spec: `spec/SPEC-keyboard-protocols.md`

## Overview

Add kitty keyboard protocol state/queries/encoding and xterm modifyOtherKeys on top of
the existing X11 key input path. Legacy input stays unchanged when inactive. Work is
split into parser/query state, kitty key encoding, and xterm modifyOtherKeys, each
guarded by focused integration tests.

## Architecture Decisions

- Store kitty per-screen flags/stacks and global modifyOtherKeys level in `st.c` next to
  CSI handling; expose query/setter/event helpers to `x.c` through `st.h`/`win.h`.
- Add `KeyRelease` handling and `XkbSetDetectableAutoRepeat` in `x.c`; shortcuts and vi
  dispatch remain ahead of the new encoder on press events only.
- Keep modifiers/codepoint derivation in `x.c` using XKB keysyms and existing lookup
  buffers; no config changes or dependencies.

## Task List

### Phase 1: State and Control Sequences
- [x] Task 1: Implement kitty per-screen flags/stacks and query/update control sequences.
- [x] Task 2: Implement xterm modifyOtherKeys set/reset/query control sequences.
- [x] Checkpoint: parser/state tests pass and legacy tests stay green.

### Phase 2: Kitty Encoding
- [x] Task 3: Enable KeyRelease/detectable auto-repeat tracking and kitty modifier/
      functional key mapping.
- [x] Task 4: Implement kitty CSI u/functional encoding flags 1,2,4,8,16,32 plus serials.
- [x] Checkpoint: keyboard protocol integration test passes for kitty cases.

### Phase 3: xterm Encoding and Verification
- [x] Task 5: Implement modifyOtherKeys levels 1-3 ordinary-key encoding and priority.
- [x] Checkpoint: new keyboard test passes fully; full `tests/*.sh` suite passes.

## Risks and Mitigations

| Risk | Impact | Mitigation |
|---|---|---|
| X11 synthetic key events and auto-repeat differ under Xvfb | Medium | Use raw PTY helper, track pressed keycodes, test deterministic press/release and guarded repeat test |
| Legacy shortcut/vi regressions | High | Early return when protocols inactive; run full existing suite |
| xterm/kitty functional forms conflict | Medium | Keep explicit canonical forms from spec and byte-exact assertions |

## Open Questions

None; spec assumptions approved.
