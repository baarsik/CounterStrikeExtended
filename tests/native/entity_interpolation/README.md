# Entity interpolation fixtures

Configure from the repository root:

```sh
cmake -S tests/native/entity_interpolation -B build/entity-interpolation -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/entity-interpolation --parallel
ctest --test-dir build/entity-interpolation --output-on-failure
```

The `entity-interpolation-*` cases compile `src/engine/entity_interpolation_policy.h`, the smoothed path that
`cl_smoothinterp` selects for other players. A test helper picks the history window the same way as
`CL_FindInterpolationUpdates`, and `ClassicX` mirrors the classic `CL_PureOrigin` path for comparison. They pin:

- `straight`, `through-snapshots`, `no-overshoot`, `continuous-velocity`: constant velocity stays a straight line,
  even across a lost snapshot; the curve passes through every snapshot; no axis leaves its segment's endpoints at
  stops, reversals or sharp accelerations; and velocity is continuous at a snapshot where straight segments kink.
- `extrapolation`, `landing`, `hold`, `angles`: past the newest snapshot the origin leaves at the last velocity,
  coasts horizontally at most that velocity times `kExtrapolationTimeConstant` and never past
  `kMaximumCoastDistance`, and angles hold; vertical motion stops after `kVerticalExtrapolationShare` of an interval,
  as the classic path does, so an unseen landing does not sink the model; single or out-of-range samples hold; yaw
  turns the short way across 180.
- `history-ring`: `HistoryWindow`, which the engine uses on its 64-slot ring, finds neighbours across the wrap,
  never takes the slot after the head (the oldest snapshot) as a newer one even when its time is later, skips the
  empty slots `CL_ResetPositions` leaves, and holds a single usable pose.
- `late-packet`, `correction-limits`, `clock-step-back`: a late snapshot that revises a drawn pose fades in without
  a jump; teleport sized revisions snap; a repeated call with the same time and history returns the same pose; a
  stale player or a clock that jumped back by more than `kStaleSeconds` starts without a correction; a small clock
  step back, which moves the target back with it, fades instead of jumping.
- `delay`: the curve is evaluated at the caller's target time (`cl.time - ex_interp`), so the delay that
  `lerp_msec` reports to lag compensation is unchanged.
- `strafe-simulation`: a player strafing at 1.5 Hz over seven networks (20 to 100 updates per second, `ex_interp`
  0.01 to 0.1, 0 to 25% loss, up to 10 ms jitter) drawn at 240 fps. The smoothed path must have less
  frame-to-frame acceleration than the classic path and a mean error from the true path no larger. It prints both.

These tests do not cover the engine's history search, entity resets, prediction or rendering; those run in game.
