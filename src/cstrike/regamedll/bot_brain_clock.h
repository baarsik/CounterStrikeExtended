#pragma once

// How long a learned bot's commands last. No engine headers; the caller knows the time.

namespace cse::botbrain_clock {

// The game rounds a command's time down to msec whole milliseconds, and drops the rest.
// This keeps the rest in carry, for the bot's next commands, and returns msec, or one more
// once a whole millisecond is there. elapsed is the time since the last command, in
// seconds. Where msec is not that time rounded down, as after a gap or a new map, carry
// starts again from 0.
unsigned char CarryMsec(float elapsed, unsigned char msec, double &carry);

} // namespace cse::botbrain_clock
