# Key binding fixtures

```sh
cmake -S tests/native/key_bindings -B build/key-bindings -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/key-bindings --parallel
ctest --test-dir build/key-bindings --output-on-failure
```

The `key-binding-*` cases compile `src/engine/key_binding_commands.h`, which `Key_Event` uses for bindings that start
with `+`:

- `single`: a binding with one button command gives the original engine's text, with the key number at the very end.
- `several`: every button command of the binding is pressed and released with the key number, and the other commands
  run unchanged.
- `quotes`: a semicolon inside quotes does not split a command, as in the command buffer.
