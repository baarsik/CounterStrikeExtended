# Native dependency source pins

This manifest preserves the selected Win32 package versions and features. Baseline
`0170365f2ac2048e9ef5ab5faffa4064d803867d` supplies the Brotli, Expat and libvpx
security updates. `overrides` hold FreeType, libpng and zlib at their previously
qualified recipes, so every other package keeps the recipe it had at the earlier
verified baseline `20ceb8adbf0504d4b0d5e4058a32f9d4fc896391`; fetch both commits into
the vcpkg checkout so the held recipes resolve. FreeType stays at 2.14.3 because the
VGUI1 native font sources and fixtures are qualified against its exact output;
FreeType 2.15.0 and zlib 1.4 are separate upgrades.
The SPDX creator hash identifies **vcpkg-tool**, not the ports registry.

| Package | Pinned version | Explicit features |
| --- | --- | --- |
| brotli | 1.2.1 | core |
| bzip2 | 1.0.8#6 | core, tool |
| expat | 2.11.0 | core |
| freetype | 2.14.3 | core, brotli, bzip2, png, zlib |
| libpng | 1.6.59 | core |
| zlib | 1.3.2#2 | core |
| libogg | 1.3.6#1 | core |
| libvorbis | 1.3.7#4 | core |
| libvpx | 1.17.0 | core |
| libwebm | 1.0.0.32 | core |
| dirent (Windows) | 1.26 | core |
| fontconfig (POSIX) | 2.17.1#2 | core |

Defaults are disabled: this retains FreeType without HarfBuzz, libpng without
APNG, VPX without high-bit-depth/realtime-only options, and fontconfig without
iconv/NLS/tools. Source archive SHA512 and recipe/patch SHA256 values are in
`src/external/installed/<prefix>/share/<package>/vcpkg.spdx.json` of each committed prefix.
The pinned recipes verify downloaded source archives before extracting them.

Prefixes built from this manifest are committed for Windows x64
(`src/external/installed/x64-windows-static-md`), macOS ARM64
(`src/external/installed/cse-arm64-macos`) and Linux x86-64
(`src/external/installed/cse-x64-linux`); native configures use them by default.
All three pass the audit below. Rebuild and replace a prefix only when these pins change,
and keep the vcpkg root, `--x-buildtrees-root`, `--x-packages-root` and
`--x-install-root` outside any user home path, since archive debug information
records them. The audit compares each prefix with the other committed prefixes that
build the same package from source, never with itself. Windows-only dirent has no
independent reference; the report lists it with no reference prefixes.

Use an isolated vcpkg checkout; do not update its registry while qualifying:

```sh
git init build/native-vcpkg
git -C build/native-vcpkg remote add origin https://github.com/microsoft/vcpkg.git
git -C build/native-vcpkg fetch --depth 1 origin 20ceb8adbf0504d4b0d5e4058a32f9d4fc896391
git -C build/native-vcpkg fetch --depth 1 origin 0170365f2ac2048e9ef5ab5faffa4064d803867d
git -C build/native-vcpkg checkout --detach 0170365f2ac2048e9ef5ab5faffa4064d803867d
build/native-vcpkg/bootstrap-vcpkg.sh -disableMetrics
build/native-vcpkg/vcpkg install --triplet cse-arm64-macos --overlay-triplets=cmake/dependencies/vcpkg/triplets --binarysource=clear \
  --x-manifest-root=cmake/dependencies/vcpkg \
  --x-install-root=build/native-third-party/macos14
```

On macOS, the pinned gperf recipe requires `autoconf`, `autoconf-archive`,
`automake` and `libtool` host tools. Linux uses `--triplet cse-x64-linux` and also
needs `nasm` for libvpx. On an ARM64 Linux host, vcpkg cross-compiles with the
`x86_64-linux-gnu` GCC packages; let vcpkg fetch its pinned CMake rather than setting
`VCPKG_FORCE_SYSTEM_BINARIES`, since CMake 3.28 exports libpng's system include
directory as a relative path that the build rejects. The bundled Linux prefix was built
on Ubuntu 24.04 with GCC 13, so its FreeType and fontconfig archives need glibc 2.38+;
supporting older distributions means rebuilding it, and the runtime, against an older sysroot. Windows uses `bootstrap-vcpkg.bat` and
`vcpkg.exe`, with `x64-windows-static-md` or `arm64-windows-static-md`. The Windows
triplets preserve static dependency libraries and DLL CRTs (`/MD`, `/MDd`). Both
Debug and Release are built. Do not set `VCPKG_BUILD_TYPE` to remove one.

Audit the resulting install prefix without executing a provider:

```sh
python3 tools/qualification/audit_native_dependencies.py \
  --prefix build/native-third-party/macos14/cse-arm64-macos \
  --architecture arm64 --platform macos --output /absolute/path/to/new-report.json
```

The macOS triplet pins deployment to 14.0. The unmodified upstream `arm64-osx`
triplet otherwise inherits the host SDK minimum and is not a product build
contract. Every Mach-O archive member is checked for its actual minimum version.

The audit compares recipe/source identities with those committed reference records
and inspects actual archives in both configurations. It does not prove
source-to-binary reproducibility or runtime equivalence by itself. Preserve the
build logs and vcpkg status/SPDX records with the report.

A separate native fixture links the selected libraries and exercises compression
round trips, XML parsing, PNG pixels, FreeType lifecycle, Ogg packing, Vorbis
initialization, VP8/VP9 decoder lifecycle and WebM version access:

```sh
cmake -G Ninja -S tests/native/third_party -B build/third-party-macos-release \
  -DCMAKE_BUILD_TYPE=Release \
  -DCSE_NATIVE_THIRD_PARTY_PREFIX="$PWD/build/native-third-party/macos14/cse-arm64-macos"
cmake --build build/third-party-macos-release
ctest --test-dir build/third-party-macos-release --output-on-failure
```

Use separate build directories for Debug and other targets. Import resolution
checks both actual archive architecture and that selected libraries stay within
the requested prefix. This fixture does not render fonts/video or qualify game
behavior. Running it is an explicit standalone fixture action, not a build step.
