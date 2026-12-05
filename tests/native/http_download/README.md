Offline tests for the engine's HTTP resource downloads. They compile the production
`src/engine/http_download_policy.cpp` directly and never open a socket, load a Steam
provider or start the engine.

```sh
cmake -S tests/native/http_download -B build/http-download-tests -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/http-download-tests
ctest --test-dir build/http-download-tests --output-on-failure
```

For AddressSanitizer and UndefinedBehaviorSanitizer (Clang or GCC):

```sh
cmake -S tests/native/http_download -B build/http-download-tests-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCSE_HTTP_DOWNLOAD_SANITIZE=ON
cmake --build build/http-download-tests-asan
ctest --test-dir build/http-download-tests-asan --output-on-failure
```

`policy_tests` covers cvar clamping, base-URL normalization and percent-encoding, the
retry classification and HTML rejection matrix, FIFO scheduling with the exact retry
budget, byte accounting with zero and understated sizes, the windowed speed and time
left, status values and the formatted numbers.

Limits: these tests use a synthetic clock and scripted responses. They do not cover
Steam's HTTP stack, real network stalls, the loading dialog or the engine's file system;
those are checked manually against a local HTTP server.
