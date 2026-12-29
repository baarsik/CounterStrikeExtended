# Soft smoke

Checks the processor side of soft smoke (`src/engine/soft_smoke_shape.*`) and that the new smoke hides as much as
today's. The limits come from section 15 of the design; do not widen them to make a change pass.

| File | Content |
| --- | --- |
| `cover_tests.cpp` | Cover against today's smoke, folds, player-sized patches |
| `fog_tests.cpp` | The light of smoke in fog, and what appears in fog that today's smoke hides |
| `shape_tests.cpp` | Puff constants, tile lists, sprite density, noise tile |
| `reference.*` | The formulas of the design in double precision, written apart from the game and the shaders |
| `todays_smoke.*` | A frozen copy of how a smoke grenade moves and is drawn today |
| `views.*` | The 293 fixed views: simple places, eyes and players |
| `sprite.*` | The picture of a puff |
| `noise_sample.h` | A few texels of the noise tile, the same on every platform |

The smoke picture `sprites/gas_puff_01.spr` belongs to Valve and is not in this repository. The tests calculate a
picture with the same brightness and unevenness at each distance from the middle, and with a pattern of our own that has
no symmetry, so a sprite turned the wrong way is still noticed. To repeat the cover tests with the picture of an
installed game, set `CSE_SMOKE_SPRITE` to its path and run `soft_smoke_cover_tests cover`, `far-away`, `any-ray` and
`windows` by hand.

`two-clouds` looks past the rim of a near cloud at one far behind it. Fog may not turn the rim, where the near cloud
hides nothing yet, into an edge.

`against-today` draws figures behind and inside clouds in a street that the test makes up, with the fog of
`../volumetric_fog/fog_reference.*`. It counts the pixels in which today's smoke hides a figure in flat fog but the new
smoke in the new fog shows it. It is the measurement with which the rule for smoke in fog was chosen.
