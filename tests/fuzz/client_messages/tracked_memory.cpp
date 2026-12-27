// The memory functions of the engine, with a list of what they gave out.
#include "tracked_memory.h"

#include "common.h"
#include "mem.h"
#include "zone.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_set>

// Not static, so that the compiler keeps the copies.
unsigned char readBytes[4096];

namespace {
std::unordered_set<void*> allocations;

void* Track(void* memory) {
    if (!memory) {
        throw stand_in::Refusal();
    }
    allocations.insert(memory);
    return memory;
}
}

namespace stand_in {
void FreeMemory() {
    for (void* memory : allocations) {
        std::free(memory);
    }
    allocations.clear();
}

void RequireNoMemory() {
    if (!allocations.empty()) {
        std::fputs("The engine did not free all of its memory\n", stderr);
        std::abort();
    }
}

void ForgetMemory() {
    allocations.clear();
}

// The address checks look at a whole range at once when the library copies it.
void Read(const void* data, std::size_t size) {
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
    while (size > 0) {
        const std::size_t part = std::min(size, sizeof(readBytes));
        std::memcpy(readBytes, bytes, part);
        bytes += part;
        size -= part;
    }
}

void ReadText(const char* text) {
    Read(text, std::strlen(text));
}
}

// Every input clears megabytes of state. The library function has its range checked once instead of per word.
void Q_memset(void* destination, int fill, int count) {
    if (count > 0) {
        std::memset(destination, fill, static_cast<std::size_t>(count));
    }
}

// An address that is not known goes to the allocator, which reports it.
void* Mem_Malloc(size_t size) {
    return Track(std::malloc(size));
}

void* Mem_ZeroMalloc(size_t size) {
    return Track(std::calloc(1, size));
}

void* Mem_Realloc(void* memory, size_t size) {
    allocations.erase(memory);
    return Track(std::realloc(memory, size));
}

char* Mem_Strdup(const char* text) {
    const std::size_t size = std::strlen(text) + 1;
    return static_cast<char*>(std::memcpy(Mem_Malloc(size), text, size));
}

void Mem_Free(void* memory) {
    allocations.erase(memory);
    std::free(memory);
}

void* Z_Malloc(int size) {
    return Mem_ZeroMalloc(static_cast<size_t>(size));
}

void Z_Free(void* memory) {
    Mem_Free(memory);
}
