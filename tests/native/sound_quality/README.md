# Sound mixer quality fixtures

```sh
cmake -S tests/native/sound_quality -B build/sound-quality -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/sound-quality --parallel
ctest --test-dir build/sound-quality --output-on-failure
```

The `sound-quality-*` cases compile `src/engine/sound_quality.h`, the processing that
`snd_mixquality 1` (High) adds to the software mixer, without the engine. They pin:

- `cvar`: only values of 1 and above select High; `0`, fractions, negatives and NaN keep Classic.
- `limiter-passthrough`, `limiter-peaks`, `limiter-release`: samples within the ceiling (1 dB
  below full scale) pass unchanged, a louder peak lands exactly on the ceiling with both channels
  scaled alike, and the gain recovers by 1 - 1/e per release time and then returns to exactly one.
- `resample-down`, `resample-up`, `resample-edges`: the load-time resampler keeps an 8 kHz tone
  within 0.1 dB from 44.1 kHz to 22.05 kHz, removes a 15 kHz tone that nearest-sample decimation
  to 11 kHz would fold to 3975 Hz by at least 60 dB, keeps a 1 kHz tone from 8 kHz to 11 kHz, keeps
  a sound that loops from its first sample level at both edges of its cache, starts later loops and
  one-shots from silence, and lets one-shots fall silent.
- `plan`: the cache format each rate gets at each quality, `hisound` and `loadas8bit` setting. Stock
  rates load unchanged, High keeps sounds above 11 kHz at 22 kHz, and both keep 8-bit sources 8-bit,
  which mouth movement and sentence pitch need.
- `switch`: after a setting change, idle stale caches are freed, playing ones wait, and an evicted
  cache that still plays keeps its record so it reloads in the format its channel was positioned in.
- `rescale`: a channel moved onto a cache rebuilt at another rate, such as after `hisound 0`, keeps
  its position in time and its (possibly trimmed) end, and never runs past the new cache.
- `loop-restart`: a hires loop restart plays from the loop start through the cache end. The original
  end calculation stopped a loop starting in the second half before it began, so the paint loop
  restarted it forever, and cut loops starting in the first half short.
- `sample-scale`: sentence word positions and trims move to a rebuilt cache within its length.

The decisions `snd_mem.cpp` makes live in the header and are pinned here; the engine glue around
them (cache records in `snd_mem.cpp`, the limited transfer in `sound_transfer_impl.h`) is covered
by the [sound transfer fixture](../sound/CMakeLists.txt) for the limiter and by in-game checks.
