#pragma once

// Reads a map and the textures that it takes from the game's texture files, for the lamps of bloom.

#include "bloom_map.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bloom_test {

// The space of a map and which surfaces its compiler says can be seen from where.
struct MapSpace {
    struct Leaf {
        cse::bloom::Place middle{};
        bool isOpen = false; // An eye can be in it.
        std::vector<std::size_t> surfaces;
    };
    // Splits the space at a plane. A child below 0 is the leaf -1 - child.
    struct Node {
        cse::bloom::Place normal{};
        float distance = 0.0f;
        std::int32_t children[2]{};
    };
    std::vector<Leaf> leaves;
    std::vector<Node> nodes;
    std::vector<std::vector<std::size_t>> seenLeaves; // From each leaf.

    std::size_t LeafAt(const cse::bloom::Place& place) const;
};

struct MapFile {
    std::string entities;
    cse::bloom::MapCopy copy; // Its entities are those above.
    MapSpace space;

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
