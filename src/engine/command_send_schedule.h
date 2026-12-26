#pragma once

#include <algorithm>

namespace cse {

// Returns when the next movement packet may leave after one is sent at now. scheduled is when the sent packet was due.
//
// Counting from the due time instead of from now keeps cl_cmdrate as an average. Frames never line up with the commands
// exactly, and restarting the wait at every late packet would hold back the next command, which then shares a packet
// and reaches the server late. Time lost in a stall is not made up: the schedule never falls behind now. Local games send
// without waiting for the schedule, so it must not run ahead of now by more than one interval either.
inline double NextCommandSendTime(double scheduled, double now, float packetsPerSecond) {
    if (packetsPerSecond <= 0.0f) {
        return now;
    }
    // Parenthesized so that the min and max macros of engine headers do not apply.
    return (std::max)((std::min)(scheduled, now) + 1.0 / packetsPerSecond, now);
}

} // namespace cse
