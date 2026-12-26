#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace stand_in {
// The engine leaves the demo through a long jump.
struct EndOfDemo {};

extern std::map<std::string, std::vector<std::uint8_t>> files;
extern std::vector<std::string> arguments;

// Forgets files, the command and everything that the client knows.
void Reset();
void Command(const std::vector<std::string>& words);
} // namespace stand_in
