# Soft smoke hand-over

Follows smoke puffs from `CreateGasSmoke` to the renderer of soft smoke, and checks that the game draws exactly what it
drew before whenever soft smoke does not take them.

These parts are the production code: the particle library, the smoke puff of `tri.cpp`, the engine's service
(`soft_smoke.cpp`, `soft_smoke_shape.cpp`), the view code around it (`r_trans.cpp`), the recorded drawing state and the
render thread. `extract.py` takes the functions out of `tri.cpp` and the color call out of `r_triangle.cpp` unchanged.
The session and the renderer are stand-ins that write down what they get, so the tests need no graphics card.
`native/soft_smoke` tests the shape itself.

| File | Contents |
| --- | --- |
| `handover_tests.cpp` | The cases |
| `client_side.cpp` | The client library's side, with a triangle API that records every call and value |
| `engine_side.cpp` | The engine's side, with the stand-ins |
| `scene.h`, `engine_side.h` | What the three show each other; the headers of both sides do not fit into one file |

Most cases run without a render thread and with one. `ownership`, `views` and `restart` hold the render thread back
while the game goes on. A fault there can also show as a hang, so the suite has a short time limit.

`support` checks what servers learn about the renderer: no answer before there is a scene, one that a minimized window
does not change, a failure that stays until the next renderer, and whether antialiasing is the reason.

`culling` compares the sphere test of the particle library with the box test that smoke had before. A soft puff faces
the eye instead of the screen, so the box test loses puffs at the edge of the screen and next to the player.
