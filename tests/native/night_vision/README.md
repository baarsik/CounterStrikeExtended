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
- `glare-green`, `glare-white`: a dark scene, then a fade at 0.3 opacity at frozen full gain (both adaptation
  weights 0), saturates toward the ramp highlight. In game the fade raises adaptation first, so the glare stops
  near mid ramp.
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

## Verified in game

Checked on macOS ARM64 with a local listen server on de_dust2, 1920x1080 windowed, under Metal and under `-gl`,
using shots taken with the in-game `screenshot` command. Scene luminance is the mean Rec. 709 luma outside the HUD,
radar and view model.

- Effect: in the dark CT tunnel, night vision off reads 35. Green and white lift it to 107 with no clipped
  pixels, keep contrast and are monochrome. Classic reads 170 with 27% clipped. Grain changes every frame and is
  heavier in shadows. The vignette is soft. The HUD, crosshair, chat line and scoreboard keep their colours, the AWP
  scope overlay stays black, and no "Night vision effect unavailable" line appeared on either renderer.
- Daylight (T spawn): night vision off reads 128. Green and white read 133–136 with almost no clipping. Classic reads
  209–212 with 52–57% clipped. Metal and OpenGL agree within about 2 levels.
- Metal frame cost, uncapped with the window active: off 0.33–0.36 ms, Classic 1.16 ms, green and white 1.25 ms. The
  pass adds about 0.09 ms over Classic.
- Flashbang at the player's feet, measured in shots 15 frames apart at `fps_max 30`, with throw orders balanced
  across styles. "First visible" is the first shot whose scene structure (vignette and grain removed) reaches 2% of
  the settled view; "half" is the first shot at 50%. Means:

  | Renderer, spot | Style | First visible | Half |
  | --- | --- | --- | --- |
  | Metal, dark | Classic | 9.0 | 17.5 |
  | Metal, dark | Green | 8.0 | 18.0 |
  | Metal, dark | White | 10.0 | 21.0 |
  | Metal, daylight | Classic | 9.0 | 17.5 |
  | Metal, daylight | Green | 10.0 | 21.0 |
  | Metal, daylight | White | 10.0 | 21.0 |
  | OpenGL, dark | Classic | 7.0 | 14.0 |
  | OpenGL, dark | Green | 6.5 | 15.0 |

  Detail is never half restored sooner under phosphor than under Classic. The first faint detail can show up to one
  shot sooner, because Classic's additive green overlay keeps the screen clipped one shot longer from the same fade.
  Two flashbangs stacked into one hold (Metal, dark): first visible 6.5 against Classic's 7.0, half 15.0 against
  14.0. By the time the hold cap could release early in that case, detail has already settled.
- Video mode: `_setvideomode 1280 720` followed by `_restart` keeps the effect working at the new size under both
  renderers. Green, white and off all render correctly after the restart.

Pre-existing behaviour, unchanged here: how bright night vision looks depends on frame rate. The Classic light,
`EV_HLDM_CreateLight` in `src/cstrike/cl_dll/ev_hldm.cpp`, calls `CL_AllocDlight(0)` every HUD frame. Each light lives
0.1 s, so higher frame rates overlap more lights and brighten the scene the effect starts from.

| View | State | 30 fps | Uncapped (about 800 fps) |
| --- | --- | --- | --- |
| Dark tunnel | Off | 34.8 | 34.8 |
| Dark tunnel | Classic | 172 | 196 |
| Dark tunnel | Green | 103 | 128 |
| Daylight | Off | 130.6 | 130.6 |
| Daylight | Classic | 212.6 | 220.4 |
| Daylight | Green | 135.9 | 141.5 |

Night vision off never changes, and Classic shifts by the same share as phosphor. The light can't be switched off to
isolate the pass in a multiplayer session, because `R_ForceCVars` resets `r_dynamic` to 1 there. Uncapped under
OpenGL, Classic costs 6.6 ms a frame against 1.2 ms with night vision off, most likely from the same light.

Covered by fixtures only:

- A stay-out (`FFADE_STAYOUT`) tint, which stock CS never sends: policy `stay-out`, and `fade-release` on OpenGL and
  Metal.
- Glare saturating toward the ramp highlight happens only at frozen full gain (`glare-green`, `glare-white`). In
  game, a flash raises adaptation first, so the glare stops near mid ramp.

Not verified in game:

- A dark-to-daylight transition: the scripted noclip flight never left the tunnel.
- The OpenGL frame cost of the phosphor styles: the game window was covered during those timing windows.
- HLTV picture-in-picture views: not reachable in game. The guard that limits the effect to the main view is
  covered by code review.

Still needs a person:

- Interactive window resize.
- Windows x86 and x64.
