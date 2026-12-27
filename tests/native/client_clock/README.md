# Client clock fixtures

Configure from the repository root:

```sh
cmake -S tests/native/client_clock -B build/client-clock -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/client-clock --parallel
ctest --test-dir build/client-clock --output-on-failure
```

The `client-clock-*` cases compile `src/engine/client_clock_policy.h`, which moves `cl.time` in multiplayer when
`cl_smoothclock` is on. A test client drives it in the engine's order: advance, read packets, finish. They pin:

- `first-packet`, `reset`, `resync`, `drop-history`: the first frame with packets after a reset sets the clock to the
  newest of them; a difference over `kResyncSeconds` sets it in the same frame, in both directions; and nothing of the
  old situation is left afterwards.
- `constant`, `converge`, `limits`, `frame-rate`: no correction without an offset; an offset shrinks without
  overshooting; the clock runs at 70% to 130% of real speed from 4 to 1000 FPS; and recovery takes equally long at 60
  and 1000 FPS, within two frames.
- `outlier`, `newest-only`, `hold`: one odd packet among three changes nothing; only the newest packet of a frame
  counts, also when packets of 0.15 s arrive at once.
- `expiry`, `full-ring`, `bad-input`: old samples leave, a full ring replaces the oldest, and a server time that is not
  a number is ignored, also after a usable one in the same frame.
- `statistics`: what `cl_clockstats` prints.
- `server-speed`, `normal-speed`: the clock learns the speed of a server started with `-timescale` and then runs evenly
  at it, from 0.25 to 4 times real time; two latency jumps or server stalls do not leave it at a wrong speed.
- `network-simulation`: a minute on seven networks (60 to 1000 FPS, 20 or 100 updates per second, up to 3 ms average
  jitter and 10% loss) next to `ClassicClock`, a copy of the logic that `cl_smoothclock 0` selects. The clock must not
  step over 1 ms or run backwards, and its average offset must stay within 1 ms of the classic one. It prints both.

The fuzz test [client_messages](../../fuzz/client_messages/) runs `cl_clock.cpp` with both clocks. Demos and rendering
are not covered; those run in game.
