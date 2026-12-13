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
- `fade`, `adaptation`: how screen fades raise but never lower the measurement, and the adaptation
  weights, including zero and very long steps.
- `sanitize`, `slot`, `clock`: request validation, request lifetime (submitted frame and the next one)
  and adaptation resets after gaps, size changes and explicit resets.
- `query`, `frame`: optional interface validation and the per-frame values handed to the renderers.

These tests do not establish appearance, GPU or driver behavior, performance, or that the shaders match
the policy math. The renderers and in-game checks cover those separately.
