# Sound mixing

Compiles the actual room effects, sentence word painting and channel mixing of `src/engine/snd_mix.cpp` with authored
sound caches of exact size.

- `reference` mixes 8-bit and 16-bit sounds at many pitches, compressions, trims and room types, and compares a hash of
  every painted block with the recorded one. The hash must not change for valid sounds.
- `delays` and `rates` give the room effects negative, non-finite and excessive delays, and raise the paint rate while
  the effects run.
- `pitch`, `compression`, `long-word` and `trimming` use sentence words whose parameters, length or trim points reach
  outside the sound.

Configure with `-DCSE_MIXING_SANITIZERS=ON` to run the mixer under ASan and UBSan.
