# Server addresses by DNS name

## SRV records

The `connect` command and the server browser's **Add Server** dialog look up a DNS SRV
record when a server is given as a host name without a port
([ValveSoftware/halflife#193](https://github.com/ValveSoftware/halflife/issues/193)).
For `connect play.example.com` the client queries:

```
_hlds._udp.play.example.com. 3600 IN SRV 0 5 27016 cs1.example.com.
```

and connects to `cs1.example.com:27016`. Server operators can move a server to another
host or port by changing the record; players keep typing the same name.

- Only names with at least one dot and no port are looked up. `host:port`, numeric
  addresses, `localhost`, `local` and the `connect <number>` server-cache shortcut are
  unchanged.
- With several records, the lowest priority wins and records of that priority are
  chosen at random in proportion to their weight (RFC 2782). The client connects to one
  record; it does not try the others if that server does not answer.
- Without a usable record, the name resolves to its address as before, on port 27015
  for `connect` or by probing the common ports in **Add Server**.
- `connect` prints `Using DNS SRV record for <name>: <target:port>` and keeps the
  target as the server name, so `retry` and reconnects reach the same server.
- Targets must be plain host names (letters, digits, `-` and `.`). Records whose
  target is `.` or that have port 0 are ignored.

The lookup runs on the main thread for `connect`, like the existing host-name lookup,
and on the resolver's worker thread in **Add Server**. Windows uses `DnsQuery_A`
(`dnsapi`); macOS uses `res_nquery` (`libresolv`).

No network protocol changes: the client sends the same packets to the resolved
address as it would for a typed `host:port`, so stock servers work unchanged.
