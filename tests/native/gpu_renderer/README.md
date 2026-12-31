# GPU renderer qualification

These fixtures run the production renderer on real SDL_GPU devices: Metal on macOS, Direct3D 12 on
Windows and Vulkan on both. [Running the fixtures](#running-the-fixtures) has the commands. Cases that
need a device are registered once per driver, with the prefix `metal-`, `d3d12-`, `d3d12-warp-` or
`vulkan-`. Every such case prints the driver and device, and fails if SDL opened another driver.

Nonfinite geometry is filtered at primitive assembly. Triangles and line segments retain their
original connectivity across gaps in strips, fans and loops; quads and convex polygons are whole
primitives. Other primitives in the same packet survive, including shared indexed geometry.
Flat shading uses the original provoking color, and disabled texture coordinates do not invalidate
visible geometry. Bad transforms discard only packets using them; restoring the matrix resumes drawing.
Structural errors, invalid indices and storage limits remain errors. The first numeric discard is
logged once per GPU session.

The production recorder uses `RejectionPolicy::IgnoreCall`. An invalid legacy call that leaves capture
state unchanged is dropped, as OpenGL ignores it: for example `glEnd` without `glBegin`, a matrix stack
underflow, an unknown query, or a server-supplied frustum, fog or polygon-offset value that is invalid
or not finite. The first rejections are logged. Display-list replay failures, a `glEnd` that cannot close
its primitive, allocation failures and device errors still fail the frame. Before a draw that could
exceed the per-frame packet, vertex or event quota, capture submits the open partial frame. Replay skips
a draw whose texture or state cannot be represented on the GPU, logs it once, and keeps the rest of the frame.
CPU capture fixtures keep the default `RejectionPolicy::Latch`.

`renderer-nonfinite-geometry` covers the CPU topology and attribute cases. `<driver>-session-device`
compares full images of clean and mixed-invalid draws for indexed and nonindexed GPU submissions.
Shared effect input, simulation and pool-reuse checks live in [effects_safety](../effects_safety/README.md).

The session encodes ordered scene, HUD, radar and backdrop work into one pending SDL_GPU
command buffer. Presentation, synchronous readback/finish, resize, an exceptional
128 MiB upload-pressure boundary and every 1024 streaming chunks submit it. Metal rejects a
command buffer that references tens of thousands of buffers as out of memory and then fails
every later submission, which froze the picture after a map build streamed thousands of small uploads. Presentation submits the scene, including its
copy to the retained final color, before waiting for a drawable; a second short command
buffer then acquires the drawable and copies the final image to it. Streaming storage retires by submission fence,
with a 128 MiB retained vertex/index/transfer cache (three measured 41 MiB working sets). Direct effect textures and cached panel
meshes share the upload accounting. MSAA samples are preserved between passes and resolved
only before a scene consumer; the separately retained presented image remains readable
while the next scene is in progress.

Sampled textures are cached by immutable version and evicted least recently used first.
A new subimage version of a named texture patches the GPU image of the newest cached
version of the same object when no draw in the current segment samples that version;
only the changed regions are uploaded. A sampled-texture allocation failure first releases
images the segment does not use, and a failed resident mesh page streams its surface.
Pipeline and sampler caches trim their least recently used entries.

Set `CSE_GPU_FRAME_STATS=/absolute/path/counters.csv` to collect opt-in cumulative
per-presentation counters and CPU timings. Difference consecutive rows for frame costs;
`frame` identifies the latest recorder segment, since effects can split capture segments.
Counts include scene/effect draws, submissions, render/copy passes, scene resolves, uploaded
bytes, blocking fence waits, visible-window drawable misses, unready prefetched drawables, sampled-texture patches and preparation/stream allocations/evictions. Cache/working byte columns are
instantaneous submission sizes; other counters are cumulative. Timings measure CPU preparation, encoding, waiting and
presentation, not GPU execution. In the game this work runs on the render thread, beside the main
thread's own frame. Leave this variable unset for performance measurements.
Debug groups identify legacy scene/HUD and radar/backdrop encoding. Diagnostics introduce
no extra GPU synchronization.

`<driver>-session-device` additionally compares separate and batched UI pixels exactly at
1x/4x MSAA with translucent overlap, flat/smooth shading, wire/fill and invalid neighboring
quads. `<driver>-radar-effects` checks more than 64 effects in one pending frame, one retained quad per
panel that style changes reuse without uploads, and pressure submissions for changing textures.
`metal-swapchain-missing-drawable` forces a nil CAMetalLayer drawable against the
real source-built SDL provider. The acquisition must return no swapchain texture,
then a later acquisition must still work. This checks the macOS provider patch.
Hidden, minimized and occluded windows keep the retained presentation readable
without waiting for a drawable that cannot reach the display. Presentation
resumes on the next visible frame. On macOS, SDL's hidden, minimized and occluded flags
change only from AppKit notifications, so a window AppKit currently reports as
visible and unoccluded presents even when SDL's cached flags disagree; the
session fixture forces such stale flags. The engine logs a lasting disagreement
and runs of missing drawables to the console. If a window temporarily reports zero pixel
size, including before its visible flag updates during a transition, scene work
is submitted and the last retained presentation remains readable until a
nonzero size returns.
Direct3D 12 and Vulkan wait for a swapchain image with and without VSync. Without it they present
immediately, or through a mailbox where the driver has no immediate mode. On Windows the window's
visibility comes from Win32.
With Metal and VSync off, a helper thread waits in `nextDrawable` and keeps one drawable ready
through the provider patch's drawable source, and presentation takes it without
waiting for a drawable or for a presentation still in flight. When none is ready the
frame is not presented, as an OpenGL swap without VSync would not wait, and the
`drawables_not_ready` counter records the skip. Each request the helper makes that the layer
answers with no drawable counts in `drawable_misses`, so compositor failures stay apart from
ordinary prefetch latency. Windows keep the layer's default
drawable pool. With VSync on, presentation waits for the next drawable as before.
The session fixture checks that an uncapped window presents through the nonblocking
acquisition, that helper requests the layer answers with no drawable count as drawable
misses, and that VSync returns to the waiting one.
Without VSync, the game loop's frames also ask for no drawable when they come sooner than the window's
display can show them. Such a frame is drawn and retained, but counts neither as a drawable miss nor
as an unready drawable. A frame that finds no drawable ready leaves its turn to the next one.
`metal-session-present-limit` states that its hidden window can present, so it needs neither the
screen nor the keyboard.
`<driver>-fog-shader-*` draws with a grid of volumetric fog. Draws without a mark, or without a grid, have to stay the
same to the last bit and cost the same; a grid of the server's own color has to give today's flat fog exactly for each
fragment shader and sample count. The other cases compare places, sky, additive draws, the way from the last whole slice
to a surface (`rest`) and the passes that fill a grid with the reference of `../volumetric_fog`. Debug builds leave out
the pixels where two triangles meet for masked surfaces with MSAA: there the Metal driver treats shaders that were not
optimized differently.
`<driver>-smooth-light-*` draws with noise and smooth light. Draws without a mark, and those that never change, have to
stay the same to the last bit and cost the same.
`<driver>-mesh-pages` counts both GPU and transfer-buffer ownership/capacity.

## Running the fixtures

The fixtures use the SDL3 that the runtime build compiled, with this repository's patches. They do not
replace the bounded prototype tests. On macOS 14+ ARM64, from the repository root:

```sh
cmake -S tests/native/gpu_renderer -B build/gpu-renderer \
  -DCMAKE_BUILD_TYPE=Release \
  -DCSE_GPU_SDL_LIBRARY="$PWD/build/runtime-macos-arm64-release/runtime/Release/libSDL3.0.dylib" \
  -DCSE_METAL_COMPILER="$(xcrun --toolchain Metal --find metal)" \
  -DCSE_METAL_LINKER="$(xcrun --toolchain Metal --find metallib)"
cmake --build build/gpu-renderer --parallel
ctest --test-dir build/gpu-renderer --output-on-failure
```

On Windows, in an x64 Visual Studio developer prompt, name the import library and the DLL:

```bat
cmake -S tests/native/gpu_renderer -B build/gpu-renderer -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCSE_GPU_SDL_LIBRARY=C:/path/to/SDL3.lib -DCSE_GPU_SDL_RUNTIME=C:/path/to/SDL3.dll
cmake --build build/gpu-renderer
ctest --test-dir build/gpu-renderer --output-on-failure
```

| Option | Effect |
| --- | --- |
| `CSE_GPU_TEST_VULKAN_LIBRARY` | Vulkan loader or driver to load; adds the `vulkan-*` cases. A SwiftShader library works. |
| `CSE_GPU_TEST_DRIVERS` | Drivers to register: `metal`, `direct3d12`, `warp` and `vulkan`. CMake caches the default, so set it again after adding a Vulkan library to an existing build. |
| `CSE_GPU_SANITIZERS` | ASan and UBSan on macOS. Use a separate build directory. |

The depth cases need an SDL3 with `DepthSamplingPatch.cmake`: without it, SDL asserts on the debug device when a
multisampled depth texture is bound. Neither SDL nor the graphics debug layers report a pass that reads a texture it
attaches, so every fixture built with `sdl_probe.cpp` fails if one of its passes does. In the smoke cases the probe also
fills targets whose old content a pass gives up with values that are not numbers, because reading them shows only on some
drivers.

`gpu_smoke_tests` started by hand compares every pixel with `CSE_SMOKE_BLOCK=1` instead of one in 16, and writes the
scenes, the drawn and the calculated pictures into the folder that `CSE_SMOKE_PICTURES` names.
`gpu_fog_tests` started by hand writes its pictures into the folder that `CSE_FOG_PICTURES` names.

A fixture started by hand takes its driver from `CSE_GPU_TEST_DRIVER`. `CSE_GPU_TEST_SOFTWARE_ADAPTER=1`
moves Direct3D 12 to WARP, the software adapter of Windows. A case that fails on the graphics card and
passes on WARP points at the display driver.

Pixel fixtures need a logged-in desktop session. The parity cases also create an OpenGL context as their
reference, so their result depends on that OpenGL driver too. The engine's requirement to run without
OpenGL is checked separately in the game.

| Fixture | Evidence |
| --- | --- |
| `renderer-draw-preparation` | Matrices, indexed topology, provoking vertices, texture conversion and uniforms |
| `<driver>-session-device` | Actual render/readback, resident upload reuse, exact mesh/immediate color/scroll/detail/fog/blend/wire output, indexed offsets, adjacent draw coalescing with uniform/texture/scissor barriers and transparent order, texture versions, palette enable, incomplete textures, sampler min/mag, explicit four-tap border anisotropy, clears, viewport mapping, failure retirement, scene submission before drawable acquisition, subimage patches with pending and same-segment isolation, cache recency, allocation-failure recovery and the per-submission streaming chunk limit |
| `<driver>-session-presentation` | Presentation through the real window: hidden and resized windows, retained images, VSync changes and submission order |
| `metal-session-layer-presentation`, `metal-swapchain-missing-drawable` | CAMetalLayer drawables, prefetching and stale AppKit window state |
| `metal-session-present-limit` | Without VSync, a frame that comes too soon for the display asks for no drawable and stays readable; a frame outside the limit is presented |
| `renderer-shader-catalog`, `<driver>-shader-catalog` | Embedded shader code against the catalog, and creation of every shader on the device |
| `renderer-memory-pressure-monitor` | The system memory-pressure notification of the current platform |
| `<driver>-driver-nearest-anisotropy` | Nearest filters stay nearest with anisotropy 16 |
| `<driver>-driver-narrow-uploads` | Uploads and patches of textures narrower than 64 texels, whose rows Direct3D 12 pads |
| `<driver>-driver-polygon-offset` | Fractional polygon offsets move a coplanar decal in front |
| `<driver>-driver-masked-coverage` | Alpha-tested surfaces in a multisampled scene: the edge stays where it was, clear and solid texels are unchanged up close and far away, uncovered samples keep their depth, and 2D, blended and single-sample drawing keep the exact test |
| `<driver>-driver-water-ripple` | Every water pixel against the wave in double precision, at one and four samples, with blending and a still surface after it |
| `<driver>-driver-radar-unclipped` | Radar batches without a clip rectangle |
| `<driver>-driver-scene-descriptor-heaps`, `-glass-descriptor-heaps` | More three-sampler binds in one command buffer than a Direct3D 12 sampler heap holds, with checked pixels; the second keeps the glass vertex sampler bound across a heap change |
| `<driver>-driver-scaled-blit` | Scaling and letterboxing by the renderer's own blit and by SDL's |
| `<driver>-driver-unpresented-submissions` | Thousands of submissions without a present do not grow memory, and a window that cannot present keeps its present mode |
| `<driver>-depth-single`, `-depth-multisample` | Every sample of the scene's depth, read by a shader at one and four samples, against the depth that the surfaces have there: after the first part of a scene, after a second part drawn with the same depth, after an effect that blends by it into the scene, and after a new size, a new sample count and a new device. The scene's picture is the same byte for byte as with a depth target that shaders cannot read |
| `<driver>-depth-usage` | The depth is offered to effects at every sample count the backend can read, and on Vulkan only at one and four |
| `<driver>-depth-attached` | `GpuEffectPass` refuses to read a depth, color or resolve target of its own pass, names the reason and binds nothing |
| `<driver>-smoke-single`, `-smoke-multisample` | Soft smoke over a yard with a wall, posts, a thin fence and wires thinner than a pixel, at 1366x768 and both qualities, against the picture that the reference of [soft_smoke](../soft_smoke/README.md) calculates from the scene's depth samples: 99.9 percent of the smoke's pixels within 2 levels at high and 7 at low quality, and none off by more than 20. Views from outside, inside, above and far away, a young cloud, smoke at the edge of the screen and three clouds |
| `<driver>-smoke-passes` | The same limits in small pictures, behind wires, from above and along a wall. Also with two samples where the backend has them. In addition at most 200 pixels in a million differ by more than 2 levels from the same passes calculated in double precision, which can judge a depth on a threshold otherwise |
| `<driver>-smoke-random-views` | The same limits in random views, in pictures from 341x256 to 1920x1080, with and without wires. The seeds are those at which an earlier composite, which only interpolated between smoke texels, missed them |
| `<driver>-smoke-players` | The same limits with 14 player-sized figures in, behind and beside the smoke, seen from near, from far and through every zoom. No 3x3 pixels that hide a figure in the calculated picture (under 4 levels of a white figure on black) show it (over 8), and none show more than 3 levels more of it |
| `<driver>-smoke-floors` | The same limits over a bare black floor from far away and through a zoom, and in pictures of 97x75 whose edges cut the smoke. In addition no row of the picture is off by more than 1 level on average at high and 2 at low quality, which would show as a line |
| `<driver>-smoke-many-puffs` | The same with 32, 33, 1875 (all that the client can hold) and 4000 puffs |
| `<driver>-smoke-sizes` | The same from 1x1 to 641x483 and for views in a part of the scene, one after the other with one renderer; pixels outside the view stay byte for byte |
| `<driver>-smoke-sample-counts` | Two and eight samples show the same smoke as four, which has shaders of its own, where the backend can read their depth |
| `<driver>-smoke-depth-ranges` | Every depth range that the engine uses, also a reversed one, shows the same smoke |
| `<driver>-smoke-scene-continues` | The smoke leaves every depth sample unchanged and the scene goes on with them; two views in one command buffer keep their own puffs |
| `<driver>-smoke-no-puffs` | A view without a visible puff adds no pass, copy, draw or texture and changes no pixel; with puffs there are three passes at high quality and four at low |
| `<driver>-smoke-lifetime` | A failure of each texture leaves the renderer not ready, unusable frames are refused with a reason, and sprites, sizes, sample counts and devices can change |
| `<driver>-smoke-fog` | The limits of the pictures without fog in flat, matched and free fog, against the calculated light of the smoke in fog: near, inside, above, from far away and from beyond the end of the fog's grid, one cloud over the rim of another, figures between two clouds in strong fog, and views in a part of the picture, at one and four samples. The scene behind the smoke stays plain |
| `<driver>-smoke-fog-edges` | Two clouds, one far behind the other: fog adds at most 5 levels to a step between two neighbouring pixels, so the rim of the near one, which hides nothing yet, shows no edge |
| `<driver>-smoke-fog-cover` | Smoke without light of its own over a white scene looks the same in every fog as without fog, so fog does not change how much it hides. At most 10 values in a million may be one level brighter |
| `<driver>-smoke-fog-light` | Smoke between two slices of the fog's grid: sunlit air behind it does not change it, and sunlit air between the slice and the smoke changes it by 8 levels or more |
| `<driver>-smoke-fog-changes` | Fog costs one texture and no pass, only while there is fog and smoke; without fog the picture stays byte for byte. A missing grid, one that comes, changes its quality or goes with the map, a failing texture, which only costs the smoke its hue, two views with different fogs in one command buffer and another size |
| `<driver>-occlusion-single`, `-occlusion-multisample` | Ambient occlusion over a hall with crates, stairs, a slope, posts and pickets thinner than a pixel, at 1366x768 and both qualities, against the picture that the reference of [ambient_occlusion](../ambient_occlusion) calculates from the scene's depth samples: 99.9 percent of the shaded pixels within 1 level, none off by more than 3, and a mean error of at most 0.03 levels. These and the pictures of the next four cases also check that no pixel gets brighter, and that alpha and every pixel outside the view stay byte for byte |
| `<driver>-occlusion-sample-counts` | The same with two and eight samples, where the backend can read their depth |
| `<driver>-occlusion-sizes` | The same from 1x1 to 641x483, for views with more than 1600 rows, whose texels cover more pixels, and for views in a part of the scene with another view around them, one after the other with one renderer |
| `<driver>-occlusion-depth-ranges` | The same for every depth range that the engine uses, also a reversed one, and all of them show the same shade |
| `<driver>-occlusion-gradient` | Dark walls with noise whose light changes slowly: seen through a blur of 3 pixels, the shaded picture has a mean error of at most 0.1 levels. Shade without noise of its own would have more than 0.15 |
| `<driver>-occlusion-scene-continues` | The shade leaves every depth sample unchanged and the scene goes on with them; two views in one command buffer keep their own shade |
| `<driver>-occlusion-darkest` | The effect has the strength of the reference. At full strength the darkest corners lose 35 percent of their light and no pixel more, and strength 0 changes nothing |
| `<driver>-occlusion-passes` | A view costs four passes, and a copy with one sample. With more samples it costs a fifth pass, unless the scene has been resolved already, and the picture is the same |
| `<driver>-occlusion-fog` | Full strength in flat, matched and free fog, usual and dense, against the calculated picture within 1 level and against walls that were shaded before the fog within 2.25. Without regard to the fog, the shade would miss them by 2.5 or more. Pixels that show nothing but fog keep their color, and none gets brighter by more than 1 level |
| `<driver>-occlusion-fog-light` | A wall with crates between two slices of the fog's grid, once in dark and once in partly sunlit air: the light in the air adds the same with the shade as without, within 4 levels. Light behind the wall adds nothing |
| `<driver>-occlusion-fog-changes` | Matched fog without a grid counts as flat fog, a grid can come and go, only the fog that needs it reads it, and two views in different fog do not disturb each other. Fog costs no pass |
| `<driver>-occlusion-memory` | The textures that the renderer keeps for each size, sample count, quality and scene format, and none after its release |
| `<driver>-occlusion-lifetime` | A failure of each texture, pipeline and shader leaves the renderer not ready, unusable frames are refused with a reason, a draw that fails leaves the scene as it was, and qualities, sizes, sample counts and devices can change |
| `<driver>-occlusion-view-strength-zero` | Whole views that the engine's own functions draw through the real backend, see [ambient_occlusion_views](../ambient_occlusion_views). At strength 0 the order of drawing for the shade gives the same picture byte for byte as the usual order: with one and four samples, with and without fog, smooth colors and the depth trick, two views in a row each |
| `<driver>-occlusion-view-later-things` | No pixel changes where sky, water, models, sprites or see-through things are in front, and the solid parts of the map only get darker |
| `<driver>-occlusion-view-passes` | A frame with shade costs five passes more than one without: four of the shade and one because the scene goes on after it. With four samples it costs one resolve more. Without shade, the counts are the same before and after a shaded frame. With and without a render thread |
| `<driver>-occlusion-view-night-vision` | The shade makes a whole view darker by 0.2 to 0.7 levels, and the brightness that the real night vision passes adapt to falls by the same within the whole level that they round to. The gain in grey pictures tells that brightness to 0.3 levels |
| `<driver>-bloom-view-lamps` | In whole views of the engine, a lamp on a wall, a lantern, a see-through lamp and a sprite each make 50 pixels or more brighter, together less than a tenth of the picture, and none darker, with one and four samples. A lantern that is off or behind a crate changes nothing |
| `<driver>-bloom-single`, `-bloom-multisample` | Bloom over a room with lamps of several sizes and directions, a lamp of two faces, one that is see-through, one that is only a sprite, a bright wall and things in front of some lamps, at 768, 1080 and 1440 rows, against the picture that the reference of [bloom](../bloom) calculates: 99.9 percent of the changed pixels within 1 level, none off by more than 2, and a mean error of at most 0.05 levels. These and the pictures of the next cases also check that no pixel gets darker, and that depth, alpha and every pixel outside the view stay byte for byte |
| `<driver>-bloom-sample-counts` | The same with two and eight samples, where the device supports them, with nothing in front of the lamps |
| `<driver>-bloom-every-lamp` | The same with one lamp at a time. Each gives light, except for the one that is seen from behind |
| `<driver>-bloom-sizes`, `-bloom-depth-ranges` | The same from 64x64 to 301x2160, for views in a part of the scene, and for ranges of the stored depth in both directions |
| `<driver>-bloom-covered` | A player, the weapon and smoke before a lamp leave nothing of its glow, half a player, grey glass and very thin smoke a part, and none of them nor a flash adds any |
| `<driver>-bloom-lamps-behind-smoke` | Four lamps from bright white to dark grey behind the clouds of `SoftSmokeRenderer` and behind the same puffs as sprites, thin to thick. Once the smoke hides a tenth, no lamp stands out more than 1.25 times as much or by more than 2 levels more than without the glow, and a figure that covers half of the lamp changes no place by more than 2 levels more |
| `<driver>-bloom-thin-smoke` | Smoke that gets thicker in small steps takes the glow without a jump and never gives any back. Smoke that hides nothing leaves all of it |
| `<driver>-bloom-smoke-alpha` | The alpha of the scene is the share of the light that soft smoke lets through, within 3 levels. After many weak sprites, whose colors the scene rounds one by one, it may be 10 levels higher or 20 lower |
| `<driver>-bloom-large-lamps` | A lamp that fills most of the view, behind things of several sizes, and two such lamps behind each other, against the reference. A hundred behind each other give the picture of the nearest one, byte for byte |
| `<driver>-bloom-entering` | While a view turns, small, round and large lamps behind a wall come into it. The glow of a lamp in sight changes by at most 5 levels from picture to picture. It stays, except beside the large ones, which need so much that it has to fade |
| `<driver>-bloom-new-view` | A lamp that is fading looks in a new view, after a view of strength 0 and after one that is too small as in the first view of all, byte for byte |
| `<driver>-bloom-fog` | Flat, matched and free fog against the reference, the last two with a grid and without. The slices of the grid hold sums, so a glow that skips the rest of the way or the soft limit differs. Fog takes its share of the glow, and thick bright fog leaves none |
| `<driver>-bloom-unchanged` | Strength 0, a view without lamps, lamps that are out of sight, narrower than a pixel or no polygon, and lamps that are switched off leave every byte as it is. All but the last also draw, copy and create nothing |
| `<driver>-bloom-scene-continues` | What is drawn after the glow covers it, and two views in one frame keep their own lamps |
| `<driver>-bloom-passes` | Finding the lamps costs one pass and drawing the glow ten, and each uploads its triangles once. With more samples each costs another pass, unless the scene has been resolved already, and the picture is the same |
| `<driver>-bloom-memory` | Eleven textures with at most 11 MiB for each size and sample count, more only for views wider than 16:9 and never more than 32 MiB, and none after the release of the renderer |
| `<driver>-bloom-lifetime` | A failure of each texture, pipeline and shader leaves the renderer without a glow and the scene as it was, unusable frames are refused with a reason, a glow needs the lamps of its own view, and sizes, sample counts and devices can change |
| `<driver>-fog-grid` | The grid that `VolumetricFogRenderer` fills, layer for layer, against the one that the reference of [volumetric_fog](../volumetric_fog) calculates: light within 1 level, its share within 0.002. The slices hold sums and only the layer of the sky holds finished fog |
| `<driver>-fog-pictures` | Matched and free fog in five views of the test map, at both qualities: 99.9 percent of the pixels within 1 level of the calculated grid. Flat fog too, against its formula. Floors and walls pass the eye there, so their depth has to be right although some of their corners lie behind it |
| `<driver>-fog-values` | The same for 24 fogs with any values that a server can send, and suns of any color |
| `<driver>-fog-march` | How far the grid is from a march with 512 steps: 99.9 percent of the pixels within 0.9 levels in matched and 2 in free fog at High, and free fog within 2.9 at Low |
| `<driver>-fog-behind-walls` | A dark hall that ends at a wall with sunlit air directly behind it looks the same to the last bit as one with dark air there, for walls at, between and just in front of the slices of the grid |
| `<driver>-fog-open-air` | Evenly lit air within 1 level of the march, at the same depths and beyond the last slice |
| `<driver>-fog-motion` | Points of a ceiling with sunlit air above it while the eye walks and turns in small steps: how far each is from the march may hardly change over 24 pictures, in matched fog at High and in free fog |
| `<driver>-fog-last-slice` | Surfaces around the last slice and far behind it, without a jump and without the fog of the sky |
| `<driver>-fog-viewports`, `-fog-changes` | Views in a part of the scene and beyond its edges; another size, another quality and two views in one frame |
| `<driver>-fog-no-sun`, `-fog-no-sky`, `-fog-closed-end` | Maps without sun, views and maps without surfaces of the sky, and the air behind the sky for rising and falling rays |
| `<driver>-fog-large-map` | A light grid that does not fit into one upload |
| `<driver>-fog-failures`, `-fog-lifetime` | Every failed allocation and unusable frame is refused with a reason, and the renderer can start, stop and change its map |
| `<driver>-fog-memory` | The textures of a view take 24.1 MB at High and 8.7 MB at Low, exist only while a map with fog is on, and name the color that a pass clears them to for Direct3D 12 |
| `<driver>-fog-shader-noise` | Noise and smooth light over fog from the grid look as over flat fog of the same color: at most one value in a hundred is one level off. Surfaces with software borders get none, the sky gets noise |
| `<driver>-smooth-light-untouched` | Unmarked draws, and marked ones that are blended, without depth test or color, lines or with software borders, stay byte for byte at each sample count and cost the same. They create no shader |
| `<driver>-smooth-light-shaders` | Noise changes colors by at most one level in each fragment shader, keeps alpha and the alpha test, and costs no draw, pass, copy or binding |
| `<driver>-smooth-light-greys` | All 256 greys stay as they are, plain, textured and lit |
| `<driver>-smooth-light-gradient` | Dark light that rises slowly over a texture: seen through a blur of 3 pixels, noise leaves a mean error below 0.05 levels. Without noise the same wall has more than twice that |
| `<driver>-smooth-light-sample-counts` | The noise is the same for every sample count |
| `<driver>-smooth-light-reading` | Light pages with any light, read four times and once, against the reference of [smooth_light](../smooth_light): 99.9 percent of the colors within 1 level |
| `<driver>-smooth-light-fallback` | The same with a driver that does not sample RGB10A2, where the pages have 8 bits |
| `<driver>-smooth-light-values` | All 1024 values of each color and the four of alpha in an RGB10A2 page reach the picture |
| `<driver>-smooth-light-updates` | An RGB10A2 page that is made, changed in part, given again and made in the other format looks like a new one. A part uploads only its texels, and the same texels again upload nothing |
| `<driver>-smooth-light-decal` | A blended decal over the edge of a shadow stays within 1 level of its wall, and does not if it reads the light in another way |
| `<driver>-smooth-light-failures`, `-smooth-light-lifetime` | Without one of the shaders or the pipeline, marked draws look as unmarked ones. The shaders come with the first marked draw and go with the device |
| `renderer-depth-shaders` | The committed Direct3D 12 and Vulkan code of the depth cases matches `shaders/hlsl/` and the production `bindings.hlsli`; `compile_shaders.py` rebuilds it |
| `<driver>-mesh-pages` | Actual page rollover, bounded 128 MiB residency, equivalent streaming under cache pressure, sole-page retirement during pending work and balanced GPU buffer ownership |
| `<driver>-renderer-backend-lifecycle` | Startup upload, flush/reopen, retained presentation capture across pending window resizes, absent-presentation handling, real-window resize/minimize/restore, teardown and sticky errors |
| `<driver>-renderer-backend-large-precache` | 768 MiB of retained source textures through the production backend, followed by first-use rendering of early and late uploads |
| `<driver>-renderer-backend-ram-budget` | Runtime budget selection below, at and above 8 GiB of installed RAM, including unavailable RAM information |
| `<driver>-renderer-backend-device-mode` | Actual SDL_GPU device creation enables validation only in Debug, independently of NDEBUG |
| `<driver>-renderer-backend-startup` | Startup failures are reported and leave nothing behind, the first frame is drawn, read back and presented, and a later start works |
| `<driver>-renderer-backend-pacing` | Drawing happens on the render thread, at most one earlier frame or view is unfinished when the caller goes on, and VSync or a requested wait covers the caller's own frame |
| `<driver>-renderer-backend-present-limit` | Metal game frames keep to the display's refresh rate without being reported as paused, and other frames ignore it; other drivers have no limit |
| `<driver>-renderer-backend-smooth-color` | Without the shaders for noise and smooth light the picture is the usual one, and the console names the reason once per start |
| `<driver>-renderer-backend-inline-*` | The `renderer-backend` cases above without the render thread, as `-norenderthread` runs the game |
| `renderer-window-startup` | The engine's own window and renderer startup: flags, saved choices, fallback order, messages and one remaining window |
| `renderer-window-switches` | `-norenderthread` and `-nomsaa` reach the renderer; needs no device and shows no window |
| `renderer-policy` | Rules that need no device: backend traits, samplers, depth bias, upload rows and the parity mode |
| `renderer-selection` | Default/override/conflict policy, Metal-disabled and non-Apple behavior |
| `radar-public-release` | Actual engine interface factory/table callback: null, half-null, stale and current-unavailable handles |
| `<driver>-radar-effects` | Layer depth/order, independent base/lightmap modulation, the same map colors from light pages with 8 and 10 bits, tone, texture lifetime, generated-image retirement, aggregate map-index/per-draw expansion bounds, one geometry upload for a map of thousands of polygons, glyph shadow, pre-HUD blur and odd resize |
| `<driver>-lifetime-names` | 131,072 generations with one live reservation, all 65,535 simultaneous names, explicit exhaustion and reuse |
| `<driver>-lifetime-session` | 96 completed NPOT updates under a three-image source budget, exact retained bytes, persistent live-cache reuse and no image reupload after redundant sampler parameters |
| `<driver>-lifetime-radar` | 96 register/upload/delete cycles without querying stale handles, exact source reclamation and balanced actual SDL GPU ownership |
| `<driver>-lifetime-radar-records` | 96 abandoned identities with counted weak control blocks, proving stale registry records are erased at frame sweeps |
| `<driver>-lifetime-queued-reuse` | Deleted/reused numeric name, distinct generations/service handles, independent old/new queued pixels and final source retirement |
| `<driver>-effect-thread-sequence` | Eight mixed frames of scene segments, night vision, radar and Smoked panels, whose textures change right after they were drawn: the pixels and results of a render thread equal those without one at one and four samples, both while it works beside the recording and when it starts only after a whole frame is recorded |
| `<driver>-effect-thread-texture-versions` | A sprite, glyph, palette or scene texture that is dropped, uploaded again or replaced right after a queued draw still draws its old contents, and its storage and GPU copy are released afterwards |
| `<driver>-effect-thread-map-images` | Twelve cycles of building, drawing and releasing a map image before its draw has run, beside an image that stays, without a leaked GPU texture |
| `<driver>-effect-thread-smoked` | What `CaptureSmoked`, `DrawSmoked` and `SmokedCaptureRequested` return with and without a render thread, for refused captures and for the frames around a smaller and a larger size; `RecaptureSmoked` after a picture painted over an empty captured scene, at one and four samples, and without a request |
| `<driver>-effect-thread-windows` | `CaptureSmokedSurfaces` with two overlapping windows on a dimmed screen: the upper one shows the lower one, elsewhere exactly the undimmed scene of a single capture, and an earlier panel keeps its look; the lower one gains an edge and contrast, and thin lines in it blur evenly; without overlap no GPU pass runs. With and without a render thread, at one and four samples and at a size that is no multiple of a blur texel |
| `<driver>-effect-thread-failures` | A GPU allocation or pass that fails on the render thread is reported by the next call of its kind, once, and the effect then recovers; a failing map build reports itself and leaves no GPU texture behind |
| `<driver>-effect-thread-teardown` | A new graphics generation, or taking the effects off the thread, waits for their queued work and releases their GPU textures; the same effects survive a stopped and restarted thread |
| `d3d12-failure-shutdown`, `d3d12-warp-failure-shutdown` | When Direct3D 12 fails a submission or a wait on the render thread, the main thread can still shut the device down |
| `d3d12-swapchain-minimized`, `d3d12-warp-swapchain-minimized` | A window that is minimized after a resize, during a new present mode or from the start keeps a swapchain of its restored size |
| `<driver>-radar-gl-parity` | 95 actual GL/GPU full-image comparisons: all eleven primitives, player direction/offscreen transitions, clipping/fade, mask/ring alpha comparisons, gamma, generated premultiplied AA edges/color ties and both tone modes |
| `<driver>-blur-oracle` | Actual 33-tap radar and five-tap Smoked filters versus independent double-precision separable convolution with RGBA8 intermediate quantization, plus the Smoked composite ceiling on a saturated scene |
| `<driver>-glass-composite` | Smoked glass composite: anti-aliased corner arcs with crisp straight edges, the flat material for a null material, the flat ceiling clipping a two-tone scene while liquid exposure keeps its contrast under the ceiling, a bright warm scene keeping its hue where the flat ceiling turns it gray, a rim lit from the upper left, and red bent further than blue at the rim |
| `<driver>-legacy-gl-parity` | 305 actual GL/GPU cases: fog, alpha comparisons, blend factors, flat provoking colors, overlapping viewports, incomplete images, texture formats/environments/wrap and all six min filters over twelve scales |
| `<driver>-night-vision-uniform-green`, `-uniform-white`, `-monochrome`, `-adaptation`, `-fade`, `-fade-hold`, `-fade-release`, `-glare-green`, `-glare-white`, `-halo`, `-grain` | Phosphor night vision (`RadarRendererGpu::DrawNightVision`) against the `night_vision_policy.h` oracle: ramp, vignette, equal-luminance colors, partial adaptation, bright fades, the adaptation hold under them, its release when the hold flag is off, and their glare at frozen full gain, halo falloff and per-pixel grain |
| `<driver>-night-vision-sub-rectangle`, `-resize` | Pixels outside the rectangle unchanged and the rectangle's own vignette at full size, 64×48, full size again and after re-creating the effect owner, with frames that never request a reset |
| `<driver>-night-vision-samples` | Center and halo pixels of a 4-sample scene match a 1-sample scene |
| `<driver>-night-vision-fast-adaptation` | 1201 frames at 1000 fps follow a float simulation of the adaptation; a half-float pair stalls and fails |
| `<driver>-night-vision-gl-parity` | Full 128×96 images from `NightVisionGl` and the GPU effect: reset, adaptation step with exposure, grain, grain in a sub-rectangle, a bright fade there, a weaker fade that takes the adaptation hold, and the same frame in white |

The legacy parity limit is one byte per RGBA8 component. Radar parity and blur allow
two bytes for interpolation, shader arithmetic and attachment-rounding differences.
Night vision oracle cases allow two bytes, three where the analytic vignette applies.
Night vision GL parity allows four bytes per RGBA8 component because the two chains round
their RGBA8 intermediates separately; Metal on the qualified machine measures at most one.
These limits apply to deterministic fixtures, not to unsynchronized screenshots of
animated gameplay. The blur oracle excludes only the outer two-pixel analytic mask;
it compares the full interior horizontal and vertical transitions. Assertions remain
enabled in Release.

### Parity on another GPU than the oracle's

`legacy-gl-parity` and `night-vision-gl-parity` print one of two modes. Metal, and any device that
`GL_RENDERER` also names, is compared with OpenGL as it is (strict). Software drivers and a second graphics
card are compared in search mode: the oracle is redrawn over a narrow range of the one quantity that a driver may
vary, one of those images must agree, and the output names the chosen offset. A strict failure prints the closest
offset too, which tells a rounding difference from a defect.

| Fixture | Search | Limits in search mode |
| --- | --- | --- |
| `legacy-gl-parity` | Mipmap filters only: LOD bias 0, ±1/128, ±1/64 | One byte; two in the linearly filtered viewport cases |
| `night-vision-gl-parity` | Exposure shift within ±0.045 EV in steps of 0.005, per frame | Three bytes |

Drivers other than Metal may also exceed the limit in one pixel of 512 in frames with grain. The hash turns the last
bit of a sum into different noise, and shading languages do not fix how its `dot` is evaluated. The count is printed.

### Known differences on software drivers

- Scale 1.42 has a level of detail of 0.506, so mip 1 is the ideal choice. SwiftShader makes it. Apple's GPU, which
  draws both the OpenGL oracle and Metal, still selects mip 0 there and switches at about 1.421. Without the search
  the nearest-mip cases differ by up to 109. SwiftShader's mip fraction in the linear-mip cases is also up to 0.02 low.
- Night vision averages the scene over six RGBA8 passes, which produces many exact halves. Apple rounds them up and
  SwiftShader often rounds them down, which shifts the measured brightness by one byte and the gain by up to 0.041 EV.
  Without the search the reset, step and grain frames differ by five, six and seven.
- WARP gave the same reset and step numbers, and a difference of two in the viewport cases that fits 8-bit filter
  weights. Both were measured against Parallels' OpenGL and its intermediate passes were not captured, so the
  causes are inferred there.
- WARP cuts the weights of linear filtering to 8 bits. Light that is read four times is then up to 1.3 levels away from
  exact weights where neighboring texels differ by the whole range, so the smooth light cases accept both.
- Parallels' OpenGL appears to treat `GL_CLAMP`, flat provoking vertices and the grain hash differently from every
  other driver here. Both cases report themselves as skipped when `GL_RENDERER` names Parallels.
  `radar-gl-parity` agrees with that driver and still runs, and the night vision cases with a computed oracle do
  not need OpenGL.
- Parallels' Direct3D 12 driver has three faults of its own, which a program without SDL reproduces. It
  reads the first sampler of the heap wherever the sampler table starts, so linear filtering can turn into
  nearest. It removes the device when a multisampled texture asks for the standard sample pattern, which
  SDL always does, and when a texture readback starts away from the top left corner. Judge Direct3D 12
  pixels there by the `d3d12-warp-*` cases.

The runtime recorder allows up to 1 GiB of retained CPU texture images on systems with
8 GiB of installed RAM or less, and 2 GiB on systems with more than 8 GiB. If installed
RAM cannot be determined, the limit is 1 GiB. Storage is allocated on demand.
Custom server model precaches can exceed 650 MiB before world rendering begins.
This limit is separate from the 256 MiB evictable GPU texture cache; per-upload bounds
and the recorder's accounting for queued image versions remain unchanged.

## Mip boundary behavior

The custom legacy border path uses the device's unclamped LOD for min/mag selection
and clamped LOD for mip selection. Using analytic `log2` and rounding disagreed with
both Apple GL and Metal's ordinary sampler around the nearest-mip transition at scale
1.42 on the qualified machine. The maintained sweep includes 1.40, 1.42–1.46 and 1.50,
plus magnification and stronger minification. Unclamped-only and clamped-only substitutions
were both rejected by actual comparisons; clamped zero LOD alone wrongly selects the
magnification filter for non-mipmapped minification.

The retained min/mag split at zero matches the measured supported Apple driver across
these cases; changing it to 0.5 from the GL specification's special filter rule would
change those pixels. This is measured driver equivalence, not a claim that all GL drivers
share that approximation. Explicit multi-tap anisotropic border reconstruction retains
its reduced-footprint calculation. A separate numeric fixture verifies four-tap integration;
this is not an exhaustive hardware-anisotropy equivalence sweep.
Apple's [LOD-query documentation](https://developer.apple.com/documentation/metal/predicting-which-mips-the-gpu-samples-with-level-of-detail-queries)
requires Apple7/Mac2 capability; M1 and later supported Apple Silicon meet that floor.

## Qualification scope

The November 2026 acceptance machine used Apple M5 Max. Production Release/Debug Metal
clients, an OpenGL-only build and the suites above were exercised. Actual copied-app
validation covers Counter-Strike and Half-Life rendering, startup video, screenshots,
radar/UI combinations and representative lifecycle paths. Runtime captures use `-nosound`
because an existing host CoreAudio semaphore stall was observed under the debugger;
audio/debugger compatibility is not established by renderer acceptance.

Windows x86/x64 keep-going runtime builds compiled affected engine/launcher owners and
removed the newly introduced diagnostics. Other affected client owners retained only
their baseline diagnostics. The Windows x64 runtime builds completely with Direct3D 12 and Vulkan.
No dependency pins or public game/network/save/demo formats change.

Controlled runtime timing is a bounded same-machine comparison. `CSE_FRAME_TIME_LOG`
records frame intervals and the phases of the main thread; `graphics_ms` is the time that thread
spends in the engine's graphics phase. It includes waits for the render thread, but not GPU execution time
([details](../../../docs/metal-benchmark.md#with-and-without-the-render-thread)).
The measurements below predate the render thread. This comparison does not establish a general FPS improvement.
Private captures, logs and machine-specific provider/asset paths remain under ignored `build/`.


The bounded acceptance replay used the same locally recorded stationary world/viewmodel
and Smoked scoreboard at an effective 1280×1024, `fps_max 100`, `gl_vsync 0`, default
MSAA and `-nosound` on macOS 27.0.1. Runs were ordered default Metal, OpenGL, OpenGL,
explicit Metal. Each selected window covers active seconds 6–11 after an early capture;
all selected frames were focused. The recorded live scene had health/radar, but replay
on both backends showed an incomplete HUD and spectator scoreboard. These measurements
therefore cover world/Smoked rendering, not live radar or full gameplay performance.

| Run | Frames | Frame interval p50 / p95 (ms) | Graphics CPU p50 / p95 (ms) |
| --- | ---: | ---: | ---: |
| metal-a | 502 | 9.953 / 9.956 | 0.711 / 0.906 |
| gl-a | 500 | 9.954 / 9.957 | 0.810 / 2.727 |
| gl-b | 502 | 9.953 / 9.956 | 0.776 / 3.174 |
| metal-b | 501 | 9.954 / 9.957 | 0.741 / 0.859 |

Frame intervals remained near the configured cap; the CPU-phase differences do not
establish higher achievable FPS or GPU execution speed. Whole-process peak RSS was
474 MiB for both Metal replays and 523–524 MiB for OpenGL. A separate live Metal map
cycle peaked at 647 MiB and exited normally. RSS was sampled every 0.5 seconds and
excludes separate helper processes; it is not GPU residency or a long-duration leak test.

## Uncapped performance regression check

The November 17, 2026 follow-up used a recorded multiplayer demo on the same M5 Max
at 2560×1440, default MSAA, VSync disabled and `-nosound`. Timedemo bypassed the FPS
cap. Each row measures connected frames 500–2499 of the same 3,000-frame replay;
all 2,000 selected frames were focused. These frame intervals include CPU and GPU
waiting; they are not isolated GPU timings.

| Warm replay | Frame interval p50 / p95 (ms) |
| --- | ---: |
| Original Metal Release | 3.674 / 5.340 |
| Updated Metal Release A | 3.085 / 5.578 |
| Updated Metal Release B | 3.154 / 5.256 |
| OpenGL | 1.503 / 3.438 |

The update selects GPU validation explicitly from the CMake configuration, copies
filled smooth triangle lists directly, coalesces adjacent draws with identical GPU
state, and preserves uploaded image identities across redundant sampler updates.
Median Metal frame time fell by 14–16% in these warm repeats. Tail latency did not
consistently improve, and OpenGL remained faster. This bounded replay does not
establish performance parity or predict the improvement on an M1 or another server.

## Native mesh and quad submissions

The subsequent native path keeps immutable world/brush polygons in bounded GPU arena
pages and submits their material/transform snapshots directly. Studio submissions retain
unique vertices and uint32 indices; flat/wire modes retain their equivalent lowering.
Built-in textured UI and glyph quads bypass individual vertex commands. Specialized
water/sky/effects and external legacy callers retain their compatible rendering paths.

Per-draw entity color and scrolling precede the existing texture matrices. Lightmap
updates, detail textures, transparency order and polygon boundary wireframe are retained.
CPU source geometry and resident GPU mesh pages each have a 128 MiB cache bound. A full
cache uses the same streamed geometry/shaders, without dropping surfaces or changing
quality. Map/model clears and lightmap rebuilds retire ownership; queued frames and
submitted SDL_GPU commands retain the resources they still need.

The final same-machine 2560×1440 replay compared against local checkpoint `cd2ed9cd`,
which already includes the earlier Release-device/submission fixes. Default 4x MSAA,
filtering, effects and VSync-off settings were identical. After a warm-up, runs alternated
checkpoint/native/checkpoint/native. Each row contains connected completed frames
500–2499, all 2,000 focused, with `-nosound` and the same local demo/assets.

| Replay | Frame interval p50 / p95 / mean (ms) |
| --- | ---: |
| Checkpoint A | 3.124 / 5.312 / 3.447 |
| Native A | 2.504 / 6.304 / 3.138 |
| Checkpoint B | 3.166 / 5.386 / 3.479 |
| Native B | 2.488 / 6.404 / 3.125 |

Median FPS increased by 25–27%; mean replay throughput increased by 10–11%. Tail frame
times regressed, so this is a throughput improvement, not an across-the-board frame-pacing
improvement or OpenGL parity claim. No graphics setting, feature or pixel tolerance was
reduced. These measurements are from M5 Max; M1 performance has not been measured.

The final native fixtures passed 18/18 in Release and Debug ASan/UBSan, including real
GPU page rollover, budget fallback and queued page retirement. Shared recorder suites
passed 22/22 with and without ASan/UBSan, and dispatch passed 48/48. The macOS ARM64
launcher/runtime built; changed OpenGL-only owners passed a separate syntax check.
Independent source review found no actionable defects. Actual local Counter-Strike and
Half-Life runs cover screenshots and map changes, with Original/Smoked UI and classic/
advanced radar exercised in Counter-Strike. This is bounded coverage, not an exhaustive
feature or M1/Windows execution qualification. Per-run logs, runtime cohorts, CSVs and
captures are retained under ignored `build/native-metal-20261117/`.
