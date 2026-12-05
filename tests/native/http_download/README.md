Offline tests for the engine's HTTP resource downloads. They compile the production
`src/engine/http_download_policy.cpp` and `src/engine/http_download_steam.cpp` directly
against a scripted `ISteamHTTP` and engine host, and never open a socket, load a Steam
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

`client_tests` covers request setup (headers, activity timeout, 64-bit context values),
the concurrency limit, saving and releasing on success, retries after `ioFailure`, 503
and send failures, permanent failures for 404, HTML pages, empty bodies, short writes and
requests that cannot be created, unknown and stale completions, `Stop` with requests in
flight followed by a late completion, missing Steam HTTP, exactly one `retry` per batch,
the console summary, and the status, primary and secondary progress values.

Limits: these tests use a synthetic clock and scripted responses. They do not cover
Steam's HTTP stack, real network stalls, the loading dialog or the engine's file system;
those are checked manually against a local HTTP server.
