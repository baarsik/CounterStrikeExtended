Checks the pinned native bzip2 provider that Core and the HLTV proxy link for
split-packet compression. It is the same `BZip2::BZip2` archive the engine and
dedicated server use, loaded from `CSE_NATIVE_THIRD_PARTY_PREFIX`.

The fixture emits 48 deterministic compressed records, covering empty, byte
cycle, zero and seeded payloads across both 100 kB and 900 kB block sizes. Each
record decodes through both decompressor modes. An owned build-directory file
also exercises chunked stdio writes, close counters and reads. A one-byte stream
with its selector count rewritten to zero and to the largest 15-bit value must be
rejected by both decompressor modes (CVE-2019-12900).

```sh
cmake -S tests/native/hltv_bzip2 -B build/hltv-bzip2 -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCSE_NATIVE_THIRD_PARTY_PREFIX=/absolute/native/prefix
cmake --build build/hltv-bzip2
ctest --test-dir build/hltv-bzip2 --output-on-failure
```

On Apple Silicon add `-DCSE_TARGET_ARCH=arm64 -DCMAKE_OSX_ARCHITECTURES=arm64
-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0`; on Windows use the matching MSVC target
environment and `-DCSE_TARGET_ARCH=x86` or `x64`. Compare `vectors.bin` and
`owned-stream.bz2` byte-for-byte across builds. `-DCSE_HLTV_BZIP2_SANITIZERS=ON`
instruments the fixture, not the prebuilt provider. No network, provider or game
process runs in this fixture; compressed packet and full-game acceptance are
separate gates.
