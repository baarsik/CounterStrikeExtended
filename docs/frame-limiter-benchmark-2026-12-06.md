# Frame limiter benchmark, 6 December 2026

With `fps_max` set, the engine loop used to spin until the cap allowed the
next frame. `Host_FilterTime` now records how long a rejected frame still has
to wait. `CEngine::Frame` then sleeps with `SDL_DelayPrecise` for that time
minus a 0.2 ms margin, at most 20 ms per sleep, and the existing loop polls
through the rest. The archived `fps_sleep` cvar selects the behavior: 1, the
default, sleeps and 0 keeps the spin. Timedemo and `gg` replays bypass the
cap, so they are not affected. Dedicated servers keep their own tick limiter
and do not have the cvar.

## Setup

- Apple M5 Max, 64 GB, macOS 27.2.1. Main display 2560×1440 at 144 Hz; a
  second 1440×2560, 144 Hz display was connected.
- Baseline (A): `a236cafe`, `hw.dylib` SHA-256 prefix `bb3ae3884767b8a6`.
  Candidate (B): `a236cafe` plus this change, `hw.dylib` prefix
  `ddd71b79ce5c056e`. Both were Release `runtime-macos-arm64-release` builds.
- Two ad-hoc signed copies of the same app, each overlaid with the complete
  runtime of its revision, had the same `cstrike_downloads` assets and a
  separate `CSE_USER_DATA_DIR`.
- `CSGO_MULTIHEAD1.dem`, SHA-256
  `88a43ef6e2d2c6d6a8c9164c37bd6765d818c71ea2c93f5b14fb4748d3bbe647`.
- Borderless 2560×1440, `-novid -nosound -metal`, launched as described in the
  [fixed-demo protocol](metal-benchmark.md). Every run used `fps_override 1`,
  `gl_vsync 0`, `gl_ansio 16`, `gl_texturemode GL_LINEAR_MIPMAP_LINEAR`,
  `gl_use_shaders 1`, `cl_shadows 1` and `r_detailtextures 0`. The shipped
  `config.cfg` runs after the command line's `+exec`, so these values and
  `fps_max` were also written to the end of each run's `config.cfg`. Each run
  printed `gl_vsync`, `fps_max` and `fps_sleep` before quitting, which
  confirmed the settings.
- Each build had one warmup run, after which A and B runs alternated. Every run
  exited with status zero and left no game or CEF process. The game window was
  on screen and the topmost window on the main display at each 5-second check.
  The engine reported the window focused and the menu closed for every
  measured frame. Spotify (its renderer at about 130% CPU) and Steam kept
  running. A Parallels VM had been closed.
- `/usr/bin/time -l` measured CPU time (user + system), wall time and maximum
  RSS. CPU% is CPU time divided by wall time, from launch to exit. Power was not
  measured: `powermetrics` needs root.

## Capped playback

`gg` and `timedemo` bypass the cap, so capped runs used real-time
`playdemo CSGO_MULTIHEAD1`. To shorten the series, a chain of `wait` commands
quit the game normally after 40 seconds of playback (4,000 frames at 100 FPS,
9,600 at 240 FPS). The frame log was written at shutdown. Statistics
exclude the first 500 connected frames. The target interval is
1/(`fps_max` + 0.5): 9.950 ms at 100 and 4.158 ms at 240. "±0.25 ms" is
the share of frame intervals within 0.25 ms of the target.

### fps_max 100 (3,498 measured frames per run)

| Run | FPS | CPU% | CPU s | Interval stdev | p1 | p50 | p99 | ±0.25 ms | ±1 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A 1 | 99.73 | 104.4 | 45.1 | 2.200 ms | 9.950 | 9.954 | 9.961 | 99.57% | 99.57% |
| B 1 | 99.76 | 37.5 | 16.2 | 2.142 ms | 9.950 | 9.955 | 9.973 | 99.57% | 99.57% |
| A 2 | 99.75 | 104.5 | 45.1 | 2.147 ms | 9.950 | 9.954 | 9.960 | 99.57% | 99.57% |
| B 2 | 99.74 | 38.5 | 16.6 | 2.132 ms | 9.950 | 9.955 | 9.976 | 99.57% | 99.57% |
| A 3 | 99.78 | 104.6 | 45.1 | 2.343 ms | 9.950 | 9.954 | 9.961 | 99.57% | 99.57% |
| B 3 | 99.73 | 39.9 | 17.2 | 2.194 ms | 9.950 | 9.955 | 9.976 | 99.57% | 99.57% |
| **A mean** | 99.75 | 104.5 | 45.1 | 2.230 ms | 9.950 | 9.954 | 9.961 | 99.57% | 99.57% |
| **B mean** | 99.74 | 38.6 | 16.7 | 2.156 ms | 9.950 | 9.955 | 9.975 | 99.57% | 99.57% |
| B, `fps_sleep 0` | 99.66 | 104.4 | 45.1 | 2.318 ms | 9.950 | 9.954 | 9.960 | 99.57% | 99.57% |

### fps_max 240 (9,098 measured frames per run)

| Run | FPS | CPU% | CPU s | Interval stdev | p1 | p50 | p99 | ±0.25 ms | ±1 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| A 1 | 236.50 | 108.3 | 47.4 | 1.542 ms | 4.158 | 4.162 | 4.171 | 99.31% | 99.35% |
| B 1 | 236.59 | 64.8 | 28.4 | 1.503 ms | 4.158 | 4.162 | 4.228 | 99.33% | 99.40% |
| A 2 | 237.10 | 108.0 | 46.8 | 1.400 ms | 4.158 | 4.162 | 4.172 | 99.33% | 99.40% |
| B 2 | 237.32 | 60.6 | 26.3 | 1.337 ms | 4.158 | 4.162 | 4.215 | 99.56% | 99.60% |
| A 3 | 237.40 | 108.2 | 46.9 | 1.411 ms | 4.158 | 4.162 | 4.167 | 99.56% | 99.57% |
| B 3 | 236.99 | 60.6 | 26.3 | 1.465 ms | 4.158 | 4.162 | 4.227 | 99.36% | 99.47% |
| **A mean** | 237.00 | 108.2 | 47.0 | 1.451 ms | 4.158 | 4.162 | 4.170 | 99.40% | 99.44% |
| **B mean** | 236.97 | 62.0 | 27.0 | 1.435 ms | 4.158 | 4.162 | 4.223 | 99.42% | 99.49% |
| B, `fps_sleep 0` | 237.01 | 107.6 | 46.7 | 1.378 ms | 4.158 | 4.162 | 4.173 | 99.26% | 99.32% |

Intervals are in milliseconds. Wall time was 43.1–43.7 s and maximum RSS
1,646–1,668 MiB for every run. RSS includes the frame recorder's buffer.

Sleeping reduced the game's CPU time by 63% at fps_max 100 and by 43% at 240.
The spinning loop kept one core fully busy in both builds, as did B with
`fps_sleep 0`. Achieved FPS, median interval and the share of frames on target
did not change. At fps_max 100, the frames that missed the ±0.25 ms band
(0.43% of frames) were the same demo hitches of up to 144 ms in all builds.
These hitches set the interval stdev. They are not limiter jitter.

The only pacing cost of sleeping is in the tail: p99 rose by about 0.015 ms at
100 and 0.05 ms at 240, and p50 by 1 µs. Wake-up latency occasionally exceeds
the 0.2 ms margin by a few tens of microseconds. That is far below a 0.25 ms
tolerance and does not move the on-target share. No run missed the cap, and
none overshot it beyond these tails.

## Uncapped replay

The standard 7,102-frame `gg CSGO_MULTIHEAD1` replay with `fps_max 9999` never
reaches the limiter. Results from `tools/analyze_metal_benchmark.py` for six
pairs, A first in pairs 1–3 and B first in pairs 4–6:

| Pair | A FPS | B FPS | A 1% low | B 1% low | A p99 | B p99 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 425.78 | 416.36 | 65.16 | 62.21 | 6.818 ms | 8.701 ms |
| 2 | 429.99 | 408.72 | 67.36 | 60.55 | 7.072 ms | 9.245 ms |
| 3 | 424.78 | 427.37 | 64.17 | 67.70 | 7.527 ms | 7.514 ms |
| 4 | 424.01 | 424.46 | 62.36 | 62.03 | 8.219 ms | 8.504 ms |
| 5 | 426.16 | 426.22 | 62.54 | 63.04 | 8.050 ms | 8.089 ms |
| 6 | 414.84 | 406.60 | 59.32 | 59.40 | 8.276 ms | 8.950 ms |
| Mean | 424.26 | 418.29 | 63.49 | 62.49 | 7.660 ms | 8.501 ms |

Both builds used 17.3 s of CPU time per replay. Three pairs are within 0.6%.
The other three favor A by 2–5%. In a timedemo the change adds one function
call per frame and never sleeps, so this spread most likely comes from the
background load, not from the change. It was not re-measured on an idle
machine.

## Main menu

Each build sat at the main menu with `fps_max 100` for about 37 s. Twenty
`ps` samples were taken between 10 and 30 s after launch.

| Run | Game process CPU, `ps` mean | CPU time over 37 s |
| --- | ---: | ---: |
| A 1 | 102.0% | 38.1 s |
| A 2 | 101.9% | 37.8 s |
| B 1 | 31.4% | 11.2 s |
| B 2 | 30.1% | 10.8 s |
| B, `fps_sleep 0` | 102.2% | 38.1 s |

The browser host processes used less than 1% in every run.

## Not measured

- Power. `powermetrics` requires root.
- Windows. Sleep precision depends on the platform timer, so pacing there
  needs a separate check.
- Caps above the frame rate the scene can reach, where the limiter never
  waits, and VSync on.
- Input latency and audio. Runs used `-nosound`, and no input or audio problem
  was observed during the runs.

The run directories, the analysis script and command files are in the local,
ignored `build/bench/` directory of the frame limiter worktree.
