# Spec: Alacritty-style Vi Mode — V1

## Objective
Add a keyboard-driven Vi mode to this st fork, modeled on Alacritty's default Vi mode, so the user can navigate scrollback, search terminal history, select text, and copy it without leaving the keyboard.

Primary user flow: press `Ctrl+Shift+Space` to enter Vi mode, move through scrollback, press `/` or `?` to search history, press `n`/`N` to jump between matches, select with `v`/`V`/`Ctrl+V`/`Alt+V`, press `y` to copy and clear the selection, and press `i`, `Ctrl+C`, or `Ctrl+Shift+Space` to leave Vi mode.

Success means the core Alacritty Vi mode flow works in this st fork without changing normal terminal input when Vi mode is inactive, and without regressing the existing five test scripts.

## Assumptions
1. The feature targets the normal screen and existing scrollback (`term.hist`, `HISTSIZE=10000`); alternate-screen scrollback is not searched.
2. `Ctrl+Shift+Space` uses the existing `TERMMOD` (`ControlMask | ShiftMask`) definition in `config.h`.
3. Search uses Alacritty-style smartcase (case-insensitive unless the pattern contains an uppercase character) and POSIX ERE via libc `<regex.h>`; invalid expressions produce no matches rather than crashing.
4. Vi mode is a terminal-local overlay state; it does not alter PTY data or shell input until the mode is exited.
5. Existing mouse shortcuts, live theme reload, OSC color queries, mode 2031, and `_NET_WM_ICON` behavior remain unchanged.

## Tech Stack
- C99 (`c99`, existing `Makefile` and `config.mk`)
- X11 / Xlib / Xft / fontconfig / harfbuzz (existing st dependencies)
- Shell tests using `Xvfb`, `xrdb`, `xdotool`, `cc`, `make`, and `python3-Xlib`

## Commands
- Build: `make clean && make`
- Tests: `./tests/*.sh` (existing scripts: `osc-color-query-check.sh`, `color-scheme-notify-check.sh`, `live-theme-reload-check.sh`, `net-wm-icon-check.sh`, `placement-strategy-check.sh`)
- New test: `./tests/vi-mode-check.sh`
- Lint/typecheck: none configured in this repository

## Project Structure
- `st.c` — terminal state, scrollback/history traversal, Vi mode state, search state and matching
- `x.c` — X key event dispatch, Vi mode cursor/selection rendering, clipboard/copy integration
- `config.h` — default `Ctrl+Shift+Space` binding and any Vi-mode configuration
- `tests/` — shell regression tests; add `tests/vi-mode-check.sh`
- `spec/SPEC-vi-mode.md` — this specification

## Code Style
Follow the existing st C style: two-space indentation, K&R braces, static function declarations near the top of the owning file, lowercase names, and no new external dependencies.

Example style:

```c
static void
vitoggle(void)
{
	vi.active = !vi.active;
	if (vi.active)
		vi.cursor = term.c;
	else
		vireset();
}
```

## Testing Strategy
Add `tests/vi-mode-check.sh` using an isolated `Xvfb` display and a temporary `st` instance. The test should:
1. Launch `st` running a helper that prints deterministic lines to scrollback and waits.
2. Send `Ctrl+Shift+Space` and assert Vi mode is active (cursor/selection rendering or mode behavior observable through the terminal/X selection).
3. Exercise motions (`h/j/k/l`, `w/b/e`, `W/B/E`, `0/$`, `H/M/L`, `g/G`, `%`, `{/}`, scrolling), inline/semantic search (`f/F/t/T/;/,`, `*`/`#`), and `/`/`?` search (`n/N`) with search-mode editing (`Enter`, `Esc`, `Ctrl+U`, `Ctrl+W`, search history).
4. Exercise `v`/`V`/`Ctrl+V`/`Alt+V`, `y`/`Y` copy, and `Esc` selection clear; verify copied text via X selection.
5. Verify `i`, `Ctrl+C`, and `Ctrl+Shift+Space` leave Vi mode and normal typing reaches the PTY again, and `Enter` URL opening uses `xdg-open` without blocking the terminal.

Tests must be deterministic, clean up `Xvfb`/`st` processes, and avoid depending on a window manager. Existing tests must continue to pass.

## Boundaries
- Always: run `make clean && make` and all `./tests/*.sh` before committing; keep normal terminal input untouched when Vi mode is inactive; clean up test processes; update tests for every behavior change.
- Ask first: adding a new dependency, changing existing default shortcuts other than adding the Vi mode binding, changing scrollback size or scrollback storage layout, or adding runtime configuration outside `config.h`.
- Never: commit build artifacts, break existing tests to fit the implementation, remove existing shortcuts, or modify unrelated source files.

## Success Criteria
- `Ctrl+Shift+Space` toggles Vi mode; entering places the Vi cursor at the current terminal cursor cell and leaving restores normal terminal input.
- Vi mode supports `h/j/k/l`, arrow keys, `w/b/e`, `W/B/E`, `0/$/^`, `Home/End`, `H/M/L`, `g/G`, `Ctrl+u/d/b/f/y/e`, `z`, and page scrolling over scrollback.
- Vi mode supports `f/F/t/T/;/,` inline search, `*`/`#` semantic search, `%` bracket matching, and `{/}` paragraph motions.
- `/` and `?` open incremental search forward/backward over history and current screen; `Enter` confirms, `Esc`/`Ctrl+C` cancels, `Ctrl+U` clears, `Ctrl+W` deletes a word, `Ctrl+P/N` and `Up/Down` navigate search history, and `n`/`N` move between matches with wrap-around.
- `v` toggles character selection, `V` line selection, `Ctrl+V` block selection, and `Alt+V` semantic word selection; `y` copies the selection to the clipboard and clears it; `Y` copies from the Vi cursor to the end of the line; `Esc` clears selection without leaving Vi mode.
- `Enter` opens the URL under the Vi cursor when one is present (using `xdg-open` asynchronously), and is a no-op otherwise.
- Search highlights visible matches and clearly marks the active match; invalid regex input does not crash.
- `Ctrl+Shift+F` and `Ctrl+Shift+B` open normal search forward/backward outside Vi mode with the same search state, matching Alacritty defaults.
- Existing five test scripts and the new `tests/vi-mode-check.sh` pass.

## Out of Scope (Deferred)
- Full Alacritty configuration language or runtime keybinding remapping; bindings stay in `config.h`.
- Multi-window/tab features, font/theme changes, and non-X11 backends.
- Persistent search history across st restarts.

## Open Questions
None. V1 uses POSIX ERE via libc `<regex.h>` with smartcase.
