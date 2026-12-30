#pragma once

// Reads a map and the textures that it takes from the game's texture files, for the lamps of bloom.

#include "bloom_map.h"

#include <filesystem>
#include <string>
#include <vector>

namespace bloom_test {

struct MapFile {
    std::string entities;
    cse::bloom::MapCopy copy; // Its entities are those above.

    MapFile() = default;
    // The copy points into this object.
    MapFile(const MapFile&) = delete;
    MapFile& operator=(const MapFile&) = delete;
};

// Looks for the textures that the map does not have itself in every texture file of the folders. Fails with an
// exception if the map is damaged.
void ReadMap(const std::filesystem::path& path, const std::vector<std::filesystem::path>& textureFolders,
    MapFile& map);

} // namespace bloom_test
