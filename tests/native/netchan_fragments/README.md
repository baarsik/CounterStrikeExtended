# Network channel fragment validation

Checks the production header `src/engine/net_chan_fragments.h`, which
`Netchan_Validate` and `Netchan_CopyFileFragments` use to reject fragment
headers from an untrusted peer before reassembly. Covered inputs:

- streams that end past the packet, overlap, or appear out of stream order
  (the latter previously drove the second stream's offset negative and wrote
  before `net_message_buffer`);
- negative or oversized offsets and lengths;
- fragment numbers of zero, numbers above the count, and counts above the
  per-stream limits for normal messages, server uploads and client downloads;
- the declared file-size limits for custom resources and downloads; downloads
  may exceed the 24-bit resource-list size because servers can raise
  `sv_filetransfermaxsize`.

The fixture does not send packets or exercise `Netchan_Process` itself.

```sh
cmake -S tests/native/netchan_fragments -B build/netchan-fragments -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/netchan-fragments
ctest --test-dir build/netchan-fragments --output-on-failure
```
