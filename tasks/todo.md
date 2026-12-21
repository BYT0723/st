# Sixel Graphics Task List

- [x] Task 1: Add sixel DCS detection and bounded decoder in `st.c`/`st.h`.
- [x] Task 2: Render stored images in X11 pipeline and add `tests/sixel-check.sh` basic/color/transparency checks.
- [x] Task 3: Integrate lifecycle clearing for ED2, RIS, scroll, resize, and main/alt screens.
- [x] Task 4: Add malformed/oversized/clipping tests and run full suite.

## Checkpoints

- [x] After Tasks 1-2: `make clean && make` and basic sixel rendering pass.
- [x] After Tasks 3-4: lifecycle tests and all existing tests pass.
