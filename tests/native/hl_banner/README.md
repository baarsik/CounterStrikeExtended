# Half-Life banners and voice icons

A server can send the spectator banner any number of times. VGUI1 bitmaps have no
destructor, so each replaced banner used to keep its pixels and its texture. This
component runs the production `CImageLabel::LoadImage` with the real VGUI1 bitmap and
checks that the label keeps one bitmap, shows the newest pixels and frees the rest.

Every map loads the nine voice icons again. The second test runs the production
`CVoiceStatus::VidInit` and `FreeBitmaps` and makes the same checks for them.

The file loader, the label and the drawing services are stand-ins, so textures are
checked through the bitmap that owns them. No game is started.

```sh
cmake -S tests/native/hl_banner -B build/hl-banner -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/hl-banner --parallel
ctest --test-dir build/hl-banner --output-on-failure
```

`CSE_BANNER_SOURCE` and `CSE_VOICE_SOURCE` can select a preserved `vgui_CustomObjects.cpp`
and `voice_status.cpp` for negative controls.
