# macOS app fixtures

Covers the programs in `src/macos_app`: finding the Steam copy, the receipt and
import of game data, the launch checks and the setup window. `entry_tests.py` runs
the real entry program in a stand-in app with a stand-in Steam library, including
one that hangs, which takes 10 seconds.

```sh
cmake -S tests/native/macos_app -B build/macos-app -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0
cmake --build build/macos-app --parallel
ctest --test-dir build/macos-app --output-on-failure
```

Everything runs on generated folders. Steam is not contacted and nothing outside
the build directory changes, except that `no_space.sh` mounts a small disk image
and detaches it again. The window test writes a picture of every state, light and
dark, to `fixtures/window/pictures` in the build directory, and of every state in every
language to its `languages` folder.

`game_data_tests import <Half-Life folder> <empty folder>` times a real import. It
only reads the first folder.
