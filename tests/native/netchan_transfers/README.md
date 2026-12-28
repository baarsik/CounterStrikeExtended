# Network channel file transfers

Compiles the complete `src/engine/net_chan.cpp` against an in-memory filesystem,
allocator and packet sink, and drives it through its public functions. No socket
is opened.

- `file-fragments`, `buffer-fragments`: fragment sizes, order and contents, with
  files and logos shorter than the transfer name;
- `waiting-files`, `queue-limits`: repeated requests stay queued and arrive in
  order, waiting files hold no fragments, and requests above the limits are refused;
- `refused-files`, `vanished-files`, `stopped-transfers`: directories, missing files
  and files that become shorter report a failed transfer and leave the channel usable;
- `reserved-files`: a file the client cannot store counts as received when an HTTP copy
  is in reserve;
- `compressed-copies`: complete `.ztmp` copies are used, partial ones are removed;
- `shared-message`: a message sent to several channels keeps its text.

```sh
cmake -S tests/native/netchan_transfers -B build/netchan-transfers -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCSE_NETCHAN_TRANSFER_SANITIZERS=ON
cmake --build build/netchan-transfers
ctest --test-dir build/netchan-transfers --output-on-failure
```

Add `-DCSE_NATIVE_THIRD_PARTY_PREFIX=<path>` when the native dependencies are not in
the default location.

`--transcript <file>` writes every packet of 400 random sessions with files, logos,
messages and packet loss. To check that a change keeps the bytes on the wire, build a
second copy with `-DCSE_NETCHAN_SOURCE=<earlier net_chan.cpp>` and compare the two files.
The sessions avoid files shorter than the transfer name.
