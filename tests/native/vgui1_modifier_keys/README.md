# VGUI1 modifier keys

Runs the production `CheckModState` of the engine's VGUI1 surface with a stand-in application and SDL modifier state.
Each modifier must press and release its own key, including the left and right keys of a pair held together.

```sh
cmake -S tests/native/vgui1_modifier_keys -B build/vgui1-modifier-keys -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/vgui1-modifier-keys --parallel
ctest --test-dir build/vgui1-modifier-keys --output-on-failure
```
