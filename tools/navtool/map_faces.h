#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "map/bsp.h"
#include "vec3.h"

namespace cse::botbrain::navtool {

// The faces of one brush model, for an entity that has it.
struct MapGroup {
    int model = 0;           // 0: the world
    std::string className;   // "worldspawn", or the brush entity's
    Vec3 origin;             // the entity's, which its vertices are relative to
    std::vector<std::uint32_t> triangles;   // three vertex numbers each
};

// Reads the faces of a version 30 BSP file, of which map holds the entities:
// a group for the world and one for each entity with a brush model, in entity
// order. Sky, clip and other faces the game does not draw are left out, but
// for those of triggers and ladders. The file is untrusted: the first number
// that does not fit fails, and error says in which lump.
bool ReadMapFaces(const std::uint8_t *data, std::size_t size, const Bsp &map, std::vector<Vec3> &vertices,
    std::vector<MapGroup> &groups, std::string &error);

} // namespace cse::botbrain::navtool
