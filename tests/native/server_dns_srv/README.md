# Server address SRV records

The fixture compiles the actual `src/common/server_dns_srv.cpp` used by the engine's
`connect` command and the server browser's Add Server dialog. It does not query DNS.

- `candidates`: only `host.domain` text without a port is looked up; numeric IPv4
  addresses, single-label names, `host:port` and names with command separators are not.
- `parse`, `compression`: SRV answers are read from DNS responses, including compressed
  owner and target names; other record types are ignored.
- `rejected`: root (`.`) targets, zero ports and targets that are not plain host names,
  such as `evil;quit`, are skipped, because the target becomes console command text.
- `malformed`: truncated messages, error responses, label overruns and compression
  pointer loops fail without reading outside the message.
- `selection`, `weights`: RFC 2782 selection uses the lowest priority and distributes
  picks by weight; zero-weight records are chosen only when every weight is zero or
  the random value lands on them.

Release/Debug profiles are explicit; optional ASan/UBSan uses `CSE_ENABLE_SANITIZERS=ON`.

```sh
cmake -S tests/native/server_dns_srv -B build/server-dns-srv -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCSE_ENABLE_SANITIZERS=ON
cmake --build build/server-dns-srv
ctest --test-dir build/server-dns-srv --output-on-failure
```
