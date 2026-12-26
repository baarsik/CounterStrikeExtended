# Voice and the view entity

```sh
cmake -S tests/native/voice_view_entity -B build/voice-view-entity -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/voice-view-entity --parallel
ctest --test-dir build/voice-view-entity --output-on-failure
```

Voice plays on the view entity. The test compiles the engine's `voice_sound_engine_interface.cpp` with the production
`CL_Parse_SetView` and `S_StopSound`, starts two voices and has the server move the view. The voices must follow the
view and still stop on request, other sounds of both entities must stay where they are, and a view message with an
invalid entity must change nothing. Mixing and spatialization are not covered.
