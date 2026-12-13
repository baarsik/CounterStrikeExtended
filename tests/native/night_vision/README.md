# Night vision fixtures

Configure from the repository root:

```sh
cmake -S tests/native/night_vision -B build/night-vision -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/night-vision --parallel
ctest --test-dir build/night-vision --output-on-failure
```

The `night-vision-policy-*` cases compile `src/engine/night_vision_policy.h` and
`src/public/night_vision_api.h` without a graphics library. They pin:

- `style`, `exposure`: saved `cl_nvgstyle` values (only exactly 1 and 2 select a phosphor style; NaN and
  fractions fall back to Classic) and the `+nvgadjust` to EV mapping.
- `gain`, `tone`, `ramp`, `vignette`, `grain`: the automatic gain clamps over the total gain, the tone
  curve, both color ramps at their anchor points, vignette symmetry and grain amplitude trends.
- `fade`, `glow`, `hold`, `adaptation`: how screen fades raise but never lower the measurement, how a bright
  fade's light adds to the luminance the tube amplifies (dark and modulate fades add none), how adaptation
  does not darken while a bright fade raises the measurement, and the adaptation weights, including zero and
  very long steps.
- `stay-out`, `hold-cap`: the hold's bounds. Under a stay-out tint, walking from daylight into the dark,
  adaptation follows the scene at the normal darkening rate and the gain recovers. A fade that wears off holds
  adaptation for at most the longest stock flashbang (`kMaximumFadeHoldSeconds`); a new fade holds again.
- `sanitize`, `slot`, `clock`: request validation, request lifetime (submitted frame and the next one)
  and adaptation resets after gaps, size changes and explicit resets.
- `query`, `frame`: optional interface validation and the per-frame values handed to the renderers.

These tests do not establish appearance, GPU or driver behavior, performance, or that the shaders match
the policy math. The renderers and in-game checks cover those separately.

## Real OpenGL cases

Pass the SDL3 library to also build `night_vision_gl_tests`, which runs `src/engine/night_vision_gl.cpp`
in a hidden 128x96 SDL OpenGL 2.1 compatibility window:

```sh
cmake -S tests/native/night_vision -B build/night-vision -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCSE_NIGHTVISION_SDL_LIBRARY=$PWD/build/runtime-macos-arm64-release/runtime/Release/libSDL3.0.dylib
```

Each `night-vision-gl-*` case compares read-back pixels with the policy functions (grain off unless named):

- `no-context`: without a current context `Supported()` and `Apply()` fail and `LastError()` says why.
- `uniform-green`, `uniform-white`: a uniform dark grey after an adaptation reset matches
  `Ramp(ToneCurve(Gain(L) * L))` at the center and that color times the vignette at the corner.
- `monochrome`: pure red and grey of equal Rec. 709 luminance give the same color.
- `adaptation`: a second frame without reset uses the brightening weight to move toward the new measurement.
- `fade`: a bright fade raises the measurement and its light enters the tube, so the result glares brighter.
- `fade-hold`: while a bright fade fades, adaptation holds at the flash; once the fade is gone it darkens.
- `fade-release`: the same weaker fade without the hold (stay-out, or past the cap) lets adaptation darken.
- `glare-green`, `glare-white`: a dark scene at full gain, then a fade at 0.3 opacity before adaptation moves,
  saturates toward the ramp highlight.
- `halo`: a white square glows into the black around it, and the glow is gone 48 pixels away.
- `grain`: grain varies per pixel and a different seed gives a different pattern.
- `sub-rectangle`: pixels outside the processed rectangle stay unchanged; the vignette follows the rectangle.
- `state`: blend equation, matrix mode, bound program (0 and non-zero), separate read/draw framebuffers,
  the active texture unit and the texture bindings on units 0-2 are restored, and the result lands in the
  draw framebuffer.
- `multisample`: a 4-sample framebuffer gives the same result as a single-sample one.
- `resize`: full size, then 64x48, then full size again, then again after `Shutdown()`. Each time the center
  matches the oracle, the corner carries that rectangle's own vignette and nothing outside the rectangle
  changes, so targets left over from an earlier size would show.
- `fast-adaptation`: 1200 frames at 1000 fps weights darken from grey 102 to grey 64 and match a 32-bit float CPU
  simulation of the adaptation. A half-float store drifts visibly here.

These cases establish that one driver runs the pass chain and that its output matches the policy math within
2/255 (3/255 where the vignette is involved). They do not cover Windows drivers, the 4.2 compatibility
context the engine creates, performance, or how the effect looks in game.
