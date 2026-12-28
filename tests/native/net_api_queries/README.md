# Network API queries

Compiles the complete `src/engine/net_api.cpp` with the production info strings and drives the requests
of the client's `net_api_t` through its public functions. Allocator, message reading and packet
sending are stand-ins. No socket is opened.

- `responses`, `server-list`, `multiple-responses`, `timeouts`: contents and order of ordinary
  responses, and which requests stay registered;
- `timeout-*`, `response-*`, `list-*`: a callback cancels its own request, another one or all of them,
  sends requests, or shuts the interface down;
- `reused-address*`: a request that takes the memory of a canceled one is not mistaken for it.

```sh
cmake -S tests/native/net_api_queries -B build/net-api-queries -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCSE_NET_API_SANITIZERS=ON
cmake --build build/net-api-queries --parallel
ctest --test-dir build/net-api-queries --output-on-failure
```

`tools/test.py` always turns the sanitizers on for macOS. `CSE_NET_API_SOURCE` can select a preserved
`net_api.cpp` for negative controls.
