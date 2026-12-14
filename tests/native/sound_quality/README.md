# Sound mixer quality fixtures

```sh
cmake -S tests/native/sound_quality -B build/sound-quality -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/sound-quality --parallel
ctest --test-dir build/sound-quality --output-on-failure
```

The `sound-quality-*` cases compile `src/engine/sound_quality.h`, the processing that
`snd_mixquality 1` (High) adds to the software mixer, without the engine. They pin:

- `cvar`: only values of 1 and above select High; `0`, fractions, negatives and NaN keep Classic.
- `upsampler-passthrough`, `upsampler-blocks`: the 11 kHz to 22 kHz half-band upsampler passes a
  constant level exactly, emits every input sample unchanged after its fixed delay, and gives the
  same output for any paint block size, in place, and after `Remember` kept its history.
- `upsampler-images`: a 4 kHz tone keeps its level within 0.1 dB and its 7025 Hz image is at least
  60 dB down, where the original two-point average leaves it less than 12 dB down.
- `limiter-passthrough`, `limiter-peaks`, `limiter-release`: samples within the ceiling (1 dB
  below full scale) pass unchanged, a louder peak lands exactly on the ceiling with both channels
  scaled alike, and the gain recovers by 1 - 1/e per release time and then returns to exactly one.
- `resample-down`, `resample-up`, `resample-edges`: the load-time resampler keeps an 8 kHz tone
  within 0.1 dB from 44.1 kHz to 22.05 kHz, removes a 15 kHz tone that nearest-sample decimation
  to 11 kHz would fold to 3975 Hz by at least 60 dB, keeps a 1 kHz tone from 8 kHz to 11 kHz, keeps
  looping sounds level across their end and lets one-shots fall silent.

The mixer integration (cache conversion in `snd_mem.cpp`, the paint upsampler in `snd_mix.cpp`
and the limited transfer in `sound_transfer_impl.h`) is covered by the
[sound transfer fixture](../sound/CMakeLists.txt) for the limiter and by in-game checks.
