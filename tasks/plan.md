# Implementation Plan: Alacritty-style Vi Mode

Source spec: `spec/SPEC-vi-mode.md`

## Overview
Add an Alacritty-style keyboard Vi mode to st, including a movable Vi cursor over screen and scrollback, motion and scrolling commands, POSIX ERE smartcase search with an interactive prompt and highlights, inline/semantic/bracket/paragraph search and motions, visual selection and yank, and URL opening. Existing terminal input, shortcuts, and tests must remain unchanged when Vi mode is inactive.

## Architecture Decisions
- Keep Vi state in `st.c` (static state and helpers) and dispatch keys from `x.c`; expose only small entry points in `st.h`. Add shortcuts in `config.h` using existing `TERMMOD` (`Ctrl+Shift+Space`, `Ctrl+Shift+F`, `Ctrl+Shift+B`).
- Track the Vi cursor in global line coordinates (`0..HISTSIZE-1` = history ring, `HISTSIZE..` = screen). Convert to viewport coordinates when drawing, selecting, and highlighting.
- Reuse the existing `Selection` API for copy/display by syncing a global-coordinate Vi selection anchor into viewport coordinates; clear the selection when it cannot be represented on screen.
- Use POSIX ERE via libc `<regex.h>` (`REG_EXTENDED`, plus `REG_ICASE` for smartcase). Build a UTF-8 view of each line and map byte offsets back to cell columns. Cache matches per line and invalidate on terminal content or viewport changes.
- Render highlights in `xdrawline` via a small `vimatchstyle(x, y)` hook; render the Vi cursor by reusing `xdrawcursor` with the viewport position of the global cursor, hiding the normal cursor while Vi mode is active.
- Track the number of valid history lines in a small static counter updated alongside `tscrollup`/`tscrolldown` history copies, without changing scrollback storage layout.
- Keep the search prompt in `st.c` state and handle its keys before normal input; normal mode input path is untouched.

## Task List

### Phase 1: Foundation
- [x] Task 1: Vi state, toggle, cursor rendering, basic motions
  - Acceptance: `Ctrl+Shift+Space` toggles Vi mode with cursor at terminal cursor cell; `h/j/k/l`, arrows, `0/$/^`, `Home/End`, `H/M/L`, `g/G` move and clamp; `i`, `Ctrl+C` leave Vi mode and restore normal input.
  - Verify: build, existing tests, new `tests/vi-mode-check.sh` basic cases.
  - Files: `st.c`, `st.h`, `x.c`, `config.h`, `tests/vi-mode-check.sh`.
- [x] Task 2: Scrollback motions
  - Acceptance: `Ctrl+U/D` half page, `Ctrl+B/F` page, `Ctrl+Y/E` line scroll, `z` center work over history/screen and keep the Vi cursor visible.
  - Verify: build, focused vi-mode test cases, existing tests.
  - Files: `st.c`, `tests/vi-mode-check.sh`.

### Checkpoint: Foundation
- [x] Build passes and all existing tests pass.
- [x] Toggle, basic motions, and scrollback scrolling verified end-to-end.

### Phase 2: Search
- [x] Task 3: POSIX ERE search engine and prompt
  - Acceptance: `/` and `?` open incremental search over history+screen; smartcase; invalid regex is safe; `Enter` confirms, `Esc`/`Ctrl+C` cancel, `Ctrl+U` clear, `Ctrl+W` delete word, `Ctrl+P/N`/`Up/Down` browse search history; `n/N` wrap; visible matches and active match highlighted; `Ctrl+Shift+F/B` open search outside Vi.
  - Verify: build, focused vi-mode test cases, existing tests.
  - Files: `st.c`, `st.h`, `x.c`, `config.h`, `tests/vi-mode-check.sh`.
- [x] Task 4: Inline, semantic, bracket, and paragraph operations
  - Acceptance: `f/F/t/T/;/,` inline search; `*`/`#` semantic word search; `%` bracket match; `{`/`}` paragraph motions.
  - Verify: build, focused vi-mode test cases, existing tests.
  - Files: `st.c`, `tests/vi-mode-check.sh`.

### Checkpoint: Search and Motions
- [x] Search prompt, highlights, repeat search, and inline/semantic/bracket/paragraph operations pass tests.
- [x] No regressions in existing tests.

### Phase 3: Selection, URL, Final Verification
- [x] Task 5: Visual selection and yank
  - Acceptance: `v`, `V`, `Ctrl+V`, `Alt+V` selections; `y` copies and clears; `Y` copies to end of line; `Esc` clears selection without leaving Vi.
  - Verify: build, clipboard assertions in vi-mode test, existing tests.
  - Files: `st.c`, `x.c`, `tests/vi-mode-check.sh`.
- [x] Task 6: Open URL under Vi cursor
  - Acceptance: `Enter` opens an HTTP(S) URL under the cursor asynchronously via `xdg-open`; no-op when no URL.
  - Verify: build, test using a fake `xdg-open` in `PATH`, existing tests.
  - Files: `st.c`, `tests/vi-mode-check.sh`.
- [x] Task 7: Full regression and documentation
  - Acceptance: all existing tests plus `tests/vi-mode-check.sh` pass; spec/tasks updated; no artifacts committed.
  - Verify: `make clean && make` and all `./tests/*.sh`.
  - Files: `spec/SPEC-vi-mode.md`, `tasks/plan.md`, `tasks/todo.md`.

### Checkpoint: Complete
- [x] All success criteria in `spec/SPEC-vi-mode.md` verified.
- [x] Working tree clean, commits are atomic, no push performed.

## Risks and Mitigations
| Risk | Impact | Mitigation |
|------|--------|------------|
| Selection API is viewport-coordinate based | Offscreen selection/copy can misbehave | Sync from global anchor, clear selection when anchor is offscreen; test visible selection/copy |
| Wide/combining characters complicate regex byte-to-cell mapping | Wrong highlights/cursor columns | Build per-line cell/byte map and skip `ATTR_WDUMMY`; test with ASCII first, then Unicode case |
| History ring has no valid count | `g`/top searches include empty history slots | Track valid history count alongside copyhist scrolls without changing storage layout |
| Key dispatch intercepts normal input | Terminal becomes unusable or shortcuts break | Only intercept when Vi/search active; toggle/search shortcuts go through existing shortcut loop; run existing tests |
| POSIX ERE differs from Rust regex | Some Alacritty patterns unsupported | Document POSIX ERE limitation in spec; reject invalid patterns safely |
| Search cache stale after terminal output | Highlights/repeat search wrong | Invalidate on content mutations and scroll changes; recompute lazily |

## Open Questions
- None for V1; POSIX ERE + smartcase approved.
