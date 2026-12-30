#pragma once

// A map as its file stores it, as far as the light of its surfaces needs it.

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace light_test {

constexpr int Axes = 2; // Of a texture.
constexpr int MostStyles = 4;
constexpr std::uint8_t NoStyle = 255;

using Point = std::array<float, 3>;

struct StoredPlane {
    Point normal;
    float distance;
};

struct StoredSurface {
    int plane = 0;
    bool back = false;         // Seen from behind its plane.
    int flags = 0;             // Of the engine, for sky, water and moving belts.
    int textureFlags = 0;      // Of the map file.
    float projection[Axes][4] = {};
    std::vector<int> corners;  // In StoredMap::corners.
    std::array<std::uint8_t, MostStyles> styles = {NoStyle, NoStyle, NoStyle, NoStyle};
    int firstLight = -1;       // Byte in StoredMap::light, or -1.
};

// The world comes first, then its brush models.
struct StoredModel {
    int firstSurface;
    int surfaceCount;
};

struct StoredMap {
    std::vector<StoredPlane> planes;
    std::vector<Point> corners;
    std::vector<StoredSurface> surfaces;
    std::vector<StoredModel> models;
    std::vector<std::uint8_t> light; // Red, green and blue for each luxel, and the luxels of each light style.
};

// Fails with an exception.
StoredMap ReadMap(const std::filesystem::path& path);

// The luxels of a surface, counted along the texture from the origin of the map.
struct LuxelGrid {
    int first[Axes];
    int size[Axes];
};
LuxelGrid GridOf(const StoredMap& map, const StoredSurface& surface);

// A place on a surface, in luxels from its first luxel.
struct Place {
    double s;
    double t;
};
Place PlaceOf(const StoredSurface& surface, const LuxelGrid& grid, const std::array<double, 3>& point);

} // namespace light_test
