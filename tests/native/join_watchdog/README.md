# Join watchdog

The client recovers when joining a server stalls although packets keep arriving. Two programs cover it:

- `policy_tests` compiles `src/engine/join_watchdog.h` and drives it with a server that answers every packet: slow
  joins and downloads, frames that block for minutes, a silent server, each repeated request, the reconnects and the
  end after the last attempt.
- `client_tests` compiles the client's side on top of stand-ins. `extract.py` takes it from the sources unchanged,
  together with the production functions that drive it: `CL_ReadPackets` and `CL_ConnectClient` from `cl_main.cpp` and
  `Host_Reconnect_f` from `host_cmd.cpp`. The tests check which values count as progress, which command each stage
  sends, that a new connection and a server's `reconnect` start over, and that demos, multicast, local servers and
  finished joins are left alone.

The network channel, message parser, `connect` and `retry` commands, console and loading dialog are stand-ins. So the
tests do not show that the engine executes the queued `retry`, or how a server answers the repeated requests.

No socket is opened.

```sh
python3 tools/test.py native/join_watchdog
```
