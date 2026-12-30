# Video options: server features and smooth light

`options_video_tests.cpp` compiles the complete production `OptionsSubVideo.cpp`, `OptionsFormPage.cpp`,
`CvarSlider.cpp`, `CvarToggleCheckButton.cpp` and `ModInfo.cpp` against actual VGUI controls. The shared builder is
`tests/native/server_browser_ui/build_vgui_component.py` with `--driver options_video`. `run.py` runs the result once
for each language of the game.

It checks the section "Depends on the server": when it is hidden, its rows and names, the line for every status of
`cse_client_features_api.h`, what Apply saves, and a list that the server's decision disables, also for the keyboard.
It also checks the row Effect quality, which shows only while the renderer can draw something that uses it. One of its
two features is invented and has no translation, the other is the real volumetric fog. The names of all features of this
build have to be there in every language, fit beside their lists and scroll into view.
The box "Smooth colors and light" is checked with a renderer that can draw it and one that cannot: the saved setting,
Apply, Reset, the keyboard, and the line under a grey box.
The texts have to fit in the Original and in the Smoked Tactical Glass style. The feature service, the engine's cvars
and the video modes are the test's own, so it needs no game.

Each run saves `server-features.bmp` and `server-features-smoked.bmp` in its output folder. The small scheme that the
suite uses has no colours, so the first picture is white. Give the test program an installed Half-Life's `platform`
directory as last argument to see the page.
