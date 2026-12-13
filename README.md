# CounterStrikeExtended

A fork of BlackShadow/GoldSrc-SDK for Counter-Strike 1.6 and Half-Life, including
the engine, game modules, shared runtime, dedicated servers and HLTV. The runtime
uses SDL3 for platform services and libmpg123 for music playback.

The software client renderer has been removed; `swds` is a dedicated-server engine only.

## AMX Mod X module

The optional `csextended` AMXX module for Win32/Linux32 Counter-Strike servers
provides [extended health and armor](docs/extended-stats.md) and
[server-scoped VGUI2 forms and images](docs/server-forms.md). Pawn plugins can
use both APIs through `#include <csextended>`.

## Building

Supported runtime builds are Windows x64 (the default), Windows x86 and macOS Apple Silicon.
Install the toolchain for your platform, CMake 3.25+, Ninja and Python 3.9+:

| Platform | Toolchain |
| --- | --- |
| Windows x64 | Visual Studio or Build Tools with the "Desktop development with C++" workload |
| Windows x86 | Visual Studio or Build Tools with the "Desktop development with C++" workload |
| macOS Apple Silicon | macOS 14+ and Xcode (for the Metal shader compiler); Half-Life installed through Steam |

Then build everything with one command from the repository root:

```sh
python3 tools/build.py
```

On Windows, run `py tools\build.py` from any terminal; the script sets up the MSVC
environment itself. This builds Release for the host (x64 on Windows, ARM64 on macOS). Use
`--config Debug`, `--arch x86` (Windows) or `--no-metal` (macOS OpenGL only); `--help`
lists the rest. The script initializes the ReGameDLL submodule, enters the MSVC
environment, installs Apple's Metal toolchain if it is missing, configures the
matching preset and builds it. See [server backend selection](docs/building.md#counter-strike-server-backend).

The pinned [native dependencies](cmake/dependencies/vcpkg/README.md) for Windows x64
and macOS are bundled under `src/external/installed/`. On first configure, CMake downloads
the pinned [Steam](tools/qualification/fixtures/steam/lock.json) API on Windows x64 and the
[CEF](tools/qualification/fixtures/cef/lock.json) distribution (over 300 MB), verifies their
hashes and keeps them in `build/providers/`. Set the `CSE_PROVIDER_CACHE_DIR` environment
variable to share one cache between checkouts.
On macOS the Steam API comes from the Half-Life install. See
[building](docs/building.md#platforms-and-dependencies) to supply any of these yourself.

### CMake only

A single CMake command configures and builds a runtime without any paths:

```sh
cmake --workflow --preset runtime-macos-arm64-release
```

On Windows, run it from the **x64 Native Tools Command Prompt for VS**. `default` is
the same Windows x64 Release build:

```bat
cmake --workflow --preset runtime-windows-x64-release
```

For Windows x86, use the x86 prompt and the `runtime-x86-release` preset.

Configure initializes the ReGameDLL submodule in a git checkout, uses the bundled
dependencies, fetches the pinned providers and finds the Metal toolchain. On macOS,
install the Metal toolchain once with `xcodebuild -downloadComponent MetalToolchain`.
The workflow runs `cmake --preset <preset>` and then `cmake --build --preset <preset>`;
run those two steps yourself to add configure options such as `-DCSE_ENABLE_METAL=OFF`.

### Debug builds and output

Each preset below is also a workflow preset. Use the Debug preset for a Debug build:

| Platform | Release preset | Debug preset | Release runtime output |
| --- | --- | --- | --- |
| Windows x64 | `default` / `runtime-windows-x64-release` | `runtime-windows-x64-debug` | `build/runtime-windows-x64-release/runtime/Release/` |
| Windows x86 | `runtime-x86-release` | `runtime-x86-debug` | `output/` |
| macOS Apple Silicon | `runtime-macos-arm64-release` | `runtime-macos-arm64-debug` | `build/runtime-macos-arm64-release/runtime/Release/` |

Windows x86 Debug writes to `output-debug/`; native Debug builds use
`build/<debug-preset>/runtime/Debug/`. Outputs preserve the `cstrike/` and `valve/`
directory layout. Interface translations are bundled; other game assets are
supplied separately. Static/import libraries,
symbols and intermediates stay in the build directory.

## Documentation

- [Build options, dependencies and output layout](docs/building.md)
- [Runtime targets and source scope](docs/project-scope.md)
- [Maintaining CMake targets and inspecting source inventories](docs/build-system.md)
- [Raised engine limits and their compatibility](docs/engine-limits.md)
- [Bot brain library and its server integration](docs/bot-brain.md)
- [Reading and operating VGUI menus from test automation](docs/vgui-automation.md)
- [Component tests](tests/native/README.md) and [runtime qualification tools](tools/qualification/README.md)

## Licensing

MIT covers authorized original contributions within the [root license scope](LICENSE).
Inherited Valve/Id code and third-party components retain their own terms. See
[licensing](docs/licensing.md) for details.
