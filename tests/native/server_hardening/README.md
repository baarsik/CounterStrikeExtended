# Server input

This component extracts the production functions that a server runs on input from
remote clients, maps and game libraries, and calls them with malformed, repeated
and valid input. It covers voice, move and resource-list messages, `connect`,
`spawn`, `pause`, `status` and rcon, player names, challenges, address filters,
message registration, reliable broadcasts, full broadcast and spectator datagrams, ambient sounds, camera
changes before a client connects and the view it gets when it spawns, resource tables, light styles and hulls
without clip nodes. It also covers the rate of the updates that a player gets, and the moves that are replayed after
real and faked packet loss, and the hash by which other players mute a player. It also checks the flags of the
registered server commands, the values written to the configuration file and the size of `serverinfo`.

Network, Steam, file and game library services are small stand-ins in `engine.cpp`.
No socket, game or Steam session is opened.

```sh
cmake -S tests/native/server_hardening -B build/server-hardening -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCSE_SERVER_SANITIZERS=ON
cmake --build build/server-hardening --parallel
ctest --test-dir build/server-hardening --output-on-failure
```

`CSE_SERVER_ENGINE` can select a preserved engine source directory for negative
controls.
