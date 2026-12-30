# Soft smoke hand-over

Follows smoke puffs from `CreateGasSmoke` to the renderer of soft smoke, and checks that the game draws exactly what it
drew before whenever soft smoke does not take them.

These parts are the production code: the particle library, the smoke puff of `tri.cpp`, the weather of `tri.cpp` and
`z_weather.cpp`, the engine's service (`soft_smoke.cpp`, `soft_smoke_shape.cpp`) with its description of the view
(`effect_view.cpp`), the view code around it (`r_trans.cpp`), the recorded drawing state and the render thread.
`extract.py` takes the functions out of `tri.cpp` and `z_weather.cpp` and the color call out of `r_triangle.cpp`
unchanged. The session and the renderer are stand-ins that write down what they get, so the tests need no graphics card.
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

`fog` checks which fog the renderer is told of: that of the map, matched or free fog, flat fog while a server's fog has
no grid in the view, and none under water or when the player turned it off. `fog-order` checks that puffs in fog go to
the renderer from far to near for the eye, even if the player is elsewhere.

`weather`, `weather-clouds`, `weather-random`, `weather-pictures` and `weather-views` check rain, snow, grass, wind,
ripples and splashes. Those behind all smoke are drawn before it. The others are drawn after it, as weak as the nearer
puffs of today's smoke would have left them, and the smoke itself does not change. Views without soft smoke keep their
order. `weather-clouds` and `weather-random` draw the same moment with today's smoke and with soft smoke. They follow
rays from the eye through the recorded pictures of today's smoke and compare each particle in its middle, and the
strength of all whole pictures together. Rain and wind mix their color with that of the puffs, so for them the tests
compare how much they change a dark and a bright view. `weather-pictures` checks what the service says about the
pictures of the smoke.

`colored-sprites` checks that a sprite with a color of its own stays a picture. `smoke-sprites` checks which sprites of
the engine are marked as smoke, for the glow of lamps behind them.

`culling` compares the sphere test of the particle library with the box test that smoke had before. A soft puff faces
the eye instead of the screen, so the box test loses puffs at the edge of the screen and next to the player.
