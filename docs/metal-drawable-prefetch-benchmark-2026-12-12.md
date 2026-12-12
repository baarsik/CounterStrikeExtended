# Metal drawable prefetch benchmark, 12 December 2026

The [fixed-demo protocol](metal-benchmark.md) was run on an Apple M5 Max with
macOS 27.2.1 and a 2560×1440, 144 Hz main display, with VSync off and
`-nosound`. Each command file set `fps_override 1`, `fps_max 9999`,
`gl_vsync 0`, `gl_ansio 16`, `gl_texturemode GL_LINEAR_MIPMAP_LINEAR`,
`gl_use_shaders 1`, `cl_shadows 1` and `r_detailtextures 0` before `gg`.
Both builds were signed app copies with the same assets, overlaid with the
complete Release runtime from their revision. The baseline was `164c4a84`,
which already splits streaming uploads across submissions. No build or other
game ran during a replay. Every run exited with status zero and left no game
or CEF process.

All runs replayed the 30,654-frame `CSGO_MULTIHEAD1.dem`
(SHA-256 `de06df7a6eef84647694be3c34ee282ee379a15944b5a2105982218f02390b18`).
Runs alternated between builds, and the analyzer excluded the first 500
connected frames. One candidate run was disturbed by window focus changes;
the analyzer rejected it, and it was repeated at the end.

## Results

| Mean of runs | Runs | Average FPS | 1% low FPS | p95 interval | p99 interval |
| --- | ---: | ---: | ---: | ---: | ---: |
| Titled 1280×720, baseline | 3 | 305.99 | 84.06 | 6.462 ms | 9.559 ms |
| Titled 1280×720, prefetch | 3 | 470.82 | 131.59 | 3.075 ms | 4.763 ms |
| Borderless 1280×720, baseline | 4 | 434.82 | 109.02 | 4.271 ms | 6.617 ms |
| Borderless 1280×720, prefetch | 4 | 500.96 | 124.93 | 3.188 ms | 4.377 ms |
| Borderless 2560×1440, baseline | 2 | 415.52 | 108.15 | 4.252 ms | 6.704 ms |
| Borderless 2560×1440, prefetch | 2 | 453.13 | 131.28 | 3.665 ms | 4.924 ms |
| OpenGL, titled 1280×720 | 1 | 298.93 | 111.56 | 4.803 ms | 6.650 ms |
| OpenGL, borderless 1280×720 | 1 | 293.17 | 110.81 | 5.252 ms | 6.949 ms |
| OpenGL, borderless 2560×1440 | 1 | 288.60 | 109.17 | 5.550 ms | 6.949 ms |

The titled window gained the most: 54% more frames per second, a 57% higher
1% low and half the p95 and p99 intervals. Its three runs differed by less
than 0.3%. Titled windows previously used a two-drawable pool to limit waits
in `nextDrawable`; prefetching keeps the default pool and no longer waits on
the render thread at all.

Every borderless prefetch run had shorter p95 and p99 intervals than every
baseline run. Average FPS was bimodal at 1280×720: two runs measured 456 and
457 FPS and two measured 535 and 555 FPS, against 424–444 FPS for the
baseline. The 555 FPS run also had the lowest 1% low, 92.88 FPS, which is the
only measurement below the baseline range of 99.02–114.35 FPS. At 2560×1440
both pairs agreed within 1%, with 9% more frames per second and a 21% higher
1% low.

Metal now leads OpenGL in every mode on this demo. OpenGL's 1% low,
about 111 FPS, was higher than the titled and borderless Metal baselines and
is lower than every prefetch mean.

## Behaviour

Only immediate-mode presentation changed. With VSync off, a helper thread
waits in `CAMetalLayer nextDrawable` and keeps one drawable ready. The render
thread takes it through a drawable source in the SDL provider patch, or skips
presenting that frame when none is ready, so it never waits for the compositor
or for a presentation still in flight. The scene is still submitted and the
retained presentation still updated for every frame. With VSync on,
presentation waits for the next drawable as before.

Raw traces and analyzer output are in the local, ignored
`build/metal-prefetch-bench/runs/` directory.
