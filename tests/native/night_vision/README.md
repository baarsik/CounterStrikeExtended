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

The `night-vision-request-*` cases run `src/engine/night_vision.cpp` with the functions of the client library that
receive the switch and draw night vision, for every style. They pin what the engine tells bloom, which has no glow in a
view with night vision:

- `toggle`: on from the first picture after the message that switches it on, and off from the second picture after the
  one that switches it off. The client library draws the overlay of Classic alone, the engine the phosphor styles.
- `fallback`, `views`, `change-style`: also without the phosphor pass, for spectators, and while the style changes.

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
radar and view model. Timed and uncapped samples count only while the game window was active: the engine sleeps
20 ms a frame while it is not (`CEngine::Frame`, no cvar), and Metal stops presenting while it is covered.

Only Classic creates the scene light now. `CHudNightVision::Draw` calls `EV_HLDM_CreateLight` (a 0.1 s
`CL_AllocDlight(0)` light, every frame) only on the Classic path: the Classic style, or the fallback when the
phosphor pass is unavailable. Under phosphor the light used to stack up over frames and outlive the toggle, so
turning phosphor off flashed the screen green. 30 frames after turning white off, uncapped, the scene read RGB
85/157/58 against 40/34/28 with night vision off throughout. Now every frame after the toggle matches the control,
for white and green, at 30 fps and uncapped.

- Effect: in the dark CT tunnel, night vision off reads 35, green 104 and white 95. Classic reads 170–173 with about
  27% clipped. The following were checked before the light change and the white tint: neither phosphor style clipped
  any pixels, contrast held and the image was monochrome, grain changed every frame and was heavier in shadows, and
  the vignette was soft. The HUD, crosshair, chat line and scoreboard kept their colours, the AWP scope overlay stayed
  black, and no "Night vision effect unavailable" line appeared on either renderer.
- Daylight (T spawn): night vision off reads 132, green 127 and white 114.5. The "almost no clipping"
  figure was measured before the white tint. Classic reads 209–214 with 52–57% clipped. Without the light, daylight green is about 7% darker than before (136 → 127), because
  the gain is already at its lower clamp there. The dark tunnel is unchanged at 30 fps.
- White phosphor is a cool blue-white. Mean scene RGB on Metal: dark tunnel 77/96/130, daylight 94/117/155. The white
  luma values above (dark 94.6, daylight 114.5) are derived from these means with the same Rec. 709 weights, not
  measured separately. White now reads darker than green because the blue-white ramp carries less luminance.
- Frame rate: under phosphor, the image no longer depends on frame rate. Mean luma at 30 fps against uncapped
  (about 1900 fps):

  | View | State | 30 fps | Uncapped |
  | --- | --- | --- | --- |
  | Dark tunnel | Off | 35.2 | 35.2 |
  | Dark tunnel | Classic | 172.8 | 197.1 |
  | Dark tunnel | Green | 103.9 | 103.9 |
  | Dark tunnel | White (before the tint) | 105.1 | 105.1 |
  | Daylight | Off | 131.6 | 131.6 |
  | Daylight | Classic | 213.8 | 221.1 |
  | Daylight | Green | 126.6 | 126.6 |
  | Daylight | White (before the tint) | 127.5 | 127.5 |

  The White rows were measured before the white tint; the tint does not change frame-rate dependence. The ramp is a
  fixed mapping applied after the gain, so it changes the colour but not how the image responds to frame rate.
  Classic still brightens with frame rate, because more of its 0.1 s lights overlap. That is existing Classic
  behaviour, left unchanged. In multiplayer, `R_ForceCVars` resets `r_dynamic` to 1, so the light can't be switched
  off there.
- Frame cost, uncapped, median of blocks of 2000 frames:
  - OpenGL, after the light change: off 0.78 ms, Classic 5.30 ms, green and white 1.42 ms. The pass adds about
    0.64 ms over off.
  - Metal, measured before the light change, when phosphor still paid for it: off 0.33–0.36 ms, Classic 1.16 ms,
    green and white 1.25 ms.
- Flashbang at the player's feet, measured before the light change and the white tint, in shots 15 frames apart at
  `fps_max 30`, with throw orders balanced across styles. "First visible" is the first shot whose scene structure
  (vignette and grain removed) reaches 2% of the settled view; "half" is the first shot at 50%. Means:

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
  renderers. Green, white and off all render correctly after the restart. This was checked before the light change
  and the white tint.

Covered by fixtures only:

- A stay-out (`FFADE_STAYOUT`) tint, which stock CS never sends: policy `stay-out`, and `fade-release` on OpenGL and
  Metal.
- Glare saturating toward the ramp highlight happens only at frozen full gain (`glare-green`, `glare-white`). In
  game, a flash raises adaptation first, so the glare stops near mid ramp.

Not verified in game:

- How adaptation behaves on a dark-to-daylight transition. `noclip` works only in single player (`Host_Noclip_f`
  refuses it under deathmatch), and rising 20–60 frames from the CT spawn does reach daylight. But in that session
  the team menu stayed in front of every shot, and the scene changed during the one-second rise, so the gain curve
  could not be measured.
- A full flashbang white-out under white phosphor after the tint. The fade is drawn after the pass, so it should
  stay white, but this hasn't been re-checked now that the ramp highlight is blue-white.
- HLTV picture-in-picture views: not reachable in game. The guard that limits the effect to the main view is
  covered by code review.

Still needs a person:

- Interactive window resize.
- Windows x86 and x64.
