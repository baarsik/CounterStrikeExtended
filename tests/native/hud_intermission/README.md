# Intermission at a map change

The Half-Life and Counter-Strike HUDs end an intermission when they are first drawn
without one. A new map's messages can open a menu before that, and the late cleanup
then closed it. This component extracts each game's `CHud::VidInit` and checks that a
map start ends the previous map's intermission, also before the menus exist.

The HUD elements, sprites and menus are small stand-ins. No game is started.

```sh
cmake -S tests/native/hud_intermission -B build/hud-intermission -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/hud-intermission --parallel
ctest --test-dir build/hud-intermission --output-on-failure
```

`CSE_CLIENT_SOURCE_ROOT` can select a preserved `src` directory for negative controls.
