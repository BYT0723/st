# Tasks: Alacritty-style Vi Mode

Plan: `tasks/plan.md`
Spec: `spec/SPEC-vi-mode.md`

## Phase 1: Foundation
- [x] Task 1: Vi state, toggle, cursor rendering, basic motions
  - Acceptance: `Ctrl+Shift+Space` toggles Vi mode; cursor starts at terminal cursor; `h/j/k/l`, arrows, `0/$/^`, `Home/End`, `H/M/L`, `g/G` move and clamp; `i` and `Ctrl+C` exit Vi.
  - Verify: `make clean && make`, all existing tests, `./tests/vi-mode-check.sh` basic cases.
  - Files: `st.c`, `st.h`, `x.c`, `config.h`, `tests/vi-mode-check.sh`.
- [x] Task 2: Scrollback motions
  - Acceptance: `Ctrl+U/D`, `Ctrl+B/F`, `Ctrl+Y/E`, `z` scroll viewport and keep Vi cursor visible.
  - Verify: focused vi-mode tests and existing tests.
  - Files: `st.c`, `tests/vi-mode-check.sh`.

## Checkpoint: Foundation
- [x] Build passes.
- [x] All existing tests pass.
- [x] Toggle, basic motions, scrollback scrolling verified.

## Phase 2: Search and Operations
- [x] Task 3: POSIX ERE search engine and prompt
  - Acceptance: `/ ?` incremental search, smartcase, invalid regex safe, prompt editing/history, `n/N` wrap, visible/active highlights, `Ctrl+Shift+F/B` outside Vi.
  - Verify: focused vi-mode tests and existing tests.
  - Files: `st.c`, `st.h`, `x.c`, `config.h`, `tests/vi-mode-check.sh`.
- [x] Task 4: Inline, semantic, bracket, paragraph operations
  - Acceptance: `f/F/t/T/;/,`, `*`/`#`, `%`, `{`/`}` behave as specified.
  - Verify: focused vi-mode tests and existing tests.
  - Files: `st.c`, `tests/vi-mode-check.sh`.

## Checkpoint: Search and Motions
- [x] Search prompt, highlights, repeat search pass.
- [x] Inline/semantic/bracket/paragraph operations pass.
- [x] Existing tests pass.

## Phase 3: Selection, URL, Final
- [x] Task 5: Visual selection and yank
  - Acceptance: `v`, `V`, `Ctrl+V`, `Alt+V`; `y` copy+clear; `Y` copy to EOL; `Esc` clears selection without exiting Vi.
  - Verify: clipboard assertions and existing tests.
  - Files: `st.c`, `x.c`, `tests/vi-mode-check.sh`.
- [x] Task 6: Open URL under Vi cursor
  - Acceptance: `Enter` opens HTTP(S) URL asynchronously via `xdg-open`; no-op otherwise.
  - Verify: fake `xdg-open` test and existing tests.
  - Files: `st.c`, `tests/vi-mode-check.sh`.
- [x] Task 7: Full regression and documentation
  - Acceptance: all tests pass, spec/tasks updated, no artifacts committed.
  - Verify: `make clean && make` and all `./tests/*.sh`.
  - Files: `spec/SPEC-vi-mode.md`, `tasks/plan.md`, `tasks/todo.md`.

## Checkpoint: Complete
- [x] All spec success criteria verified.
- [x] Working tree clean, atomic local commits, no push.
