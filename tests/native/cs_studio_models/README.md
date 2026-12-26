# Counter-Strike client studio models

Runs the production `StudioModelRenderer.cpp` and `GameStudioModelRenderer.cpp` over small studio models built in
memory, with the engine interfaces replaced by stubs. macOS only.

```sh
cmake -S tests/native/cs_studio_models -B build/cs-studio-models -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/cs-studio-models --parallel
ctest --test-dir build/cs-studio-models --output-on-failure
```

`valid` and `full-size` check the bone transforms of well-formed models, the second with the most bones and
controllers a model may have. `standing-turn` checks that the legs of a player who turns on the spot stop as close to
the view as the server poses them, from 60 to 1000 FPS, both for ReGameDLL and for Valve's original server code. Every
other case starts from a valid model or entity state and changes one field: a
count larger than the renderer's arrays, an index outside them, a missing sequence group file, an unterminated bone
name, a frame rate that is not a number, or a weapon or player model of another type. The renderer must stay inside
its arrays, which AddressSanitizer and UndefinedBehaviorSanitizer check, and must keep drawing the rest of the model.
