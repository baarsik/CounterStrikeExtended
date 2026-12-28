#pragma once

#include <cstddef>

#include "net_api.h"

extern double realtime;

// Blocks that the query source holds.
std::size_t LiveAllocations();
// Hands the last freed block out again for the next request of the same size.
void ReuseFreedBlocks(bool reuse);

extern int packetsSent;
