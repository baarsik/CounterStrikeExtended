# Client redirect

A server can redirect a connecting client to an HLTV proxy, and the client then
refuses a server that is not one. This component extracts the production connect,
disconnect and redirect code and checks that the refusal applies only to the
redirect's own connection and its retries, not to a server the player chooses later.
Several redirects can wait in the command buffer, and each keeps its own check.

Network, sound, menu and server services are empty stand-ins. No socket is opened.

```sh
cmake -S tests/native/client_redirect -B build/client-redirect -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/client-redirect --parallel
ctest --test-dir build/client-redirect --output-on-failure
```

`CSE_CLIENT_SOURCE` can select a preserved `cl_main.cpp` for negative controls.
