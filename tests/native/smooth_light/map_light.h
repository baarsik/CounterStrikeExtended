#pragma once

// The stored light of a map file.

#include "engine_light.h"

#include <filesystem>
#include <vector>

namespace light_test {

// A place on a surface, in luxels from its first luxel.
struct Place {
    double s;
    double t;
};

struct LitSurface {
    int width; // In luxels.
    int height;
    std::vector<Color> light; // Of the first light style.
    std::vector<Place> corners;
};

// The surfaces of the world that have a light page of their own. Fails with an exception.
std::vector<LitSurface> ReadLitSurfaces(const std::filesystem::path& map);

} // namespace light_test
