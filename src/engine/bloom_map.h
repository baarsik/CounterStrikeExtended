#pragma once

// Finds the lamps of a map for bloom, from what the map file says about its surfaces, textures and entities. The look
// of the game alone cannot tell a lamp from a sunny wall. It knows nothing about the engine or a graphics API.

#include "render/native/bloom_lamps.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cse {
namespace bloom {

// Brightness and colors go from 0 to 255 here, as in the map file.

// What a texture shows, as far as that decides about lamps.
struct TextureLook {
    // The darkest brightness of its brightest twentieth, and the same for each color alone.
    float top = 0.0f;
    std::array<float, 3> topColor{};
    float mean = 0.0f;
};

constexpr std::size_t kPaletteColors = 256;

// The texels are indices into a palette of kPaletteColors colors. In a texture with holes the last one is a hole.
TextureLook LookOf(const std::uint8_t* texels, std::size_t count, const std::uint8_t* palette, bool hasHoles);

// Whether the texture that a surface shows now can be the light of a lamp. That of a lamp that is off cannot.
bool IsBright(const TextureLook& look);

// How a lightmap lights a surface with every light of the map switched on.
struct LightLook {
    bool known = false; // Some surfaces have no lightmap.
    float dark = 0.0f;  // Only a twentieth of the surface is darker.
    float median = 0.0f;
};

// Red, green and blue for each place of the lightmap, once for each style.
LightLook LightOf(const std::uint8_t* samples, std::size_t places, std::size_t styles);

struct MapTexture {
    std::string name;
    TextureLook look;
};

constexpr int kNoTexture = -1;

struct MapSurface {
    int model = 0; // 0 is the world, the others belong to an entity.
    int texture = kNoTexture;
    // In MapCopy::corners.
    std::size_t firstCorner = 0;
    std::size_t corners = 0;
    Place normal{}; // To the side that is seen.
    LightLook light;
};

struct MapCopy {
    std::vector<MapTexture> textures;
    std::vector<Place> corners;
    std::vector<MapSurface> surfaces;
    std::string_view entities;
};

// Why a surface counts as a lamp.
enum class LampSign {
    Marked,     // The name of its texture says that the compiler of the map took it for a light.
    FullBright, // The map lights nearly every surface with this texture fully.
    Named,      // A small surface whose texture is called a lamp.
    BesideGlow, // A small bright surface with a sprite of a glow.
    SeeThrough, // A small bright surface of an entity that is a little transparent.
};

struct SurfaceLamp {
    std::size_t surface = 0; // In MapCopy::surfaces.
    LampSign sign = LampSign::Marked;
    // Which corners of the surface to draw, in their order: all, or those that keep the shape best.
    std::vector<std::size_t> corners;
};

// A sprite of a glow without any surface that is a lamp.
struct SpriteLamp {
    Place place{};
    float behind = 0.0f; // The brightness of what it hangs in front of, from 0 to 1.
};

struct MapLamps {
    std::vector<SurfaceLamp> surfaces;
    std::vector<SpriteLamp> sprites;
};

// What the lamps of a map can cost is limited here, where nothing moves, so that a view needs no limit for their number
// and corners. All limits leave the stock maps as they are.
constexpr std::size_t kMostSurfaceLamps = 1024; // The stock maps have at most 350,
constexpr std::size_t kMostSpriteLamps = 64;    // 29 of these
constexpr std::size_t kMostDrawnCorners = 3072; // and 1691 corners. A sprite counts with those of its disc.
// Every lamp is cut along its corners, so the work grows with their square. A rounder one is drawn with so many.
constexpr std::size_t kMostLampCorners = 8;
// The lamps that a player can come close to together. So many shine to the same side with their middles in a ball of
// kLampNeighborhood units around one of them. The stock maps have at most 11.
constexpr std::size_t kMostLampsNearby = 12;
constexpr float kLampNeighborhood = 64.0f;

MapLamps FindLamps(const MapCopy& map);

// The entity of a see-through lamp must have at least this strength, from 0 to 255.
constexpr int kLowestSeeThroughAmount = 200;
constexpr float kSpriteLampRadius = 3.0f;

} // namespace bloom
} // namespace cse
