# Spec Delta: Keyboard Input Protocols — V3

Status: implemented

Source spec: `spec/SPEC-terminal-protocols.md`

## Objective

Add the two dominant modern keyboard input protocols used by terminals such as kitty,
foot, WezTerm, Neovim, Helix and terminal multiplexers:

1. Kitty keyboard protocol: progressive enhancement flags, per-screen push/pop stacks,
   query, CSI u key event encoding, modifiers, event types, alternate keys, all-key
   reporting, text and serial numbers.
2. xterm `modifyOtherKeys`: runtime-set levels 0-3, query/reset, and the
   `CSI 27 ; modifier ; code ~` encoding for nominated ordinary keys.

Legacy key input remains byte-for-byte unchanged when both protocols are inactive.
No new dependencies, configuration options or UI widgets are added.

## Current Behavior

- X input handles only `KeyPress` (`kpress`); `KeyRelease` is ignored. Auto-repeat is
  indistinguishable from a fresh press.
- All keys are decoded with `XLookupString`/`XmbLookupString`, existing config key table
  (`kmap`), shortcuts, vi mode and Alt-as-ESC handling. There is no protocol-aware
  encoder and no key event state beyond X11 modifiers.
- All private-CSI prefixes other than DA2/version parsed by `csiparse` are ignored.
- `CSI > Ps m` / `CSI ? Ps m` key modifier resources are unsupported.

## New Behavior

### 1. Protocol state and control sequences

Implement three parser prefixes in addition to `?`/`>`: `=` and `<` for CSI u
requests. Existing `CSI u` (restore cursor) must remain unchanged.

**Kitty protocol state** is per screen (main and alternate screen each have their own
current flags and stack, depth 64):

- Supported flag mask: bits `1` disambiguate, `2` report_events, `4` report_alternates,
  `8` report_all_keys, `16` report_text, `32` report_serials. Stored flags are masked to
  `63`; unsupported bits are not reported by queries.
- `CSI = flags ; mode u` sets/updates active-screen flags. `flags` omitted = 0; `mode`
  omitted/1 = replace with `flags`; mode 2 = set bits in `flags`; mode 3 = reset bits in
  `flags`. Other modes are ignored.
- `CSI ? u` replies `CSI ? <flags> u` with the active-screen flags.
- `CSI > flags u` (flags omitted = 0) pushes the current active-screen flags on that
  screen's stack, evicting the oldest entry if full, then sets flags to `flags`.
- `CSI < number u` (number omitted/0 = 1) pops entries from the active-screen stack and
  restores the last popped value; if popping empties the stack, flags are reset to 0.
  Popping an already-empty stack leaves flags 0.
- Switching main/alternate screens preserves both screens' flag/stack state. `RIS`
  resets both screens' flags/stacks to 0.

**xterm modifyOtherKeys state** is global (level `0..3`, default `0`):

- `CSI > 4 ; level m` sets the level (values >3 clamp/ignore as invalid -> ignore).
  `CSI > 4 m` resets to 0. Optional subparameter syntax `CSI > 4 : mask ; level m` is
  accepted and the mask is ignored. Other `>` resource ids and `CSI > Ps n` are ignored.
- `CSI ? 4 m` replies `CSI > 4 ; <level> m`. Queries for other resource ids and unknown
  `>` CSI forms are silently ignored. Existing unknown-`>`-CSI no-op behavior remains.
- `RIS` resets modifyOtherKeys to 0.

**Priority:** shortcuts and vi mode keep first refusal exactly as today. Then active
kitty flags (non-zero on the active screen) use the kitty encoder; otherwise
modifyOtherKeys > 0 uses the xterm encoder for ordinary keys; otherwise existing legacy
handling is unchanged. Key releases are processed only by active protocol state and
never trigger shortcuts, vi actions, selection or legacy output.

### 2. Kitty Key Capture and Modifier Mapping

- Enable X11 detectable auto-repeat (`XkbSetDetectableAutoRepeat`) in xinit and handle
  `KeyRelease` alongside `KeyPress`. Track pressed keycodes to classify press, repeat and
  release (on platforms without detectable auto-repeat, a KeyRelease immediately followed
  by a KeyPress of the same keycode with identical timestamp is a repeat and suppresses
  the release).
- Derive:
  - unshifted key code: Unicode codepoint from the layout's level-0 keysym (fallback
    ASCII/keysym for C0 and functional keys);
  - shifted key code: level-1/shifted keysym Unicode codepoint when Shift is active
    (reported only when flag 4 and Shift active);
  - text codepoints: decimal Unicode scalar values of the UTF-8 text produced by
    `XmbLookupString`/`XLookupString`, excluding controls (`< U+0020`, C0/C1); empty for
    non-text keys;
  - modifier bits: Shift=1, Alt/Mod1=2, Ctrl=4, Super/Mod4=8, Hyper=Mod3=16, Meta/Mod5=32,
    CapsLock=64, NumLock/Mod2=128. Encoded parameter is `1 + bits`.
- Functional/non-text keys use the kitty functional code table (PUA values 57358-57454
  for locks, print/pause/menu, F13-F35, keypad keys, media keys and left/right modifier
  keys; C0 codes Escape=27, Enter=13, Tab=9, Backspace=127). For modifier key events, the
  key's own modifier bit is set on press/repeat and cleared on release unless another
  key for the same modifier is still held.
- `report_all_keys` (8) implies disambiguating all keys and reporting events for every
  key, including text keys, Enter/Tab/Backspace and modifier keys. Lock bits (Caps/Num)
  are reported only when flag 8 is active (for text keys and all-key mode).

### 3. Kitty Key Encoding

Central form (all fields decimal; optional fields omitted unless required):

```
CSI key[:shifted] ; modifiers[:event-type] ; text-codepoints ; serial u
```

- `key` is the unshifted/lowercase layout-unshifted codepoint, or functional code.
  `shifted` is appended only with flag 4 when Shift is active (e.g. `97:65`).
  Base-layout alternate key field is deferred (no base-layout field emitted).
- `modifiers` is `1 + bits`; omitted/default when 1. Event type is `1` press (default),
  `2` repeat, `3` release, appended after `:`; a release/repeat with no modifiers must
  emit `1:3`/`1:2` explicitly. Repeat/release are emitted only with flag 2, except that
  Enter/Tab/Backspace releases require flag 8 as well. Without flag 2, repeats are
  reported as presses and releases are suppressed.
- Flag 1 disambiguate: Escape, Alt+key, Ctrl+key, Ctrl+Alt+key, Shift+Alt+key and other
  non-legacy modifier combinations of ASCII text keys are reported as CSI u instead of
  legacy bytes (`ctrl+c` -> `CSI 99;5u`, Alt+a -> `CSI 97;3u`, Ctrl+Shift+a -> `CSI 97;6u`,
  Esc -> `CSI 27u`). Plain/shift-only text keys remain legacy UTF-8 unless flag 8.
  Enter/Tab/Backspace remain legacy bytes (0x0d, 0x09, 0x7f) unless flag 8.
- Non-text keys with flag 1 or 8 use kitty functional escapes instead of legacy
  `SS3`/xterm forms:
  - arrow/Home/End: `CSI A/B/C/D/H/F`; F1/F2/F4/F3: `CSI P`, `CSI Q`, `CSI 13~`,
    `CSI S` (plain, no parameters); F3 uses `13~` to avoid cursor-position conflict;
  - Insert/Delete/PageUp/PageDown: `CSI 2~`, `CSI 3~`, `CSI 5~`, `CSI 6~`;
  - F5-F12: `15~`, `17~`, `18~`, `19~`, `20~`, `21~`, `23~`, `24~`; Menu `29~`.
  - With modifiers/event/serial, final-letter keys use
    `CSI 1 ; modifiers[:event] <final>` and `~` keys use
    `CSI number ; modifiers[:event] ~`. With serial (flag 32), preceding fields are
    present and text is empty: `CSI 1;1;;12A`, `CSI 5;2;;13~`, `CSI 97;5;;11u`.
- Flag 4 adds shifted alternate key fields only to already escape-encoded CSI u events;
  it never causes more events to be escaped.
- Flag 8 reports all keys as escapes, no raw UTF-8 text: plain `a` -> `CSI 97u`;
  with flag 16 text included: `a` -> `CSI 97;1;97u`, Shift+a with flag 4+8+16 ->
  `CSI 97:65;2;65u`; with flag 8 modifier press -> `CSI 57441;2u` (Left Shift).
- Flag 16 report_text adds colon-separated text codepoints after the second semicolon
  (only meaningful with flag 8; empty field retained when serial is present).
- Flag 32 appends a serial as the fourth field to every escape-encoded key event
  (shared counter starting at 1 after RIS, wrapping 1..2147483647, shared with future
  mouse serials). Legacy bytes (including legacy text and Enter/Tab/Backspace) have no
  serial.

### 4. xterm modifyOtherKeys encoding

For ordinary keys (printable/space/Enter/Tab/Backspace/Escape) when active and no kitty
flags are set:

```
CSI 27 ; modifier ; code ~
```

- `modifier` = `1 + shift/alt/ctrl/super/hyper/meta bits` (lock bits excluded), the same
  bit values as kitty. `code` is the Unicode/ASCII codepoint of the key with Shift
  applied (Shift+a/Tab -> 65/9, Alt+a -> 97, Space -> 32); unsupported non-encodable keys
  fall back to legacy behavior.
- Level 1: Shift-only/Ctrl-only and unmodified keys keep legacy behavior. If Alt, Super,
  Hyper or Meta is active, encode with all active modifiers, e.g. Alt+a ->
  `CSI 27;3;97~`, Alt+Tab -> `CSI 27;3;9~`, Alt+Shift+a -> `CSI 27;4;65~`.
- Level 2: any active modifier encodes the ordinary key (Shift+a -> `CSI 27;2;65~`,
  Ctrl+a -> `CSI 27;5;97~`, Alt+a -> `CSI 27;3;97~`, Shift+Tab -> `CSI 27;2;9~`);
  unmodified ordinary keys stay legacy.
- Level 3: unmodified ordinary keys are encoded too (`a` -> `CSI 27;1;97~`,
  Space -> `CSI 27;1;32~`, Shift+a -> `CSI 27;2;65~`).
- Functional/cursor keys keep legacy encodings under modifyOtherKeys (only kitty flags
  change them). No release events are emitted. Unknown resource ids are ignored.
- Existing `formatOtherKeys` CSI u variant and other modifier resource ids are deferred.

### 5. Deferred by this change

- Kitty base-layout alternate key field, arbitrary XKB layouts beyond current XKB
  level-0/1 lookup, URL protocol key serial sharing with mouse events, and media-key
  variations not available as X keysyms.
- xterm other `XTMODKEYS` resources (`modifyKeyboard`, `modifyCursorKeys`,
  `modifyFunctionKeys`, `modifyKeypadKeys`, `modifyModifierKeys`, `modifySpecialKeys`),
  `formatOtherKeys`, resource disable `CSI > Ps n`, and `modifyOtherKeys` for
  non-ordinary/function keys.
- Kitty protocol in mouse events (no mouse serial integration yet), kitty keypad
  legacy-equivalence edge cases beyond the mapped X keysyms, and dead-key/IME
  composition protocol extensions.

## Success Criteria

- `make clean && make` builds with no new warnings or dependencies.
- All 14 existing test scripts pass unchanged.
- Extend `tests/terminal-queries-check.sh` (or cover in the new keyboard test) asserting:
  - `CSI ? u` reports 0 by default; `CSI = 1;1u` -> query `CSI ? 1u`; mode 2 set/leave,
    mode 3 reset/leave; unsupported bits masked; push/pop stack and main/alternate
    independent state; pop-to-empty resets 0; RIS clears all.
  - `CSI ? 4 m` default `CSI > 4 ; 0 m`; set/reset/query levels 0-3; mask subparameter
    accepted; unknown resource query and unknown `>` CSI forms produce no reply/stderr.
- New `tests/keyboard-protocols-check.sh` (isolated Xvfb, default display `:85`) passing:
  - Legacy regression with no protocol active: plain text, Ctrl+C (`0x03`), Alt+a
    (ESC prefix), arrows and Enter/Tab/Backspace behave as before.
  - Kitty disambiguate: Esc, Ctrl+C, Alt+a, Ctrl+Shift+a, Shift+Arrow; Enter/Tab/Backspace
    stay legacy; legacy lock bits not reported for text keys.
  - Kitty all-keys/text/alternates: `a`, Shift+a with flags 4+8+16, Left Shift modifier
    press, functional key encodings and no raw text bytes.
  - Kitty events: press/release for escaped keys with flag 2, repeat event with
    detectable auto-repeat (or synthetic equivalent), Enter/Tab/Backspace release only
    with flag 8, repeat treated as press without flag 2.
  - Kitty serials: ascending serial fields on CSI u and functional escapes, empty text
    field present, no serial on legacy bytes, counter reset by RIS.
  - modifyOtherKeys levels 1/2/3 exact sequences for Alt+a, Alt+Tab, Shift+a, Ctrl+a,
    Shift+Tab, Space, plain keys and functional arrow; kitty flags override
    modifyOtherKeys; reset/RIS returns to legacy.
  - Existing shortcut/vi/selection behavior remains reachable when protocols are off and
    shortcuts still take precedence when on.
- `tests/*.sh` full suite passes (14 existing + new keyboard test).

## Boundaries

- Always: bound all protocol stacks/tables (stack depth 64, serial range), validate
  numeric parameters, keep legacy output identical with protocols inactive, add focused
  regression tests before implementation, commit tests with code.
- Ask first: new config/dependency, changing shortcut/vi matching, adding mouse-event
  protocol extensions, or changing default legacy behavior.
- Never: force new key encoding unless requested by active protocol sequence, report
  unsupported kitty flags, emit unbounded escape sequences, or break `CSI u` restore
  cursor parsing.

## Open Questions

None blocking. Assumptions requiring approval:

1. Kitty flags/stacks are per-screen with depth 64; base-layout alternate key reporting
   and mouse serial sharing are deferred, while all six flags (including serials,
   alternates with shifted key, text, events) are supported for key events.
2. Under kitty flags 1/8, non-text functional keys use canonical kitty CSI forms with
   plain arrows/Home/End/F1-F4 as documented in section 3; Enter/Tab/Backspace remain
   legacy unless flag 8.
3. modifyOtherKeys is a single global level (0-3, reset by RIS), applies to ordinary keys
   only, and levels 2/3 encode shifted ordinary keys using the shifted codepoint; kitty
   flags take precedence over modifyOtherKeys. Optional mask subparameter and
   `formatOtherKeys` variant are deferred except accepting/ignoring the mask syntax.
