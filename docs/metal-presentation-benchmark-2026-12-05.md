# Metal presentation and upload benchmark, 5 December 2026

The [fixed-demo protocol](metal-benchmark.md) was run on an Apple M5 Max with
macOS 27.2.1 and a 2560×1440, 144 Hz main display, with VSync off and
`-nosound -metal`. Each command file set `fps_override 1`, `fps_max 9999`,
`gl_vsync 0`, `gl_ansio 16`, `gl_texturemode GL_LINEAR_MIPMAP_LINEAR`,
`gl_use_shaders 1`, `cl_shadows 1` and `r_detailtextures 0` before `gg`.
Every build was a signed app copy with the same assets, overlaid with the
complete Release runtime from its revision. The baseline was `6bbda638`.
No build or other game ran during a replay. Every run exited with status zero
and left no game or CEF process.

Changes were measured one at a time with the 7,102-frame `CSGO_MULTIHEAD1.dem`
(SHA-256 `88a43ef6e2d2c6d6a8c9164c37bd6765d818c71ea2c93f5b14fb4748d3bbe647`)
in a 1280×720 borderless window. The final build was then compared with the
baseline on the 60,019-frame `codex_longest_20261117.dem` in a 2560×1440
borderless window. Runs alternated between builds. The analyzer excluded the
first 500 connected frames.

## Final result

| 60,019-frame replay, 2560×1440 borderless | Average FPS | 1% low FPS | p95 interval | p99 interval |
| --- | ---: | ---: | ---: | ---: |
| Baseline run 1 | 405.13 | 74.66 | 4.523 ms | 9.236 ms |
| Final run 1 | 418.30 | 77.33 | 4.326 ms | 7.670 ms |
| Baseline run 2 | 417.60 | 78.47 | 4.309 ms | 7.463 ms |
| Final run 2 | 419.79 | 78.80 | 4.276 ms | 7.418 ms |
| Baseline run 3 | 412.15 | 75.31 | 4.396 ms | 8.945 ms |
| Final run 3 | 419.96 | 77.34 | 4.288 ms | 7.887 ms |
| Baseline mean | 411.63 | 76.15 | 4.409 ms | 8.548 ms |
| Final mean | 419.35 | 77.82 | 4.297 ms | 7.658 ms |

The final build was faster in all three pairs, and its runs varied less than
the baseline runs. The mean FPS gain was 1.9% and the mean p99 interval fell
by 10%. The second pair differed by only 0.5%, so this replay supports a small
improvement, not a large one.

## Per-change measurements

Short-demo runs at 1280×720 borderless, unless noted:

| Change | Before | After |
| --- | --- | --- |
| Submit the scene before waiting for a drawable | 418.94, 421.00 FPS | 436.57, 439.51 FPS |
| Same, titled 1280×720 window | 216.50 FPS, p95 6.624 ms | 224.85 FPS, p95 6.401 ms |
| Patch textures in place, BGRA rows, texture LRU | 427.66, 428.83, 435.78 FPS | 434.38, 433.46 FPS |
| Cache allocation recovery, pipeline/sampler LRU | 437.98, 441.65 FPS | 438.81, 437.97 FPS |
| Copy single-sample presentation, `-nomsaa` | 451.38, 445.75 FPS | 455.47, 452.56 FPS |
| Same, `-nomsaa` 2560×1440 | 430.60, 427.86 FPS | 431.44, 431.47 FPS |

Submitting the scene before acquiring the drawable gave the largest measured
gain, about 4%: the GPU renders the frame while the CPU waits in
`CAMetalLayer nextDrawable`. One extra baseline run measured 289.13 FPS with a
9.135 ms p95. It immediately followed a failed launch of a mis-staged
candidate, did not recur, and is excluded from the table.

The texture changes are neutral on this demo, which uploaded only about 7–12 KB
of texture data per frame after warmup. They target lightmap, browser and video
updates. A 1280×720 BGRA subimage update in the texture store fell from 0.96 ms
to 0.16 ms on the CPU. On Metal, a subimage version now uploads only its changed
texels and keeps the existing GPU texture. The allocation-recovery and cache
eviction changes affect failure and cache-full paths only and are neutral here.

For `-nomsaa`, a texture copy now replaces the full-screen blit pass that
copied the scene into the retained presentation. The retained copy itself is
still required, because the next scene loads and then overwrites the scene
color. The gain is within about 1%.

## Diagnostic counters

Separate 60,019-frame replays with `CSE_METAL_FRAME_STATS` enabled are
diagnostic only. Their FPS is excluded above. Per-frame means after warmup:

| Metal work per frame | Baseline | Final |
| --- | ---: | ---: |
| Command buffer submissions | 1 | 2 |
| Render passes | 12.98 | 12.80 |
| Upload bytes | 1,137,000 | 1,137,000 |
| Texture upload bytes | 6,795 | 6,773 |
| CPU preparation | 0.335 ms | 0.340 ms |
| Drawable wait, mean | 0.660 ms | 0.656 ms |
| Drawable wait, p95 | 2.758 ms | 2.816 ms |

The mean drawable wait is unchanged. The gain comes from GPU work that now
overlaps the wait, not from a shorter wait.

## Not changed

- Pipeline prewarming. The first 500 frames showed only two frames with more
  than 2 ms of CPU preparation, both caused by first texture uploads. No
  pipeline-creation spike was found.
- Dropping the MSAA color store at frame end. Frames load the previous color
  because `gl_clear` is 0 in multiplayer.
- Depth `DONT_CARE`. No frame was proven to start with a full depth clear.
- Removing the single-sample retained copy. A ping-pong target would still need
  the previous color, so it would not save a pass.

The Metal renderer Release and ASan/UBSan suites each passed 22/22,
`render_state` passed 30/30, `render_dispatch` passed 51/51, and the dispatch
call audit reported no errors. Raw traces, metadata, and analyzer output are in
the local, ignored `build/bench/runs/` directory of the benchmark worktree.
