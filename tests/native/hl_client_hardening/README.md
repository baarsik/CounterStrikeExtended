# Half-Life client input handling

`hl_client_tests` runs production message handlers and helpers of the Half-Life client on data that a server, a map or
a text file supplies. `extract.py` copies the function bodies, and the test supplies small stand-ins for the engine and
the HUD. `hl_renderer_tests` (macOS only) links the production studio model renderer and gives it small models with one
malformed field each.

```sh
cmake -S tests/native/hl_client_hardening -B build/hl-client-hardening -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/hl-client-hardening --parallel
ctest --test-dir build/hl-client-hardening --output-on-failure
```

Every scenario also checks well-formed input, which must keep its result. AddressSanitizer and
UndefinedBehaviorSanitizer are on by default with Clang and GCC.
