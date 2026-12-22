# Counter-Strike client messages and text files

Compiles the bodies of the production message handlers and text parsers listed in `extract_sources.py`, with the HUD,
the engine functions and the VGUI menu replaced by small stubs.

```sh
cmake -S tests/native/cs_client_messages -B build/cs-client-messages -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/cs-client-messages --parallel
ctest --test-dir build/cs-client-messages --output-on-failure
```

A user message may be shorter than its handler expects; every read past its end returns -1. The cases send complete
messages, which must keep their effect, and short or out-of-range ones, which must not touch anything outside the
handler's arrays. The text cases use names, map keys, buy lists and command menus longer than the client's buffers,
with quotes or line breaks inside a word, or without their closing brace.
