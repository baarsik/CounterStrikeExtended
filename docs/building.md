# Build reference

See the [README](../README.md#building) for the one-command build, `python3 tools/build.py`,
and the equivalent preset commands. Run commands from the repository root with CMake 3.27+,
Ninja and Python 3.9+.

## Platforms and dependencies

Windows builds require MSVC C++ Build Tools and the Windows SDK. `tools/build.py` enters
the developer environment for the target architecture itself; when running CMake directly,
initialize a developer shell for the target architecture. The build checks the compiler
target independently of the host CPU. macOS builds require macOS 14+ on Apple Silicon and
Apple Clang from Xcode or Command Line Tools; Metal builds also need Xcode for the offline
[Metal toolchain](#shaders). Linux x86-64 builds require Clang 18+,
Ninja and glibc 2.38+ (Ubuntu 24.04 or later); on another host CPU, pass a toolchain file
that targets `x86_64-linux-gnu` with `--toolchain`. The server also needs glibc 2.38+ at
run time: the bundled FreeType and fontconfig archives reference glibc 2.38's C23 `strtol`
and `sscanf` entry points, as does code compiled against its headers. The Linux presets
build SDL3 from its bundled source, like every runtime preset.

Runtime builds use packages built from the
[pinned dependency recipes](../cmake/dependencies/vcpkg/README.md), plus external
Steam and CEF providers. A plain preset configure fills in each input it is not given:

| CMake variable | Default | Required input when set explicitly |
| --- | --- | --- |
| `CSE_NATIVE_THIRD_PARTY_PREFIX` | The bundled `src/external/installed/x64-windows-static-md`, `cse-arm64-macos` or `cse-x64-linux` prefix | Absolute path to the architecture-specific install prefix, containing both Release and Debug libraries |
| `CSE_STEAM_PROVIDER_FILE` | Windows x64 and Linux x86-64: `steam_api64.dll` or `libsteam_api.so` downloaded from the pinned `ValveSoftware/source-sdk-2013` revision. macOS: `libsteam_api.dylib` from Half-Life in `~/Library/Application Support/Steam`, or the identical file downloaded from the pinned `rlabrecque/Steamworks.NET` revision | Absolute path to `steam_api64.dll` on Windows x64, `libsteam_api.so` on Linux x86-64 or `libsteam_api.dylib` on macOS, matching the [Steam pin](../tools/qualification/fixtures/steam/lock.json) |
| `CEF_ROOT` | The pinned archive downloaded from the CEF build server and extracted | Absolute path to the extracted Windows x64 or macOS ARM64 distribution matching the [CEF pin](../tools/qualification/fixtures/cef/lock.json) |

Downloads are checked against the pinned SHA-256 before use and kept in
`CSE_PROVIDER_CACHE_DIR`, which every build directory shares. It defaults to the
`CSE_PROVIDER_CACHE_DIR` environment variable, or to `build/providers/` when that is unset;
set the environment variable to share one cache between checkouts and worktrees. The CEF
archive is deleted once extracted, and a pin update extracts the new version beside the old one.
Without network access, place the pinned files in that cache or pass the variables above. Only the explicit values are used for the
dependency inventory (`CSE_BUILD_INVENTORY`), and `CSE_HARDWARE_ONLY` and Linux builds skip CEF.

The build verifies provider hashes and binary architecture. CEF helpers,
resources and locales are staged with the runtime. Rebuild all project modules
together after native ABI changes; native processes require matching native
modules and providers.

Full Windows ARM64 runtime builds are unavailable. Windows ARM64
component presets are listed under [component builds](#component-builds-and-tests).
Linux x86-64 builds only the dedicated server: `hlds`, `swds.so`, `filesystem_stdio.so`,
`tier0.so`, `vgui.so` and the Counter-Strike server module. The Linux `hlds` always uses
the text console, so `-console` is implied. Like Valve's Linux servers, it needs Steam's
64-bit `steamclient.so`, which steamcmd installs; the Steam API looks for it in
`~/.steam/sdk64/`.
Windows x64 and macOS have partial gameplay, device and provider validation.
On macOS, an initial microphone permission prompt can delay startup until answered.
The software client renderer has been removed. The client always loads the
hardware engine; `-soft` is ignored, and an `EngineDLL` setting saved by an
older install that names a software engine is replaced with the hardware engine.
`swds.dll`, `swds.dylib` and `swds.so` only host dedicated servers.

## Graphics renderers

The hardware engine has one SDL_GPU renderer that runs on three graphics APIs, and the
original OpenGL renderer for compatibility:

| Renderer | Platform | Launch flag | Default |
| --- | --- | --- | --- |
| Metal | macOS ARM64 | `-metal` | macOS |
| Direct3D 12 | Windows x64 | `-d3d12` | Windows |
| Vulkan | Windows x64 | `-vulkan` | When Direct3D 12 cannot start |
| OpenGL | All | `-gl` | Windows, when neither of the others can start |

**Options → Video → Renderer** shows the active renderer and lists the ones in the build.
Apply restarts the game with the selected renderer and saves that choice for later launches.
Other video changes keep the active renderer. A launch flag overrides the saved choice;
supplying more than one is an error.

On Windows, a renderer counts as started only after it has drawn a frame, read it back and
presented it. When the default or the saved renderer cannot do that, the game tries the next
one and names the failure in the console. A saved choice that could not start is reset to
automatic. When the renderer came from a launch flag, the failure is reported instead. If a
driver crashes the game during startup, the next launch offers OpenGL. macOS reports a Metal
failure and never replaces Metal with OpenGL by itself.
Default selection skips software adapters such as Microsoft Basic Render Driver; `-d3d12`
and `-vulkan` accept them.

`CSE_ENABLE_GPU_RENDERER` builds the SDL_GPU renderer. It defaults to `ON` for macOS and
Windows x64, and other targets cannot enable it. `OFF`, or `tools/build.py
--no-gpu-renderer`, produces an OpenGL-only client that needs no shader tools and rejects
the other renderer flags. `CSE_ENABLE_METAL` is the deprecated former name. GPU sources and
shader tools belong to the hardware engine, not dedicated-server or HLTV targets.

The renderer covers fixed-function world/studio drawing, palettes, screenshots, startup
video, advanced radar, night vision and Original/Smoked UI. Default scene sampling is 4x MSAA;
`-nomsaa` selects one sample.

GPU work runs on a render thread. The main thread runs the game, records what each frame draws
and owns the window. The render thread uploads the data, encodes and submits the GPU commands,
including those of the radar, night vision and Smoked UI effects, and presents the frame. The
game is at most one frame ahead: after recording a frame, it waits until the one before is
presented. With VSync or `gl_lowlatency` it waits for the frame it has just recorded.
`-norenderthread` does all of this work on the main thread, and so does a game whose render
thread cannot be started. OpenGL has no render thread. The startup line names the mode:

```text
Renderer: Metal (SDL_GPU metal) on Apple M5 Max, with a render thread; no OpenGL context
Renderer: Metal (SDL_GPU metal) on Apple M5 Max, without a render thread; no OpenGL context
```

With Metal and VSync off, the game shows no more frames than the refresh rate of the window's
display, whatever `fps_max` allows. Every frame is still simulated, drawn and counted in the frame
rate, and screenshots use the latest one. When a window presents far more frames than its display
shows, macOS delivers input to it late: mouse wheel events took tens of milliseconds. The limit
follows the window to another display. It does not apply to loading images, which are always shown,
to a display whose refresh rate is unknown, or to the other renderers.

A client library that calls OpenGL directly instead of through
the engine draws nothing with the SDL_GPU renderer and needs `-gl`. See the
[renderer qualification fixtures](../tests/native/gpu_renderer/README.md) for reproducible
checks, pixel tolerances and measured limits. These checks do not establish an FPS
improvement across games or machines.

### Shaders

Metal shaders are compiled at build time with Apple's offline Metal toolchain.
`tools/build.py` installs it with `xcodebuild -downloadComponent MetalToolchain` when it is
missing. Configure finds `metal` and `metallib` through `xcrun`, also trying each
`/Applications/Xcode*.app` when `xcode-select` points at the Command Line Tools. To use other
tools, pass them explicitly:

```sh
cmake --preset runtime-macos-arm64-release \
  -DCSE_METAL_COMPILER=/absolute/metal \
  -DCSE_METAL_LINKER=/absolute/metallib
```

Missing offline tools are a configuration error for an enabled build. Metadata-only CMake
inventory queries do not require the shader toolchain.

Direct3D 12 and Vulkan shaders are written in HLSL and committed in compiled form, so a
Windows build needs no shader compiler. See
[generated production inputs](build-system.md#generated-production-inputs) to change one.

## macOS code signing

`hl` and `hlds` pin the whole-file SHA-256 of `hw.dylib`, `swds.dylib`, `vgui.dylib`,
`vgui2.dylib` and `filesystem_stdio.dylib`. Re-signing any of them after the build changes
those bytes, and the launcher then refuses to start with "Native engine/VGUI images do not
match this launcher's built cohort." To distribute a Developer ID build, sign them during the
build by passing an identity when configuring:

```sh
cmake --preset runtime-macos-arm64-release -B build/signed-release \
  -DCSE_MACOS_CODESIGN_IDENTITY="Developer ID Application: Example Name (TEAMID1234)"
cmake --build build/signed-release --parallel
```

Each pinned image is signed as the last step of its link, before the cohort headers hash it,
so the pinned hashes describe the signed files. The browser host, its helpers, its staged
CEF framework and that framework's libraries are signed with the same identity. Renderer,
GPU and host processes receive `com.apple.security.cs.allow-jit`; the plugin helper also
receives Chromium's unsigned-memory and library-validation exceptions. Changing the identity
or flags relinks and re-signs those targets and regenerates the headers; an up-to-date build
does not re-sign. `codesign` may ask for Keychain access to the private key, and
`CSE_MACOS_CODESIGN_TIMESTAMP` needs network access to Apple's timestamp service.

Packaging steps must leave these five images unchanged, and should sign every other binary
with the same identity, since a hardened-runtime launcher only loads images from its own
team. An empty identity, the default, keeps the linker's ad-hoc signatures and the ad-hoc
browser host seals.

## macOS app

`tools/package_macos.py` turns a macOS runtime build into `Counter-Strike Extended.app`:

```sh
python3 tools/package_macos.py --output build/app
```

This app has ad-hoc signatures and is meant for the Mac that built it. For a release, use
the build configured with an identity [above](#macos-code-signing), and pass the same
identity. `--dmg` adds a disk image, and `--notary-profile` names a keychain profile made
with `xcrun notarytool store-credentials`:

```sh
python3 tools/package_macos.py --build-dir build/signed-release --output build/app \
  --identity "Developer ID Application: Example Name (TEAMID1234)" \
  --notary-profile example-profile --dmg
```

The script packages only what the build produced: modules with known names, and other files
whose contents match a file tracked by the repository or a generated translation. It stops at
anything else, such as Steam's game files or files left by running the game from the build
output, so add new assets to git first. It never replaces an existing app.

## Windows app

`tools/package_windows.py` turns a Windows Release build into the folder
`Counter-Strike Extended`, and with `--installer` also into
`Counter-Strike-Extended-Setup.exe`, which needs [Inno Setup 6](https://jrsoftware.org/isinfo.php):

```bat
py tools\package_windows.py --output build\app --installer
```

```text
Counter-Strike Extended/
  Counter-Strike Extended.exe   checks everything and starts runtime/hl.exe
  files.txt                     size and SHA-256 of every other file
  runtime/                      the build output and the MSVC libraries it needs
  licenses/
  GameData/                     created by the first start
```

It accepts the same files as [the macOS script](#macos-app) and never replaces an existing app.
The MSVC libraries come from the compiler that made the build; `--compiler-libraries` names
another folder.

The installer needs no administrator. It suggests `%LOCALAPPDATA%\Programs`, and any folder on any
drive can be chosen, except one that already has other files, or one whose name the game cannot use:
it opens files through the ANSI functions, so letters outside the system's code page need a short
(8.3) name, which Windows often does not create on other drives. So do letters whose bytes in the
code page include one of a capital letter or a backslash, as in many Japanese and Chinese names. The
imported game files go into the same folder, so they are on the drive the player chose. An update
replaces `runtime/`, so keep own maps and models in [user data](#user-data). Uninstalling removes
the imported game files and keeps user data. The installer and the programs are not signed, so
Windows SmartScreen warns about a downloaded installer; **More info > Run anyway** starts it.

The installer offers the ten languages of the game and suggests the one of Windows. The game starts in
the language of the installer, whether or not the player changed it. An update suggests the language of
the previous installation; if the player leaves it, a language selected in the game since then stays.
Inno Setup 6 does not come with Chinese, so [copies of its translations](../src/deploy/windows/languages/UPSTREAM.md)
are in the repository.

The window that imports the game files, on Windows and macOS, uses the language saved in the game, else the
first system language that the game has, else English. Its texts are in `src/game_app/translations/` and those
of the installer in `src/deploy/windows/installer_text.iss`. A new text needs a line in every language.

The browser's sandboxed processes need permission to read `runtime/`. The build grants it to its own
output and the installer to the installed folder.

## Build release action

The manual **Build release** action builds the game for macOS and Windows and the
[AMXX module](extended-stats.md) for Windows and Linux from one commit. Enter the version as
`YYYYMM.N`, for example `202612.2`. The console `version` command, both apps and
`amxx modules` report it; other builds report `devbuild`, or `0.0` in the Mac app's `Info.plist`.
To set a version in a local build, configure with `-DCSE_VERSION=202612.2`.

The action does not run the [tests](testing.md); run them before you start it.

When every build succeeds, the action drafts a GitHub release with that version as its title and
tag, and these files:

- `Counter-Strike-Extended.dmg`
- `Counter-Strike-Extended-Setup.exe`
- `module-csextended-win32.zip`
- `module-csextended-linux32.zip`

Write the notes and publish the draft yourself. Running the action again for the same version
replaces the draft's files and commit and keeps its notes. It refuses a version whose tag
already exists.

With these repository secrets the action signs and notarizes the Mac app and the disk image:

| Secret | Value |
| --- | --- |
| `APPLE_CERTIFICATE` | Base64 of a `.p12` file holding the Developer ID Application certificate and its private key |
| `APPLE_CERTIFICATE_PASSWORD` | Password of the `.p12` file |
| `APPLE_API_KEY` | Contents of an App Store Connect team API key (`.p8`) with the Developer role |
| `APPLE_API_KEY_ID` | ID of that key |
| `APPLE_API_ISSUER_ID` | Issuer ID shown above the list of team keys |

Without any of them the action drafts no release. The disk image stays on the run as
`Counter-Strike-Extended-unsigned`, and macOS warns about the app when it is opened. The action
fails when only some are set.

## Launch checks

`CSEGameEntry` on macOS and `Counter-Strike Extended.exe` on Windows check in this order that:

1. the app's files are intact, by its signature on macOS and by `files.txt` on Windows;
2. Steam is running and signed in;
3. the account owns Counter-Strike, and Half-Life when started with `-game valve`;
4. the imported game data matches its receipt (file list, sizes and dates).

When all pass, the game starts. Otherwise a window explains the problem, imports or repairs the
game data, and starts the game when everything is ready. The Steam check runs in a separate
process that ends after 10 seconds, because Steam's library can hang while Steam starts. A
`CSE_GAME_DATA_DIR` set by the caller skips the game data check.

The import looks for Counter-Strike in every Steam library that `steamapps/libraryfolders.vdf`
lists, so the game can be in any folder on any drive. **Choose Folder** imports from another
Half-Life folder. Steam's files are only read.

| | macOS | Windows |
| --- | --- | --- |
| Import again | Hold Option while the app opens | **Import Game Files Again** in the Start menu, or the argument `--cse-import-again` |
| Pass arguments to the game | `open -a "Counter-Strike Extended" --args ...` | Add them after the program's path, for example in a shortcut |

Any change to a file of a packaged app makes it report that it is damaged; on Windows, added files
do not matter. `hlds` and `hltv` write into the app when they are run from inside it, so run
servers from a separate copy. While developing, run the `hl` program in `runtime` directly or
package again.

## Presets and outputs

| Release preset | Debug preset | Release build directory | Release runtime output |
| --- | --- | --- | --- |
| `default` / `runtime-windows-x64-release` | `runtime-windows-x64-debug` | `build/runtime-windows-x64-release/` | `build/runtime-windows-x64-release/runtime/Release/` |
| `runtime-macos-arm64-release` | `runtime-macos-arm64-debug` | `build/runtime-macos-arm64-release/` | `build/runtime-macos-arm64-release/runtime/Release/` |
| `runtime-linux-x64-release` | `runtime-linux-x64-debug` | `build/runtime-linux-x64-release/` | `build/runtime-linux-x64-release/runtime/Release/` |

Debug builds use `build/<debug-preset>/runtime/Debug/`. The Windows x86 runtime
has been removed; the 32-bit presets build only the
[AMX Mod X module](../README.md#amx-mod-x-module), which runs on ReHLDS servers.

To choose another runtime root, add `-DCSE_OUTPUT_DIRECTORY=/absolute/game-root`
when configuring. Keep separate roots for each architecture and configuration.
Existing output files are not removed automatically, including files from
previously enabled options.

The default build includes [all 19 production targets](project-scope.md#default-runtime)
and their dependencies. `cse_runtime` explicitly selects the complete runtime;
`cse_client` selects the 14 client and listen-server targets plus their dependencies.
Stock and CSE interface translations and ZBot resources are bundled, the latter because
Counter-Strike 1.6 does not ship with ZBot. Other game assets are supplied separately.
Builds do not launch games or run tests.

## Experimental features

`CSE_ENABLE_EXPERIMENTAL` defaults to `ON`. It compiles the features the README
tags as [experimental](../README.md#experimental) into every runtime target,
which sees it as the `CSE_ENABLE_EXPERIMENTAL` preprocessor value `1` or `0`.
Set `-DCSE_ENABLE_EXPERIMENTAL=OFF` when configuring to leave that code out.
Wrap new experimental code in `#if CSE_ENABLE_EXPERIMENTAL` and list it in the
README's experimental table.

## Counter-Strike bots

`CSE_ENABLE_ZBOT` defaults to `ON` for runtime and game-module builds on every
supported platform. It enables ZBot commands, cvars, navigation and the
Counter-Strike create-server controls without requiring the Condition Zero game.
Set `-DCSE_ENABLE_ZBOT=OFF` when configuring to disable those features and omit
their resource staging. That also leaves out bbot, the learned bot, with its
settings, its models and its row in the create-server page. Shared
bot/navigation code remains compiled for existing game DLL references. As with
other build options, files from a previous enabled build are not deleted
automatically.

Building `cs_server` or `gameui` stages the bot profiles, chatter database, all
referenced English voice recordings, create-server layouts, the learned bots'
models and the navigation meshes and bot files of four maps beneath the runtime's `cstrike/` directory. Missing resources are restored
on subsequent builds without relinking. Other maps use ZBot's existing navigation
learning; the game still requires its separately supplied maps and other assets.
See the [bot resource notes](../src/deploy/zbot/README.md) for provenance and map
compatibility. Use `bot_add`, `bot_add_ct`, `bot_add_t` or the create-server bot
controls to add players; the server's initial `bot_quota` remains zero.

### Counter-Strike server backend

The Counter-Strike server target uses ReGameDLL on Windows x64 and ARM64,
macOS ARM64 and Linux x86-64. The submodule pins a commit from the official
[ReGameDLL_CS master branch](https://github.com/rehlds/ReGameDLL_CS/tree/master).
Synchronize its URL and initialize it before configuring the runtime or
game-module preset for your toolchain:

```sh
git submodule sync -- src/external/regamedll
git submodule update --init src/external/regamedll
```

The build applies the [CSE patch](../src/cstrike/regamedll/cse.patch) to a
build-directory copy and stages `cstrike/dlls/mp.dll` on Windows or
`cstrike/dlls/mp.dylib` with a `cs.dylib` alias on macOS.
Use `game version` at the server console to identify the ReGameDLL build.

The target also stages ReGameDLL's `delta.lst` as `cstrike/delta.lst`. A server loads
this table to encode what it sends and gives it to every client that connects, so clients
need no matching file and joining other servers is not affected. Compared with the stock
table it keeps weapon attack timers exact, sends the player's own position in finer steps
and raises the limits for health, coordinates, `body` and `effects`. The CSE patch keeps
the second `eflags` bit of Valve's table. Half-Life keeps its stock file.

Copying a Windows or dedicated server build over a game folder replaces the
`cstrike/delta.lst` there. Server owners who changed that file should keep their copy and
merge the differences. On macOS the staged file takes precedence over the one imported
from Steam; put a customized copy in `cstrike/` of the
[user data directory](#user-data).

The macOS portability changes in the CSE patch come from the
[Xash3D FWGS port at `2959452`](https://github.com/Vladislav4KZ/ReGameDLL_CS/commit/29594522d2426af66cf18f9e5a0f4b3aee21bd95).

The Counter-Strike client uses stock movement prediction by default and selects
ReGameDLL movement 1.0 when the remote server negotiates it. Client-side scope
image decoding follows the connected server's file consistency rules.

The GameDLL build and the full runtime have separate qualification requirements.
See [platforms and dependencies](#platforms-and-dependencies) for Windows
ARM64 runtime bring-up requirements. Code that uses private GameDLL C++ symbols
or memory layouts needs to target the selected backend.

## Interface translations

Runtime builds bundle English, French, German, Italian, Spanish (Spain), Simplified
Chinese, Traditional Chinese and Korean text, plus CSE-maintained Russian and
Polish translations. The shared resource target covers
Windows x64 and macOS ARM64 in Release and Debug, including custom runtime
roots. It restores missing resource files on subsequent builds without relinking
consumers and leaves unchanged files untouched.

Maintained UTF-8 catalogues live under `src/deploy/localization/`; CMake generates
the runtime encodings and the browser's emergency English fallback include in the
build tree. Stock translation gaps retain English fallback. See the
[catalogue maintenance and provenance notes](../src/deploy/localization/README.md)
for the language manifest, source hashes and update procedure.

Choose **Options → Interface → Language** to save a bundled language; applying a
change updates menus and HUD in the running CS or Half-Life session. Use
`-language russian` or `-language polish` when starting the client or
dedicated GUI to select these CSE-maintained translations independently of Steam.
Language identifiers are normalized and validated before forming resource paths.

## Hardware engine only

Configure a runtime preset with `CSE_HARDWARE_ONLY` in its own build directory,
from the repository root in an x64 MSVC developer shell:

```powershell
cmake --preset runtime-windows-x64-release -B build/hardware-windows-x64-release -DCSE_HARDWARE_ONLY=ON
cmake --build build/hardware-windows-x64-release --parallel
```

Use `runtime-windows-x64-debug` and another build directory for Debug. These
builds include `hw.dll`, VGUI1, SDL3 and mpg123 under `output/<Configuration>/`
in the build directory.

## Build options

| Option | Default | Effect |
| --- | --- | --- |
| `CSE_BUILD_DEDICATED` | ON | Build the dedicated launcher and engine |
| `CSE_BUILD_BROADCASTING` | ON | Build the standalone HLTV broadcaster and proxy |
| `CSE_BUILD_A3D` | ON | Build the A3D adapter |
| `CSE_HARDWARE_ONLY` | OFF | Build the hardware engine and its dependencies only |
| `CSE_RELEASE_DIAGNOSTICS` | OFF | Generate Release debug symbols and linker maps |
| `CSE_STAGE_DISTRIBUTION_MATERIALS` | ON | Copy selected provider notices and source archives into `licenses/` |
| `CSE_MACOS_CODESIGN_IDENTITY` | empty | macOS: sign pinned runtime images and the browser host during the build; see [macOS code signing](#macos-code-signing) |
| `CSE_MACOS_CODESIGN_HARDENED_RUNTIME` | ON | macOS: add `--options runtime` and browser host entitlements when an identity is set |
| `CSE_MACOS_CODESIGN_TIMESTAMP` | ON | macOS: request a secure timestamp when an identity is set |

For example, to omit standalone broadcasting and A3D:

```powershell
cmake --preset default -DCSE_BUILD_BROADCASTING=OFF -DCSE_BUILD_A3D=OFF
cmake --build --preset default --parallel
```

`default` is the Windows x64 Release runtime and shares its build directory.

Core and DemoPlayer remain enabled when broadcasting is disabled.
`CSE_HARDWARE_ONLY` takes precedence over the other runtime options.
The Windows legacy A3D path requires a compatible external provider.

## Runtime layout

Windows x64 Release uses the following layout beneath its runtime root:

```text
build/runtime-windows-x64-release/runtime/Release/
  hl.exe, hw.dll, hlds.exe, swds.dll, ...
  SDL3.dll
  mpg123.dll
  cstrike/cl_dlls/client.dll
  cstrike/dlls/mp.dll
  valve/cl_dlls/client.dll
  valve/dlls/hl.dll
  valve/cl_dlls/GameUI.dll
  valve/cl_dlls/particleman.dll
```

macOS preserves the game directories with native executables and `.dylib`
modules. GameUI and particleman stay under `valve/cl_dlls/`; Counter-Strike
resolves them through its fallback search paths.

### User data

The macOS client and the [Windows app](#windows-app) keep the runtime directory
read-only, so the app stays intact. The macOS launcher sets `CSE_USER_DATA_DIR` to
`~/Library/Application Support/CounterStrikeExtended`, and the Windows app to
`%LOCALAPPDATA%\CounterStrikeExtended` (`CounterStrikeExtended Debug` for Debug builds).
Every file the game writes goes there instead:

```text
CounterStrikeExtended/
  hl.conf                   macOS only; Windows uses the registry
  platform/config/          GameUI dialog settings
  errorlogs/
  cstrike/                  config.cfg, voice_ban.dt, sprays, demos, saves, bot nav files
  cstrike_downloads/
  valve/                    the same for Half-Life
  valve_downloads/
```

Each writable directory is mounted just before its runtime counterpart, so the
player's files override the shipped ones and editing a shipped file saves a copy.
Native modules are never loaded from user data. With a user data directory the
Steam app ID is passed through the `SteamAppId` environment variable instead of
`steam_appid.txt`. A `CSE_USER_DATA_DIR` set by the caller takes precedence.
On Windows, `hl.exe` started without the app, the dedicated server and HLTV do not
set the variable and keep writing beside the runtime.

### Game data

The apps hold no Valve maps or models, and no game sounds except the ZBot radio
recordings, which Counter-Strike 1.6 does not ship with. The rest is imported from the
player's own Steam copy into `GameData/`, which is in the user data directory on
macOS and in the app's folder on Windows, and `CSE_GAME_DATA_DIR` names that directory. The engine mounts its game folders
read-only behind the matching runtime folders, so a file is looked up in user data,
then the app, then the imported data. Native modules are never loaded from it. Without
the variable nothing changes. To run a build output directly with the files of a Steam copy:

```sh
cd build/runtime-macos-arm64-release/runtime/Release
CSE_GAME_DATA_DIR="$HOME/Library/Application Support/Steam/steamapps/common/Half-Life" \
  SteamAppId=10 ./hl -game cstrike
```

In a Windows Command Prompt, use `set` for both variables and start `hl.exe -game cstrike`.

`hlds` accepts the same variable.

Required import/static libraries and `.exp` files stay under
`build/<build-name>/lib/<Configuration>/<target>/`. Objects and incremental-link
databases stay with target intermediates. Debug symbols and opt-in Release
diagnostics go under `symbols/<Configuration>/` in the build directory.
Release produces no debug symbols, maps or incremental-link files by default.

Binary distributions require the notices and source materials described in
[licensing](licensing.md). `CSE_STAGE_DISTRIBUTION_MATERIALS` is ON by default
and copies the bundled source-built SDL3, mpg123, libwebp and yyjson notices and
source archives and the ReGameDLL licenses into `licenses/` beside the runtime. AMXX
packages include the Expat, libwebp and yyjson notices without source archives. Pass
`-DCSE_STAGE_DISTRIBUTION_MATERIALS=OFF` only for local builds that will not be
redistributed; other components retain their own requirements.

## Bundled media dependencies

SDL3 3.4.22 headers are bundled and hash-checked. Runtime builds compile the
pinned SDL3 source and stage the shared library in the runtime root. See [SDL3 provenance](../src/external/SDL3/UPSTREAM.md).

### Source-built MP3 decoder

The build verifies and extracts the bundled
[mpg123 1.34.1 source archive](../src/external/mpg123/UPSTREAM.md), then
builds its shared decoder without downloading dependencies. MSVC without yasm
uses upstream's generic C decoder. The shared library is staged beside the
engines. Music uses mpg123 and SDL3 streams; Windows sound effects use
DirectSound/WaveOut.

## Component builds and tests

Dependency-only presets build pinned SDL3/mpg123 and an ABI probe:

| Platform | Release preset | Debug preset |
| --- | --- | --- |
| Windows x64 | `deps-windows-x64-release` | `deps-windows-x64-debug` |
| Windows ARM64 | `deps-windows-arm64-release` | `deps-windows-arm64-debug` |
| macOS ARM64 | `deps-macos-arm64-release` | `deps-macos-arm64-debug` |

For example:

```sh
cmake --preset deps-macos-arm64-release
cmake --build --preset deps-macos-arm64-release --parallel
```

Each preset owns `build/<preset>/`, stages shared libraries in `runtime/` and
keeps the probe in `bin/`.

The `game-modules-<platform>-<cpu>-release` / `-debug` presets build only the
Half-Life and Counter-Strike server modules. Available combinations are
`windows-x64`, `windows-arm64`, `macos-arm64` and `linux-x64`. They reuse production
sources, exports and per-file policies, retaining game-relative runtime paths.
Linux x64 uses Clang; on another host CPU, pass a toolchain file that targets
`x86_64-linux-gnu` with `--toolchain`.

`python3 tools/test.py` runs every test; see [testing](testing.md).
[Native fixture READMEs](../tests/native/README.md) provide component commands,
provider inputs and coverage. For decoder, player and worker tests alone:

```sh
cmake -S tests/music -B build/music-tests-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/music-tests-release --parallel
ctest --test-dir build/music-tests-release --output-on-failure
```

Use separate Debug directories. Stream tests use SDL's dummy device;
[qualification tools](../tools/qualification/README.md) cover game, server,
provider and device checks separately.

## Maintaining CMake builds

CMake is the build source of truth. Edit `cmake/targets/<target>/CMakeLists.txt`
and its adjacent `Sources.cmake` directly; shared runtime helpers live in
`cmake/RuntimeTargets.cmake`. The [build-system reference](build-system.md)
describes source membership, configuration and platform conditions, per-file
FP/EH/assertion settings, exports, resources, generated inputs and CMake-derived
inventory inspection.

Native game loading uses `gamedll_osx` or `gamedll_linux`. If absent, Windows
`gamedll` entries retain their order and adapt their extension through the VFS.
An alias must not replace an unrelated file.

## Studio model batching

The hardware renderer batches each studio mesh into one indexed triangle draw by
default. `r_studio_batch 0` selects the retained immediate renderer for A/B checks;
`r_studio_batch 1` enables batching again. Animation, lighting and material settings
keep their existing behavior. Metal submits the indexed geometry through its typed native
recorder. Diagnostic capture modes and unsupported client GL state use the immediate path automatically.

The [studio batching fixtures](../tests/native/studio_batch/README.md) cover topology,
engine attribute integration, client state and optional real OpenGL pixel comparisons.
Their model-topology microbenchmarks do not measure gameplay FPS.

## VGUI styles and reusable background blur

**Options → Interface → UI style** selects **Original** or **Smoked Tactical Glass** (the default).
Apply/OK changes the style without restarting. The archived `vgui_style` values remain `0` for Original
and `1` for Smoked Tactical Glass, so existing configurations retain their selection.

Smoked Tactical Glass is shared by both VGUI2 control implementations and embedded VGUI1. Outer windows
and popup menus use rounded charcoal frost; inner forms/lists use denser surfaces, off-white text and
amber selection/focus. Controls and artwork paint afterward and remain sharp. Counter-Strike spectator
controls share a compact rail, primitive chevrons and a separate health readout; the passive bars retain
matching darkness/blur fades. Custom CS viewport, scoreboard, tutorial and career dialog shells opt
into the same material; the legacy HL scoreboard does too. Original uses the retained scheme, layout
and drawing paths.

Smoked uses capped text and spacing metrics, flat tabs and aligned Interface fields with keyboard-accessible
radio choices backed by the same archived style value. Options keeps one window size across all tabs,
bounded by the workspace. Resource geometry uses the shared control density and restores its Original
scale on a style change; window chrome shares consistent insets and icon sizes. Fixed captions use fitting fonts. Menus share padded text,
check and cascade columns; empty rows become noninteractive block separators. Long menus scroll within
the screen. Display-only dropdowns paint a padded label without editor selection; editable dropdowns keep
normal text editing. Symbol fonts, fixed-width legacy text, semantic team/status colors and content artwork
retain their owners.

`src/public/vgui_smoked_glass.h` owns the palette, material roles and rounded geometry. VGUI2 controls
bind the optional `CSEVGuiStyle001` service from `src/public/vgui_style_service.h`; its draw operation uses
absolute screen bounds/parent clipping rather than a VGUI2 handle. Embedded VGUI1 binds the same service
through the additive `CSE_VGui1BindStyle` entry point and converts its inverse-alpha convention. Existing
VGUI interfaces, class layouts and virtual slots are unchanged. Standalone tools without the engine
service retain their existing presentation. Missing blur uses rounded dark fills. The style service
clamps each channel of the darkened backdrop to `SmokedBackdropCeiling`, so secondary text keeps at least
4.5:1 and disabled text 3:1 over bright scenes; gradient backgrounds drawn through
`CSEVGuiBackgroundEffects001` are not clamped. The header also owns the shared Smoked metrics (scale bounds,
text heights, menu, field and dialog spacing) used by both VGUI2 control copies and VGUI1.

In Smoked Tactical Glass, Counter-Strike killfeed rows the local player took part in get a compact glass
pill behind the row: an Accent edge for a kill or assist, a neutral edge for a death or suicide. Other rows,
team colours and the additive weapon sprites are unchanged, and Original draws no pills. The pill shares
the captured scene with the panels; until that scene is ready (the first frame of a new row) or when the
renderer cannot blur, the row keeps its Original look instead of an opaque fill.

The GameUI main menu registers its own Smoked menu metrics: 22-pixel text, 48-pixel rows (the Original
`MenuItemHeight`) and a 320-pixel minimum width at 1080 lines. Its resting and keyboard focus shows only the
Accent bar; the Selection plate follows the cursor and a pressed row darkens. Dropdowns and other menus keep
the shared menu tokens, and the Original menu is unchanged.

Live style changes reload schemes children-before-parent, including hidden descendants, preserving
parent-owned icons and child transparency without replacing panels or clearing input. Explicit VGUI1
RGB colors retain player/team, killer and mute-hover meaning. Other semantic colors remain producer-owned.

The existing `CSEVGuiBackgroundEffects001` API and `vgui2::BackdropPanel` remain available for
independent gradient backgrounds. The hardware engine captures the world before HUD drawing, resolves
MSAA, downsamples to quarter dimensions and applies a separable Gaussian filter. All panels share this
GPU image. Two later captures in a frame update it for the panels that follow. `CaptureBackdrop` of
`CSEVGuiStyle001` takes the main menu's picture, because there is no world behind it.
`BeginFloatingSurface`, called for windows and popup menus, copies the windows that lie beneath the new
one into the unblurred image and blurs it again, so they show through; it also draws the window's shadow.
HUD drawing never enters the image. Capture is demand-driven: a newly visible panel uses its fallback on
the first frame. Original and frames without requests perform no blur filtering. Resize recreates the
targets and context shutdown releases them.

The standalone real-OpenGL fixture covers pixels, clipping, matching gradients, foreground ordering,
read/draw framebuffer restoration, MSAA, demand and resize:

```sh
cmake -S tests/native/vgui_backdrop -B build/vgui-backdrop -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCSE_BACKDROP_SDL_LIBRARY=/absolute/path/to/the/native/SDL3/shared-library
cmake --build build/vgui-backdrop --parallel
ctest --test-dir build/vgui-backdrop --output-on-failure
```

## Image formats

Native image paths accept static lossy or lossless WebP, including transparency.
For legacy `.tga` names and extensionless UI names, a same-basename `.webp` is
preferred when available; existing TGA and BMP fallback remains supported.
Explicit `.webp` paths are accepted. Existing game assets need no conversion.
Scope images honor the server's exact-file requirements: an unchecked local WebP
cannot replace a checked TGA. Cached images refresh after server resources arrive.

The `screenshot` and `snapshot` commands, numbered movie frame captures and
`envmap` cubemap captures write lossless `.webp` images. Capture dimensions,
colors and existing naming/overwrite rules are retained.
`src/devtools/image_to_background.py` also generates lossless WebP tiles and
matching background layout names.

libwebp 1.6.0 is built statically from the checked-in, SHA-256-verified archive
under `src/external/libwebp-source/`; no system WebP installation or additional
runtime DLL is required. The owning modules select a provider matching their
MSVC CRT. Static archives and upstream intermediates stay in the build directory.
For redistribution, include the source archive, `COPYING` and `PATENTS` from
that directory.

The focused codec tests run independently of the game:

```sh
cmake -S tests/native/webp_codec -B build/webp-codec -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/webp-codec --parallel
ctest --test-dir build/webp-codec --output-on-failure
```

## Counter-Strike radar

The native client includes the NextClient advanced radar, enabled by default.
Choose **Options → Interface → HUD Radar…** for mode, map source, scale,
opacity, rotation, player labels/health/trails and full-map scoreboard settings.
The dialog stages edits until Apply or OK; Cancel discards pending edits.
`hud_radar_mode 0` selects the classic radar. The classic radar also takes over
while an advanced map source is unavailable.

Generated textured and flat maps select floors automatically; overview mode
uses the map's supplied overview. Map corrections are staged with the CS client
under `cstrike/overviews/`. The port is Counter-Strike-specific; Half-Life's
shared Interface tab disables this settings entry.

Radar shader sources live under `src/cstrike/cl_dll/nextclient/shaders/` and are
embedded by CMake in the selected build directory. See the
[port provenance](../src/cstrike/cl_dll/nextclient/UPSTREAM.md).

## Counter-Strike killfeed status icons

ReGameDLL kill rarity flags appear in the killfeed as icons after the weapon and
headshot sprites. The CS client stages the WebP icons under
`cstrike/sprites/killfeed/` from `src/deploy/killfeed/`. A badge whose icon is
missing shows its text label. The console line keeps the text labels. See the
[icon notes](../src/deploy/killfeed/README.md).
