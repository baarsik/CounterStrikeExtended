#pragma once

// Soft smoke, the part that runs on the processor: constants for each puff, the lists that tell every screen tile which
// puffs it can see, and the noise tile for the folds. It knows nothing about the engine or a graphics API.
//
// A ray starts at the eye and has the unit direction d. The shader reads PuffConstants and calculates from them:
//   distance along the ray to the plane of the puff   a = dot(d, centre)
//   place in the sprite                               U = 0.5 + dot(d, uAxis),  V = 0.5 + dot(d, vAxis)
//   density there                                     A = -ln(max(1 - alpha*sprite(frame, U, V), MinimumTransmission))
//   squared distance between ray and centre           r2 = distanceSquared - a*a

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace cse {
namespace softsmoke {

constexpr float NearPlane = 4.0f;
// A sprite can be fully opaque in theory. The limit keeps its density finite.
constexpr float MinimumTransmission = 1.0f / 1024.0f;
// A puff counts for a ray that passes its centre within this many half sides: sqrt(2.04) from the shading, rounded up.
// The corners of the sprite lie at sqrt(2).
constexpr float ReachPerHalfSide = 1.4283f;

// One puff as the client draws it today.
struct Puff {
    float origin[3];
    float side; // Full width in units.
    float rollDegrees;
    std::uint32_t frame;
    std::uint8_t alpha;
    std::uint8_t grey;
};

// Four texels of four floats.
struct PuffConstants {
    float centre[3]; // Relative to the eye.
    float alpha;     // 0 to 1.
    float uAxis[3];
    float frame;
    float vAxis[3];
    float grey; // 0 to 255.
    float halfSide;
    float frontDensity; // A0: density in the middle of a round puff that hides as much as the sprite does on average.
    float distanceSquared;
    float unused;
};
static_assert(sizeof(PuffConstants) == 16 * sizeof(float), "The shader reads four texels for each puff");

// Average density of each sprite frame for every alpha a puff can have.
class SpriteDensity {
public:
    // The frames follow each other, one byte of alpha per pixel.
    void Build(const std::uint8_t* pixels, std::size_t pixelsPerFrame, std::uint32_t frameCount);
    // Like the engine, shows frame 0 for a frame that does not exist.
    std::uint32_t ValidFrame(std::uint32_t frame) const;
    // A0 of PuffConstants. 0 without a sprite.
    float FrontDensity(std::uint32_t frame, std::uint8_t alpha) const;

private:
    static constexpr std::size_t AlphaCount = 256;
    std::vector<std::array<float, AlphaCount>> frames;
};

// False if the puff cannot be seen at all: transparent, without a size, or with a value that is not a finite number.
bool MakePuffConstants(const Puff& puff, const float (&eye)[3], const SpriteDensity& density, PuffConstants& constants);

// Puts the farthest puff first, as smoke in fog needs it. Puffs at the same distance keep their order.
void SortFromFar(std::vector<PuffConstants>& puffs);

struct View {
    float forward[3];
    float right[3];
    float up[3];
    float tanHalfWidth;
    float tanHalfHeight;
    int width; // Of the viewport, in pixels.
    int height;
};

// Pixels of the viewport, counted from its upper left corner. right and bottom are not part of it.
struct PixelRect {
    int left;
    int top;
    int right;
    int bottom;
};

// One bit per puff for each tile of the viewport. A list can name a puff that the tile does not need, but never leaves
// one out that it does. There is no limit on the number of puffs. Keeps its memory from one view to the next.
class TileLists {
public:
    static constexpr int TileSize = 64;
    static constexpr std::size_t PuffsPerWord = 32;

    void Build(const View& view, const PuffConstants* puffs, std::size_t count);

    int Columns() const {
        return columns;
    }
    int Rows() const {
        return rows;
    }
    std::size_t WordsPerTile() const {
        return wordsPerTile;
    }
    // Tiles row by row from the top, WordsPerTile() words for each. Bit n of word w stands for puff 32*w + n.
    const std::vector<std::uint32_t>& Words() const {
        return words;
    }
    // The tiles that have puffs, cut off at the edge of the viewport. Empty (all 0) if there are none.
    PixelRect Bounds() const {
        return bounds;
    }

private:
    void PrepareTiles(const View& view);
    void AddPuff(const PuffConstants& puff, std::uint32_t bit);
    void FindBounds(const View& view);

    int columns = 0;
    int rows = 0;
    std::size_t wordsPerTile = 0;
    std::vector<std::uint32_t> words;
    PixelRect bounds{};

    // For each tile a cone that contains all its rays: axis, cosine and sine of the half angle.
    std::vector<float> axisX;
    std::vector<float> axisY;
    std::vector<float> axisZ;
    std::vector<float> cosines;
    std::vector<float> sines;
    std::vector<std::uint32_t> group; // The bits of 32 puffs for every tile.
};

// The folds: a cube of NoiseSize texels that repeats in all directions, the same on every computer.
// First byte: how dense the smoke is there, 0 to 1. Second byte: how much light reaches it from above, as
// byte/255*NoiseLightRange + NoiseLightMinimum; mean 0 and deviation 1.
constexpr int NoiseSize = 128;
constexpr std::size_t NoiseChannels = 2;
constexpr std::size_t NoiseBytes = NoiseChannels * NoiseSize * NoiseSize * NoiseSize;
constexpr float NoiseLightRange = 7.0f;
constexpr float NoiseLightMinimum = -3.5f;

// x changes fastest, then y, then z. Takes about a tenth of a second.
std::vector<std::uint8_t> BuildNoiseTile();

} // namespace softsmoke
} // namespace cse
