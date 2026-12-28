#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cse::botbrain {
class World;
}

namespace cse::botbrain::demo {

bool ReadWholeFile(const std::string &path, std::vector<std::uint8_t> &bytes, std::string &error);

// A map's files in a maps directory.
struct MapFiles {
    // Their common path, without an extension.
    std::string base;
    std::vector<std::uint8_t> bsp;
    std::vector<std::uint8_t> nav;
    bool hasNav = false;
};

// Reads <map>.bsp and <map>.nav from a maps directory, by the name given or in
// lower case. Without a .nav it fails when needsNav is set.
bool ReadMapFiles(const std::string &mapsDirectory, const std::string &mapName, bool needsNav, MapFiles &files,
    std::string &error);

// The files of a map that ReadMapFiles and LoadWorld may read, there or not: a
// command must not write to them.
std::vector<std::string> MapFilePaths(const std::string &mapsDirectory, const std::string &mapName, bool withThreats);

// Loads the map a recording was made on from a maps directory holding
// <map>.bsp, <map>.nav and optionally <map>.bbthreat, which is read only
// withThreats. recordedCrc is the recording's map CRC, 0 when it has none.
bool LoadWorld(const std::string &mapsDirectory, std::uint32_t recordedCrc, World &world, std::string &error,
    bool withThreats = true);

} // namespace cse::botbrain::demo
