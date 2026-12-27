# SDL3 3.4.22 headers, official Visual C++ package

- Upstream: https://github.com/libsdl-org/SDL/releases/tag/release-3.4.22
- Archive: https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-devel-3.4.22-VC.zip
- Archive SHA-256: `8e2abf2c6a0d91593b1cc9af6da5368f916da7fc8defae1bb1921247ba30954b`.
- License: unmodified upstream `LICENSE.txt` (zlib).

Selected files are the complete `include/SDL3/` tree and upstream `INSTALL.md`,
`LICENSE.txt`, and `README.md`. All selected bytes are unmodified. `SHA256SUMS`
lists every selected file as `sha256|relative/path`. `UPSTREAM.md` and
`SHA256SUMS` are repository-owned provenance and validation data. The archive
stays outside production source. Its libraries, DLLs, CMake package files and
PDBs are intentionally omitted; the x86 import library and DLL were removed with
the Windows x86 runtime. There is no SDLmain library or SDL2 compatibility layer.

Runtime builds compile the pinned SDL3 source instead (see
`cmake/SDL3SourceDependency.cmake`). Shared consumers call
`cse_link_sdl3(target, configuration)` from `cmake/SDL3Dependency.cmake`; this
links the source-built provider and restores the shared library in
`CSE_OUTPUT_DIRECTORY`, including when game module outputs are nested.
Header-only consumers do not acquire linkage or runtime staging.

`python3 tools/sdl3_dependency.py` and
`cmake -DCSE_SDK_DIR=src -P cmake/SDL3Dependency.cmake` validate the selected
header payload hashes. Run the build-contract checks with
`python3 -m unittest discover -s tools/tests -v`. Actual platform build commands
and provider requirements are in the [build reference](../../../docs/building.md).
