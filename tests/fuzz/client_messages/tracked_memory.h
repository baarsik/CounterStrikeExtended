#pragma once

#include <cstddef>

namespace stand_in {
// The engine leaves the message through a long jump, or ends the program with a message.
struct Refusal {};

// The memory functions of the engine remember what they gave out. This returns everything to the allocator.
void FreeMemory();

// Ends the program if something was not given back.
void RequireNoMemory();

// Keeps what was given out so far until the program ends.
void ForgetMemory();

// Reads every byte, so that the address checks see it.
void Read(const void* data, std::size_t size);
void ReadText(const char* text);
}
