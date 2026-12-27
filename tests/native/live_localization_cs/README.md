# CS live localization native checks

Run from the repository root:

```sh
python3 tests/native/live_localization_cs/run.py
python3 tests/native/live_localization_cs/compile_production.py
```

`run.py` compiles ASan/UBSan binaries below `build/live-localization`, or the folder passed with `--evidence`. The shared snapshot test includes the real header; the remaining fixtures extract the actual production owning methods without rewriting their bodies, providing controlled catalogue/font/UI dependencies. They check:

- borrowed text lifetime, explicit catalogue/literal provenance, copy/move and style/timing preservation;
- active HUD hint ownership, preserved deadline/style and literal network `#` payload;
- center text translation without renewed expiry/position or translated player names,
  including every item-title argument used by `Alias_Not_Avail` buy errors;
- visible structured chat/radio templates with original names/body, unchanged scroll timer/flags, and preserved plain history;
- completed legacy menus versus incomplete packet assembly, unchanged valid slots/deadline;
- status text translation without changing pointed player, health or health-display expiry;
- bounded title expansion when a translation exceeds the caller's buffer;
- separate connect, team-join and scoring console lines from bundled Russian titles,
  through the actual cold/live title parsers, engine lookup and CS TextMsg consumer;
- identical final LF/CRLF title separators, stripped argument separators and unchanged literal console fragments;
- server text used as a message format: network text messages and chat words that name localized strings
  cannot add arguments, and every bundled title and translation still formats as before;
- nested command menu text refresh preserving objects, actions, active selection and popup visibility.

The bounded text fixture first reproduced an ASan stack overflow in the previous production implementation. Snapshot/menu/chat additions were preceded by missing-feature checks. These tests do not write user settings and do not send gameplay/network commands.

`compile_production.py` reuses the existing macOS compile database and warning flags for changed CS translation units, removes object output/compile actions, and adds `-fsyntax-only`. `--database` accepts another existing compile database. It never configures/builds or invokes Ninja. Its TU list/result is written to `build/live-localization/cs-syntax-results.txt`.

These fixtures and syntax checks do not establish live game acceptance. Engine/font transaction behavior and interactive match/menu tests remain integration checks.

`viewport_tests.py` executes the actual viewport refresh dispatcher before a map,
in an active session, and after a disconnect. Presentation callbacks still run,
while the gameplay spectator update is forbidden: its settings checks require a
live local entity and can change spectator state. The native main-menu regression
also switches Russian ↔ Polish without loading a map.

`spectator_tests.py` executes the real spectator formatter and replay methods.
It checks unchanged-mode map/count/player captions, owned inputs after their
original buffers are overwritten, cold/post-disconnect replay, literal balance
overrides, quiet combo updates, row identity/selection and destructor cleanup.

The same fixture executes the actual spectator activation and visible think methods.
It covers a caption cleared when the panel opens, player info arriving afterward,
health changes without a camera change, the highest valid player slot and quiet
caption updates that retain open menu rows/selection. Hidden panels must not query
disconnected client state.

`local_hint_tests.py` runs the actual VGUI `DuckMessage` producer, client interface bridge,
HUD message queue and glyph-rendering methods. Local hints must resolve their title and
translate during drawing and live language changes, preserving their colors, placement,
duration and existing team-suppression rules. Named server hints keep their normal title
lookup; unknown local keys and director/demo-style messages retain literal text, even
when their names or bodies resemble known catalogue entries.
