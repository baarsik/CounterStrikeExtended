# Surface limits

From the repository root, after configuring the runtime macOS ARM64 Release preset:

```sh
python3 tests/native/surface_limits/run_tests.py build/runtime-macos-arm64-release
```

The runner copies the engine's own functions for water and sky polygons, decals, dynamic lights, sprite textures,
tracers and decal files, and runs them under ASan and UBSan. Oversized, folded or unbounded polygons, wrong model types,
unknown colors and damaged `decals.wad` files must be skipped or limited without an error that stops the game. Lightmaps
must not be built while no world is loaded.

`--source-revision <revision>` runs every case on the functions of another revision and lists the failures.
`--compare-revision <revision>` also requires that valid polygons get exactly the same vertices as in that revision.
