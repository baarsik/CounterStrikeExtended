# macOS Metal fixed-demo benchmark

See the [compact-vertex measurements](metal-benchmark-2026-11-21.md) and
[stream-cache measurements](metal-stream-cache-benchmark-2026-11-21.md) from
21 November 2026. The
[window-presentation measurements](metal-window-presentation-benchmark-2026-11-21.md)
compare titled and borderless Metal replays at the same resolution.
The [presentation and upload measurements](metal-presentation-benchmark-2026-12-05.md)
from 5 December 2026 compare scene submission before drawable acquisition and
texture patching against the previous renderer. The
[drawable prefetch measurements](metal-drawable-prefetch-benchmark-2026-12-12.md)
from 12 December 2026 compare nonblocking drawable acquisition without VSync.
The [frame-time profile](macos-cpu-profile-2026-12-13.md) from 13 December 2026
shows where the CPU-bound main thread spends a frame.

Use an identical Counter-Strike demo and game assets in two **isolated, signed**
macOS app copies. Overlay each app with the complete Release runtime from its
respective source revision. Record the source revision, runtime hashes, demo
SHA-256, macOS version, display resolution and refresh rate with the results.
Keep the same visible window mode and display for every run.

Put the demo in each copy's `Contents/Resources/runtime/cstrike` directory and
use a matching `config.cfg`. A benchmark command file in that directory should
set the measured graphics settings and finish with `gg <demo-name-without-.dem>`.
For example, the 60,019-frame `codex_longest_20261117.dem` fixture has SHA-256
`b50b9ed620032eb1a08014bbae0929f258d939bfd48d23fc34f85b8853f3298a`.
Its command file uses `fps_override 1`, `fps_max 9999`, `gl_vsync 0`,
`gl_ansio 16`, `gl_texturemode GL_LINEAR_MIPMAP_LINEAR`, `gl_use_shaders 1`,
`cl_shadows 1`, and `r_detailtextures 0` before `gg`.

For a borderless 2560×1440 run, launch each isolated app with the same arguments:

```sh
CSE_FRAME_TIME_LOG=/absolute/path/to/run/frames.csv \
  /absolute/path/to/Counter-Strike.app/Contents/MacOS/CSEGameEntry \
  -windowed -noborder -forceres -w 2560 -h 1440 -novid -nosound -metal \
  -port 27049 +exec cse_benchmark.cfg \
  > /absolute/path/to/run/game.log 2>&1
```

The shipped `config.cfg` runs after the command line's `+exec` and can reset
`fps_max` and other settings. Write the measured settings to the end of the
`config.cfg` the run uses, or exec them after it, and print them in the console
before the run ends to confirm them. Keep the game window visible on the main
display. macOS throttles a window hidden behind another Space, such as a
full-screen app, to about 120 Hz.

Run one warmup per build, then alternate baseline and candidate runs. Keep the
game focused and avoid building or running other GPU workloads during the series.
Record the process exit code. A completed `gg` replay issues the engine's `quit`
command; verify that the game, browser host and its helpers have exited. The
frame log is written during normal shutdown. Use separate result directories
for every run. `CSE_GPU_FRAME_STATS` enables extra per-frame Metal counters
for diagnosis, but leave it unset for comparative FPS runs.

Compare a matched pair with:

```sh
python3 tools/analyze_metal_benchmark.py \
  /absolute/path/to/baseline-run /absolute/path/to/candidate-run \
  --demo codex_longest_20261117.dem --frames 60019 \
  --output /absolute/path/to/comparison.json
```

The analyzer requires a complete replay and at least 99% connected frame
coverage. It excludes the first 500 connected samples, rejects focus or menu
changes in the measured window, and reports average FPS, 1% low FPS, and
median/p95/p99 frame intervals. Report individual runs as well as paired
changes; a single favorable run is not enough to establish an improvement.

The opt-in `CSE_FRAME_TIME_LOG` recorder retains up to 120,000 frame samples
in game memory and writes them at shutdown. Its process RSS includes this
growing diagnostic buffer, and a longer run can outlive the recorded samples.
Use a shorter fixed replay for FPS comparisons; omit the recorder when
checking sustained game-process memory.

## With and without the render thread

The Metal renderer does its GPU work on a [render thread](building.md#graphics-renderers).
To measure what the thread changes, use one build for both sides, with the same settings.
Set `gl_vsync 0` and `gl_lowlatency 0`: with either of them on, the main thread waits for
each frame it has recorded, so it cannot work on the next one meanwhile. Add
`-norenderthread` to the baseline runs, alternate the runs as above and compare them with
the same analyzer. The startup line in `game.log` confirms the mode of each run:

```sh
grep '^Renderer:' /absolute/path/to/run/game.log
```

Judge the result by `interval_ms`, which the analyzer reports. It is the time from the
start of one main-thread frame to the start of the next. The game is never more than one
frame ahead, so a slow render thread lengthens it too.

`graphics_ms` is the time the main thread spends in the graphics phase, and its meaning
depends on the mode:

- With `-norenderthread` it contains recording, encoding, submission and presentation,
  including any wait for a drawable.
- With the render thread it contains recording and the waits for the render thread, such
  as the wait for the previous frame. Work that the render thread does meanwhile is not in
  it. A lower `graphics_ms` alone is therefore not a gain in FPS.

`metal_drawable_wait_ms` is the time spent acquiring a drawable. It is recorded only while
`CSE_GPU_FRAME_STATS` is set and is zero otherwise. With VSync off, presentation takes a
drawable only when one is ready, so the value stays small. With the render thread:

- The wait happens on that thread. Do not subtract it from `graphics_ms`, which contains
  it only as far as the main thread waited meanwhile.
- The main thread adds the wait to its current row when it learns that a frame was
  presented. Without VSync and `gl_lowlatency` that is often the frame before, so the
  value can be one row late, and one row can hold the waits of two frames.

The CPU timings in the `CSE_GPU_FRAME_STATS` file also come from the render thread and
overlap the main thread's phases. Do not add them to the columns of the frame log.

## Frames shown without VSync

With VSync off, the game draws every frame but shows no more than the display's refresh rate; see
[Graphics renderers](building.md#graphics-renderers). A frame that is not shown needs no drawable and
no final copy to it. Builds without this limit do that work for every frame that finds a drawable
ready, so their frame times are not directly comparable. Compare builds on the same display and
refresh rate.

## Capped real-time runs

`gg`, `timedemo` and `host_framerate` bypass `fps_max`, so a measurement of
the frame cap needs real-time `playdemo`. Put `cl_gg 1` after `playdemo` to
quit through the game gauge when the demo ends. To stop sooner, end the
command file with a chain of `wait` commands followed by `quit`, for
example 4,000 waits for 40 seconds at `fps_max 100`. Use the same length for
every build. The [frame limiter measurements](frame-limiter-benchmark-2026-12-06.md)
used this method.
