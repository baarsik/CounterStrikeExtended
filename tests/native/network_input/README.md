# Network input limits

Offline checks of engine code that handles data from any address. No socket is opened.

- `split_packet_tests` compiles the exact `NET_GetLong` body and state from
  `src/engine/net_ws.cpp`: lost, repeated and reordered parts, parts from another
  address, and invalid part numbers and counts.
- `info_string_tests` compiles the complete `src/engine/info.cpp`: strings that end
  inside a key of any length, ordinary edits, and full strings with only important keys.
- `ip_rate_limit_tests` compiles the complete `src/engine/ipratelimit.cpp` with a
  controlled clock and the tree's index assertions: expired entries among fresh ones,
  the limits per address and for all addresses, and 300,000 different addresses.

```sh
cmake -S tests/native/network_input -B build/network-input -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCSE_NETWORK_INPUT_SANITIZERS=ON
cmake --build build/network-input
ctest --test-dir build/network-input --output-on-failure
```

`-DCSE_ENGINE_SOURCES=<directory>` compiles these three files from another directory.
