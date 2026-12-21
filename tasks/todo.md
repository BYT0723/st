# Task Checklist: Keyboard Input Protocols — V3

- [x] Task 1: Kitty state/control sequences
  - Acceptance: `CSI = f;m u`, `CSI ? u`, `CSI > f u`, `CSI < n u` implement per-screen flags/stacks depth 64; RIS resets.
  - Verify: focused test assertions in `tests/keyboard-protocols-check.sh`.
  - Files: `st.c`, `st.h`, `tasks/todo.md`

- [x] Task 2: xterm modifyOtherKeys control sequences
  - Acceptance: `CSI > 4 ; level m`, `CSI > 4 m`, `CSI > 4 : mask ; level m`, `CSI ? 4 m`; unknown ids ignored; RIS resets.
  - Verify: focused control assertions in `tests/keyboard-protocols-check.sh` / terminal queries.
  - Files: `st.c`, `tasks/todo.md`

- [x] Checkpoint: State and parser tests pass.
  - [x] `make clean && make`
  - [x] Control/query assertions pass; existing tests unaffected.

- [x] Task 3: X11 key event/modifier tracking
  - Acceptance: KeyRelease handled, detectable auto-repeat, pressed-key tracking; modifier/functional code mapping.
  - Verify: keyboard integration test exercises press/release/repeat.
  - Files: `x.c`, `st.c`, `st.h`, `win.h`

- [x] Task 4: Kitty key encoder
  - Acceptance: flags 1/2/4/8/16/32 encode events per spec including canonical functional forms, text, alternates, serials.
  - Verify: kitty section of keyboard integration test passes.
  - Files: `x.c`, `st.c`, `st.h`

- [x] Checkpoint: Kitty cases pass.
  - [x] `make clean && make`
  - [x] `tests/keyboard-protocols-check.sh` kitty scenarios pass.

- [x] Task 5: modifyOtherKeys ordinary-key encoder
  - Acceptance: levels 1-3 encode ordinary keys exactly; kitty takes priority; reset/RIS restores legacy.
  - Verify: xterm section of keyboard integration test passes.
  - Files: `x.c`, `st.c`, `tests/keyboard-protocols-check.sh`

- [x] Checkpoint: Complete
  - [x] All new/updated tests pass.
  - [x] Full `tests/*.sh` suite passes.
  - [x] Mark plan/todo complete and commit.
