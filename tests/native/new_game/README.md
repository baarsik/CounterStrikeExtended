# New Game dialog

`new_game_tests.cpp` runs the complete production `CreateMultiplayerGameDialog.cpp`,
`CreateMultiplayerGameServerPage.cpp`, `CreateMultiplayerGameBotPage.cpp`,
`BotSettings.cpp`, `CvarToggleCheckButton.cpp` and `ModInfo.cpp` with actual VGUI
controls, as a player uses them: open, choose, Start or Close, open again. It checks
which bot type, number and level are shown, what `CSBotConfig.vdf` holds afterwards,
which commands are sent and in what order, and which options bbot greys out. Cases
cover a missing, damaged or hand-edited file, a missing bbot model, bots switched off,
a choice whose message has not arrived yet, and Half-Life's page without bot controls.
Engine functions, the task bar and the game options page are doubles; no game runs.
`bot_settings` checks the rules behind this without VGUI.

Build with the shared component builder, supplying a current owning cache and SDL:

```sh
python3 tests/native/server_browser_ui/build_vgui_component.py --repo . \
  --packet build/new-game-ui --profile release --driver new_game \
  --recipe-cache build/runtime-macos-arm64-release \
  --sdl-library build/runtime-macos-arm64-release/runtime/Release/libSDL3.0.dylib
```

Run the resulting `vgui_tests` with the same arguments as `zbot_layout`:

```text
vgui-image filesystem-image generated-translations zbot-cstrike platform valve output language
```

Use `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy SDL_RENDER_DRIVER=software`. The game
folders are read-only inputs. The test writes only to `config` and `game` in the output
folder, which it empties first, and points the preferences and user data folders there.
