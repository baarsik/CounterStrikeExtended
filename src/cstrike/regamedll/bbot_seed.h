#pragma once

// The seeds of bots that keep a person's habits for a life. No engine headers.

#include <cstdint>

namespace cse::bbot {

// The seed of a bot by its id, which counts from 1 at each start of the server. With the id alone the first bots
// of every start would be the same people. start is a number of this start; the same two numbers give the same
// seed on every platform.
std::uint32_t BrainSeed(std::uint32_t start, std::uint32_t botId);

// The largest number of a start: up to here every whole number is a float, so that bot_brain_seed can hold it.
constexpr std::uint32_t LargestStart = 1u << 24;

// A number for this start of the server, from the clock, from 1 to LargestStart. The game's own random numbers
// stay as they are.
std::uint32_t StartNumber();

} // namespace cse::bbot
