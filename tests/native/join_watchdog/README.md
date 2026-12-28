# Join watchdog

The client recovers when joining a server stalls although packets keep arriving. Two programs cover it:

- `policy_tests` compiles `src/engine/join_watchdog.h` and drives it with a server that answers every packet: slow
  joins and downloads, frames that block for minutes, a silent server, each repeated request, the reconnects and the
  end after the last attempt.
- `client_tests` compiles the client's side, extracted from `cl_main.cpp`, on top of stand-ins for the network channel
  and the console. It checks which values count as progress, which command each stage sends, and that demos, multicast,
  local servers and finished joins are left alone.

No socket is opened.

```sh
python3 tools/test.py native/join_watchdog
```
