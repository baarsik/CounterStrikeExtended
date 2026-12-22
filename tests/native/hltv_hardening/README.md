# HLTV proxy network and input checks

The fixture compiles the complete production socket, channel, client, proxy, director and text sources of the HLTV
proxy against small fakes for the system, world, server and network. Socket calls go to the controlled functions of
`../hltv_socket`, so no real socket is opened. Each scenario runs in its own process: malformed and repeated packets,
client commands, connection requests, remote administration, queries and director commands, together with the ordinary
traffic of stock peers that must stay unchanged.

```sh
cmake -S tests/native/hltv_hardening -B build/hltv-hardening -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCSE_NATIVE_THIRD_PARTY_PREFIX="$PWD/src/external/installed/cse-arm64-macos" -DCSE_HLTV_HARDENING_SANITIZERS=ON
cmake --build build/hltv-hardening --parallel 4
ctest --test-dir build/hltv-hardening --output-on-failure
```
