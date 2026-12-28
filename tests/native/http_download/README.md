Offline tests for the engine's HTTP resource downloads. They compile the production
`src/engine/http_download_policy.cpp`, `src/engine/http_download_partial.cpp` and
`src/engine/http_download_steam.cpp` directly against a scripted `ISteamHTTP` and engine
host, and never open a socket, load a Steam provider or start the engine.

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
retry classification and HTML rejection matrix, answers to range requests, size checks,
FIFO scheduling with the exact retry budget, retry backoff and its cap, `Retry-After`
delay-seconds and IMF-fixdate parsing, localized decimal separators, byte accounting with
zero, understated and resumed sizes, the windowed speed and time left, status values and
the formatted numbers.

`partial_tests` covers the file that describes a partial download, `Content-Range` and
`Content-Length` parsing, and which `ETag` and `Last-Modified` values allow a download to continue.

`client_tests` covers request setup (headers, activity timeout, 64-bit context values),
the concurrency limit, saving and releasing on success, retries after `ioFailure` with an
invalid payload (resolved by call handle), 503 and send failures, retry waits and
`Retry-After` (seconds, dates measured from `Date`, the cap and unparsable values), permanent failures for
404, HTML pages, empty bodies, failed saves and requests that cannot be created, unknown
and stale completions, `Stop` and `Abandon` with requests in flight, missing Steam HTTP,
exactly one `retry` per batch, the console summary, and the status, primary and secondary
progress values. For interrupted downloads it covers retries, a new session, a crash, a
finished file that was not renamed yet, servers that ignore `Range` or `If-Range`, changed
files, wrong ranges, 416, missing validators, another server, bodies of the wrong length, a
full disk, failed renames, damaged partial files, two clients with one download directory,
error pages of any size, how much partial data a frame reads, which attempts use up a retry,
and progress with resumed bytes. It also covers a file whose size differs from the advertised
one: it waits in reserve until the game server delivers or refuses its own, and the host can
reject it before it gets its final name. Bodies that cannot be the file end after a limited
amount, and the files of a crashed replacement are removed.

`safe_path_tests` compiles the exact `IsSafeFileToDownload` body, extracted from
`src/engine/sv_main.cpp` when the fixture is configured, against small copies of the
engine string helpers. It covers ordinary names (spaces, dashes, subdirectories, UTF-8,
`!MD5` logos), names with `;`, `"`, line breaks or other control characters, the
existing path and extension rules, script extensions (matched whole, so `.json` stays
allowed), the names of partial files, and names too long for the filter's buffer. Names that a file system treats as
a denied one (other letter forms, ignored characters) are refused; other UTF-8 names are
not.

Limits: these tests use a synthetic clock and scripted responses. They do not cover
Steam's HTTP stack, real network stalls, the loading dialog, the server/map marks or the
engine host in `download.cpp`. In particular the fake host keeps files in memory; the real
file operations (append at an offset, write errors, the rename) are not exercised here.
Those are checked manually against a local HTTP server.
