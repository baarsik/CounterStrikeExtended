# macOS frame-time profile, 13 December 2026

This profile looks for what limits the uncapped frame rate on macOS after
nonblocking drawable acquisition. It uses the [fixed-demo protocol](metal-benchmark.md)
on an Apple M5 Max with macOS 27.2.1 and a 2560×1440, 144 Hz main display,
replaying the 30,654-frame `CSGO_MULTIHEAD1.dem`
(SHA-256 `de06df7a6eef84647694be3c34ee282ee379a15944b5a2105982218f02390b18`)
with `-nosound`, `fps_override 1`, `fps_max 9999` and `gl_vsync 0`.

## What limits the frame rate

The game is limited by one CPU thread. Over 15 seconds of the replay, `sample`
found the main thread running in every sample; it waited for input or
window events less than 5% of the time.

The GPU was idle about half the time. Temporary GPU start and end timestamps
on every Metal command buffer, merged per second, put the GPU busy for a
median of 48% of each second, and 53% at the 90th percentile, at about
590 FPS in a titled 1280×720 window. A 2560×1440 window, with four times the
pixels, ran only 9–12% slower than 1280×720 in the
[drawable prefetch measurements](metal-drawable-prefetch-benchmark-2026-12-12.md).

Each frame streamed about 1.3 MB of vertex and index data through Metal
buffers, far below what limits memory bandwidth on this machine.

## Where the main thread goes

Inclusive share of main-thread samples, titled 1280×720 Metal, before and
after this change. Rows overlap, because the scene recorded by the engine is
encoded to Metal at whichever flush comes first.

| Work | Before | After |
| --- | ---: | ---: |
| HUD drawing (`HUD_Redraw`) | 40.7% | 37.2% |
| Radar HUD text (`HudTextBuffer::Flush`) | 15.5% | 12.5% |
| Glyph width lookups (`CLinuxFont::GetCharABCWidths`) | 5.4% | 0.4% |
| Native mouse hit tests (`windowNumberAtPoint`) | 3.0% | 0.9% |
| Additive HUD characters (`drawPrintCharAdd`) | 5.7% | 5.8% |
| 3D scene by the engine (`R_RenderView`) | 27.5% | 34.2% |
| Metal preparation and encoding (`MetalSession::Render`) | 31.1% | 33.1% |
| Waiting for input or events (`CGame::SleepUntilInput`) | 4.2% | 1.9% |

The time saved in HUD text and hit tests went to rendering more frames, so the
scene and Metal rows grew.

`CSE_METAL_FRAME_STATS` per-frame means after warmup: 1,518 recorded draw
packets became 725 GPU draws in 17 render passes and two submissions.
Preparation took 0.42 ms and encoding 0.29 ms of CPU time per frame.

## Changed

- **Glyph widths:** HUD text measures every character it draws. On macOS and
  Linux each measurement searched a red-black tree whose comparator is called
  through a function pointer. Each font now memoizes the tree's results for
  U+0000–U+04FF in a direct table, so Latin and Cyrillic HUD text no longer
  searches the tree.
- **Glyph presence:** font amalgams ask each font whether it has a glyph for
  every character drawn, and each answer searched the FreeType character map,
  about 2% of the main thread. The same per-font table keeps that answer for
  U+0000–U+04FF and is cleared when the font's face is recreated.
- **Mouse hit tests:** native mouse ownership asked WindowServer which window
  is under the cursor at most every 10 ms. Timed directly, each request held
  the main thread for 0.66 ms on average, and for more than 1 ms about one
  time in five. It now asks at most every 50 ms. Activation changes
  still bypass the interval.

## Results

Runs alternated between builds, every run exited cleanly, and the analyzer
excluded the first 500 frames. The baseline is the nonblocking drawable build
that became `ec4f7ccb`, except where noted.

| Mean of 3 runs | Average FPS | 1% low FPS | p95 interval | p99 interval |
| --- | ---: | ---: | ---: | ---: |
| Titled 1280×720, baseline | 546.03 | 141.07 | 2.708 ms | 4.824 ms |
| Titled 1280×720, change | 593.05 | 164.09 | 2.348 ms | 3.668 ms |
| Borderless 1280×720, baseline | 505.98 | 137.48 | 3.404 ms | 4.781 ms |
| Borderless 1280×720, change | 548.01 | 153.01 | 2.587 ms | 4.298 ms |
| OpenGL borderless 1280×720, `164c4a84` | 325.12 | 114.18 | 4.698 ms | 6.576 ms |
| OpenGL borderless 1280×720, change on `164c4a84` | 338.77 | 125.62 | 4.612 ms | 5.997 ms |

| Every run | Average FPS | 1% low FPS | p95 interval | p99 interval |
| --- | ---: | ---: | ---: | ---: |
| Titled baseline 1 | 544.87 | 140.30 | 2.710 ms | 4.737 ms |
| Titled change 1 | 597.95 | 168.51 | 2.320 ms | 3.430 ms |
| Titled baseline 2 | 548.35 | 142.98 | 2.680 ms | 4.745 ms |
| Titled change 2 | 586.23 | 162.27 | 2.396 ms | 3.960 ms |
| Titled baseline 3 | 544.87 | 139.93 | 2.735 ms | 4.991 ms |
| Titled change 3 | 594.96 | 161.49 | 2.327 ms | 3.615 ms |
| Borderless baseline 1 | 530.89 | 142.91 | 3.277 ms | 4.684 ms |
| Borderless change 1 | 597.13 | 159.70 | 2.342 ms | 4.147 ms |
| Borderless baseline 2 | 531.53 | 141.75 | 3.247 ms | 4.626 ms |
| Borderless change 2 | 535.61 | 152.16 | 2.680 ms | 4.336 ms |
| Borderless baseline 3 | 455.52 | 127.78 | 3.687 ms | 5.033 ms |
| Borderless change 3 | 511.30 | 147.17 | 2.739 ms | 4.412 ms |

Every changed run had a higher 1% low and shorter p95 and p99 intervals than
the baseline run before it. OpenGL shares the HUD and mouse code and gains
too, by less.

On `164c4a84`, before nonblocking drawables, the same change was measured too.
In a borderless Metal window it raised average FPS from 421.23 to 444.11. In a
titled Metal window, where presentation still waited for one of two drawables,
the 1% low rose from 81.55 to 106.87 FPS but average FPS fell from 302.29 to
285.92; that drawable-pool path no longer exists.

The glyph presence cache was measured afterwards against a build with the other
two changes, in a titled 1280×720 Metal window. It raised average FPS from
512.10 to 521.86 and the 1% low from 151.54 to 159.45, in all three pairs.

## Candidates not changed

- **Additive HUD characters:** each additive character records seven GL state
  commands around its quad. The quads already merge into one draw, so only the
  command overhead remains, about 4% of the main thread. A direct recorder
  path would also have to keep the dispatch layer's GL query state, so it was
  left for a separate change.
- **Encoding on another thread:** Metal preparation and encoding take about a
  third of the main thread. Moving them to a render thread that overlaps the
  next frame is the largest remaining gain, but effects, readbacks and
  presentation all use the session from the main thread today. With render
  preparation and encoding at about 32% of the main thread, overlapping them
  completely would raise FPS by at most about 1.47 times.
- **Per-packet preparation:** timing `PrepareMetalDrawInto` by packet shape
  over a whole replay put 45% of its time in about 12 studio-model packets per
  frame, averaging 1,646 vertices and 6,300 indices, where it checks every
  vertex for nonfinite values and colors outside 0–1. Another 23% went to about
  860 world-surface packets per frame at 58 ns each, and 14% to single HUD
  quads. A branch-free scan of the vertex bits was 1.8 times as fast as the
  current loop at `-O2`, but three times as slow at `-Os`, which the engine
  used at the time; it only pays off with an `-O2` engine.
- **Engine optimization level:** the engine was the only runtime library built
  with `-Os` on macOS. Building it with `-O2` raised average FPS by 12–16% in
  Metal windows and 2% with OpenGL; that change is measured separately.
- **Unchanged GL state:** the engine sends about 15,300 scalar GL commands per
  frame, and 53% of them store values that are already current: 98% of
  texture-environment and 99% of blend-function calls, 83% of colors, 75% of
  alpha functions and 31% of enables. Each command costs about 11 ns through the
  dispatch layer and recorder. A recorder check that skipped unchanged state
  was 1.4% slower with the `-Os` engine over three alternating pairs
  (467.63 → 461.08 FPS): it validates arguments a second time for every command
  that does change state, and the commands it skips were already cheap.
- **Window hit test:** each hit test can block the main thread. At the
  earlier 10 ms interval a replay made 4,672 of them, averaging 0.66 ms;
  1,013 took longer than 1 ms and 88 longer than 4 ms. Never polling, as an
  upper bound, compared with polling every 50 ms, both with the `-O2` engine
  over three alternating pairs:

  | Hit test | Average FPS | 1% low FPS | p99 frame time |
  |---|---:|---:|---:|
  | Every 50 ms | 574.25 | 145.78 | 3.718 ms |
  | Never | 559.08 | 151.56 | 3.041 ms |

  Average FPS moved within run-to-run noise. Querying from another thread could
  remove most of the p99 cost, but AppKit does not document
  `windowNumberAtPoint:belowWindowWithWindowNumber:` as safe off the main
  thread.

## Later findings

These were measured after the changes above and are reviewed separately.

- **Score and player-info messages:** the slowest 1% of frames were mostly
  frames that read these messages, not frames that drew more. One replay had
  77 `ScoreInfo` messages at 2.9 ms each, each rebuilding the team menu,
  scoreboard and spectator list, and 52 `svc_updateuserinfo` messages at 1.2 ms
  each, each rewriting every rich presence key through blocking Steam calls.
  Coalescing the rebuilds and skipping unchanged keys raised the 1% low from
  121.00 to 153.24 FPS in a titled Metal window with the `-Os` engine.
- **Radar backdrop:** about 16% of the main thread appears under the radar's
  blurred backdrop, but almost all of it is the Metal flush of the scene that
  the backdrop has to sample. It is scene encoding, not radar work.
- **View model:** drawing the first-person weapon and hands took 12.5% of the
  main thread, more than the world. Within the studio-model mesh path,
  per-normal lighting took 3.6% and copying each mesh's vertices into its draw
  packet another 3.5%.

The changes above, the `-O2` engine, the vertex bit scan and the message fixes
together, against `ec4f7ccb` (the `-Os` engine), means of three alternating
runs:

| 1280×720 Metal | Average FPS | 1% low FPS | p99 interval |
| --- | ---: | ---: | ---: |
| Titled, `ec4f7ccb` | 467.93 | 123.00 | 5.221 ms |
| Titled, all changes | 599.87 | 203.46 | 3.186 ms |
| Borderless, `ec4f7ccb` | 504.80 | 136.73 | 4.855 ms |
| Borderless, all changes | 694.65 | 212.60 | 3.322 ms |

With the message fixes applied, 38 messages after map loading took longer
than 0.2 ms in one replay, 27 of them chat lines, and only two took longer
than 1 ms: the first chat line, at 3.5 ms, and one player customization.
With every change applied, the slowest 1% of frames were split between frames
that parse a demo packet while drawing a heavier scene, and frames that ran
the window hit test.

Further measurements, each against a build with the `-O2` engine:

- **Font glyph cache:** about a thousand glyph lookups per frame each searched
  a red-black tree. Remembering recent tree entries raised borderless average
  FPS from 510.24 to 517.09 in four pairs.
- **Studio normal lighting:** about ten thousand normals per frame each
  called `R_StudioLighting`. Lighting each mesh's normals in one loop with the
  light values held locally, bit for bit the same, raised borderless average
  FPS from 510.78 to 521.66 in four pairs.
- **Studio vertex copy:** handing each studio mesh's staging vector to its
  draw packet, instead of copying it, made no measurable difference: the new
  vector's allocation and construction cost about what the copy did.
- **Game Mode:** with `LSApplicationCategoryType` and `LSSupportsGameMode`
  in the bundle and the game launched through LaunchServices in fullscreen,
  macOS turned Game Mode on for every run. In three alternating pairs at
  2560×1440, average FPS did not change (612.38 without, 610.34 with), while
  the 1% low fell from 145.43 to 137.98 FPS and p99 rose from 3.894 to
  4.666 ms. Game Mode mainly protects a game from background load, which this
  replay does not have.
- **All open changes:** the four changes above with the glyph cache and the
  normal lighting, against `ec4f7ccb`, borderless 1280×720, three pairs:
  average FPS 456.31 → 621.37, 1% low 128.25 → 196.68 FPS, p99
  5.003 → 3.713 ms. In a titled window: 539.77 → 723.79 FPS, 1% low
  133.72 → 220.15 FPS, p99 5.112 → 2.877 ms. One OpenGL run each, borderless:
  293.25 → 353.83 FPS.
- **What remains:** with every change, Metal preparation and encoding take
  32% of the main thread, scene recording 32% and the HUD 33%. Additive HUD
  characters are now the largest HUD cost at 9.6%: each one records seven state
  commands and a quad through the engine's character API, and batching them
  would need a new engine entry point for the client. The first-person view
  model fell from 12.5% to 9.2%.
- **Speed states:** at least twice during these runs, average FPS shifted by
  about 15% between consecutive runs of the same build, with every phase of the
  frame changing together, without a change in power source,
  thermal state or Low Power Mode. Comparisons in this document are between
  alternating runs, so both builds saw the same states.
