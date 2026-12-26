# Windows app fixtures

Covers the program in `src/windows_app`, and the parts it shares with the macOS app in
`src/game_app`: finding the Steam copy, the import and its receipt, the file list that
detects a damaged app, the command line, the launch checks and the setup window.
`entry_tests.py` runs the real entry program in a stand-in app with a stand-in Steam
library and game, including a Steam that hangs, which takes 10 seconds.

Run from an x64 **Native Tools Command Prompt for VS** while signed in to a desktop,
because the setup window really opens:

```bat
cmake -S tests/native/windows_app -B build/windows-app -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/windows-app --parallel
ctest --test-dir build/windows-app --output-on-failure -j7
```

Everything runs on generated folders in the build directory. Steam is not contacted.
The window tests write pictures to a `pictures` folder in `fixtures/states`, `fixtures/behavior`
and `fixtures/languages/<language>`.

`game_data_tests import <Half-Life folder> <empty folder>` times a real import and only
reads the first folder. `game_data_tests check <app folder>` times the check of an
assembled app.
