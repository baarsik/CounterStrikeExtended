# KeyValues loaded values

From a configured macOS ARM64 runtime build with `compile_commands.json`:

```sh
python3 tests/native/keyvalues_values/run_tests.py build/runtime-macos-arm64-release
```

The runner compiles each production `KeyValues.cpp` copy with its owning target's
compile command, ASan and UBSan:

| Copy | Owning target | Other modules built from it |
| --- | --- | --- |
| `src/engine/KeyValues.cpp` | `hw_engine` | `swds`, `gameui`, `hlds`, `hltv` |
| `src/cstrike/public/KeyValues.cpp` | `cs_client` | — |
| `src/vgui2/src/public/KeyValues.cpp` | `vgui2` | — |

The KeyValues memory system is a counting stub: pool blocks come from
`AllocKeyValuesMemory`, and values too large for the pool are counted through
the global array allocator. Symbols use a simple string table. Save-path helpers
(`CUtlBuffer`, wide formatting) are left unresolved and are never called.

Cases (`--case duplicate|reload|parent`, default `all`):

- **duplicate:** one buffer sets the same key twice, with short (pool) values,
  long (heap) values and a short value replaced by a long one. The last value is
  kept and no block stays live after `deleteThis`.
- **reload:** loading a buffer over a key set with `SetString` replaces it without
  leaking the old value.
- **parent:** a key holding its own string beside an existing child keeps that
  string when the child's value is reloaded.

To reproduce the bug fixed for ValveSoftware/halflife#3239, read the production
copies from an earlier revision:

```sh
python3 tests/native/keyvalues_values/run_tests.py build/runtime-macos-arm64-release \
  --source-revision a976ca6 --case duplicate
python3 tests/native/keyvalues_values/run_tests.py build/runtime-macos-arm64-release \
  --source-revision a976ca6 --case parent
```

Before the fix, the loader freed the parent's value instead of the child's: the
`duplicate` and `reload` cases report a live pool block, and `parent` stops with
an ASan heap-use-after-free. These checks cover loading values; file I/O,
saving and wide-string conversion are outside this fixture.
