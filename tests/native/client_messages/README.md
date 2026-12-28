# Client messages

This component extracts the production functions that a client runs on messages
from a server and on demo files, and calls them with malformed, truncated and
valid input. It covers packet entities, delta descriptions, baselines, client
data, sounds, player information, pings, light styles, server information,
events, resource and consistency lists, text messages, player prediction and
demo copying. `cs-delta-table` loads the `delta.lst` that Counter-Strike servers
use and checks that weapon timers and entity flags reach the client unchanged;
it needs the ReGameDLL submodule. `reserved-download` and `reserved-map` cover the
HTTP copy that replaces a file the server refuses to send, and that a map with
another checksum is dropped before it gets its final name. `delta.cpp` and the
message readers and writers are complete.

The renderer, sound, network, file and client library services are small
stand-ins in `engine.cpp`. No socket, game or Steam session is opened. Message
buffers are allocated close to their size, so sanitizers see reads past the end.

```sh
cmake -S tests/native/client_messages -B build/client-messages -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug -DCSE_CLIENT_SANITIZERS=ON
cmake --build build/client-messages --parallel
ctest --test-dir build/client-messages --output-on-failure
```

`CSE_CLIENT_ENGINE` can select a preserved engine source directory for negative
controls.
