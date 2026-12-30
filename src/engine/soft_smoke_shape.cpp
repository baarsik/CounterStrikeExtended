#include "soft_smoke_shape.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace cse {
namespace softsmoke {
namespace {

constexpr double Pi = 3.14159265358979323846;
constexpr double DegreesToRadians = Pi / 180.0;
constexpr float ByteMaximum = 255.0f;

// Density of the puff ---------------------------------------------------------

// The mean of 1 - r*r over the square around a circle is pi/8. A round puff with this profile needs 8/pi times the mean
// density of the sprite in its middle to hide the same amount.
constexpr double RoundProfileScale = 8.0 / Pi;

// Below this horizontal distance the line from the eye to the puff counts as vertical.
constexpr double VerticalDistance = 0.001;

// The client removes a puff that gets smaller than this.
constexpr float SmallestSide = 0.0001f;

bool IsVisible(const Puff& puff) {
    return puff.alpha > 0 && puff.side >= SmallestSide && std::isfinite(puff.side) && std::isfinite(puff.rollDegrees)
        && std::isfinite(puff.origin[0]) && std::isfinite(puff.origin[1]) && std::isfinite(puff.origin[2]);
}

// Tile lists ------------------------------------------------------------------

// Room for rounding, here and in the shader.
constexpr float ReachMargin = 1.001f;
// A puff behind the eye still counts while the near plane cuts through it. The sprite is at least 16 units thick on
// either side and shifted by 0.3 of that; the round front reaches sqrt(1.02) half sides.
constexpr float SpriteDepthBehindEye = 16.0f * 1.3f;
constexpr float FrontDepthPerHalfSide = 1.01f;

// Noise -----------------------------------------------------------------------

constexpr int NoiseOctaves = 3;
constexpr int NoiseFirstCells = 8; // Along each edge of the cube; doubles with every octave.
constexpr float NoiseOctaveWeight = 0.6f;
constexpr float NoiseFalloff = 1.25f;
constexpr std::uint32_t NoiseSeed = 140;
constexpr std::uint32_t NoiseDepthSeed = 77; // Added to the seed for the third coordinate.
constexpr double DensityMean = 0.5;
constexpr double DensityDeviation = 0.35;
// The light comes from above, slightly tilted, and passes this many texels of smoke.
constexpr int LightSteps = 8;
constexpr float LightStepX = 0.6f;
constexpr float LightStepY = 0.2f;
constexpr float LightLoss = 0.15f;
constexpr std::size_t NoiseTexels = NoiseBytes / NoiseChannels;
constexpr int NoiseMask = NoiseSize - 1;

std::uint32_t RandomBits(std::uint32_t x, std::uint32_t y, std::uint32_t z, std::uint32_t seed) {
    std::uint32_t bits = x * 374761393u + y * 668265263u + z * 2147483647u + seed * 1274126177u;
    bits = (bits ^ (bits >> 13)) * 1274126177u;
    bits ^= bits >> 16;
    bits *= 2654435761u;
    return bits ^ (bits >> 15);
}

struct Point {
    float x;
    float y;
    float z;
};

// One random point in each cell, in cells from the corner of its own cell.
std::vector<Point> ScatterPoints(int cells, std::uint32_t seed) {
    constexpr std::uint32_t LowHalf = 0xffff;
    constexpr int HalfBits = 16;
    constexpr float HalfRange = 65536.0f;
    std::vector<Point> points;
    points.reserve(static_cast<std::size_t>(cells) * cells * cells);
    for (int z = 0; z < cells; ++z) {
        for (int y = 0; y < cells; ++y) {
            for (int x = 0; x < cells; ++x) {
                const std::uint32_t plane = RandomBits(x, y, z, seed);
                const std::uint32_t depth = RandomBits(x, y, z, seed + NoiseDepthSeed);
                points.push_back({(plane & LowHalf) / HalfRange, (plane >> HalfBits) / HalfRange,
                    (depth & LowHalf) / HalfRange});
            }
        }
    }
    return points;
}

// Adds weight*max(0, 1 - 1.25*r*r) to every texel, with r the distance to the nearest point in cells.
void AddOctave(int cells, std::uint32_t seed, float weight, std::vector<float>& values) {
    // Points farther away than this add nothing, so the neighbouring cells are enough.
    constexpr float FarthestSquared = 1.0f / NoiseFalloff;
    const std::vector<Point> points = ScatterPoints(cells, seed);
    const int texelsPerCell = NoiseSize / cells;
    const int cellMask = cells - 1;
    std::vector<float> nearest(texelsPerCell);
    for (int z = 0; z < NoiseSize; ++z) {
        const int cellZ = z / texelsPerCell;
        const float placeZ = (z + 0.5f) / texelsPerCell;
        for (int y = 0; y < NoiseSize; ++y) {
            const int cellY = y / texelsPerCell;
            const float placeY = (y + 0.5f) / texelsPerCell;
            float* row = &values[(static_cast<std::size_t>(z) * NoiseSize + y) * NoiseSize];
            for (int cellX = 0; cellX < cells; ++cellX) {
                std::fill(nearest.begin(), nearest.end(), FarthestSquared);
                for (int neighbour = 0; neighbour < 27; ++neighbour) {
                    const int nearX = cellX + neighbour % 3 - 1;
                    const int nearY = cellY + neighbour / 3 % 3 - 1;
                    const int nearZ = cellZ + neighbour / 9 - 1;
                    const Point& point =
                        points[((nearZ & cellMask) * cells + (nearY & cellMask)) * cells + (nearX & cellMask)];
                    const float distanceY = nearY + point.y - placeY;
                    const float distanceZ = nearZ + point.z - placeZ;
                    const float squared = distanceY * distanceY + distanceZ * distanceZ;
                    if (squared >= FarthestSquared) {
                        continue;
                    }
                    for (int i = 0; i < texelsPerCell; ++i) {
                        const float distanceX = nearX + point.x - (cellX * texelsPerCell + i + 0.5f) / texelsPerCell;
                        nearest[i] = std::min(nearest[i], squared + distanceX * distanceX);
                    }
                }
                for (int i = 0; i < texelsPerCell; ++i) {
                    row[cellX * texelsPerCell + i] += weight * (1.0f - NoiseFalloff * nearest[i]);
                }
            }
        }
    }
}

// Shifts and scales the values to the given mean and deviation.
void Normalize(std::vector<float>& values, double wantedMean, double wantedDeviation) {
    double sum = 0.0;
    for (const float value : values) {
        sum += value;
    }
    const double mean = sum / static_cast<double>(values.size());
    double squares = 0.0;
    for (const float value : values) {
        squares += (value - mean) * (value - mean);
    }
    const double scale = wantedDeviation / std::sqrt(squares / static_cast<double>(values.size()));
    for (float& value : values) {
        value = static_cast<float>(wantedMean + (value - mean) * scale);
    }
}

// What the smoke above each texel takes away from its light.
std::vector<float> SmokeAbove(const std::vector<float>& density) {
    std::vector<float> above(density.size(), 0.0f);
    for (int step = 1; step <= LightSteps; ++step) {
        const float shiftX = LightStepX * step;
        const float shiftY = LightStepY * step;
        const int wholeX = static_cast<int>(shiftX);
        const int wholeY = static_cast<int>(shiftY);
        const float partX = shiftX - wholeX;
        const float partY = shiftY - wholeY;
        const float weight = 1.0f - static_cast<float>(step - 1) / LightSteps;
        for (int z = 0; z < NoiseSize; ++z) {
            const float* layer = &density[static_cast<std::size_t>((z + step) & NoiseMask) * NoiseSize * NoiseSize];
            for (int y = 0; y < NoiseSize; ++y) {
                const float* row = layer + ((y + wholeY) & NoiseMask) * NoiseSize;
                const float* nextRow = layer + ((y + wholeY + 1) & NoiseMask) * NoiseSize;
                float* out = &above[(static_cast<std::size_t>(z) * NoiseSize + y) * NoiseSize];
                for (int x = 0; x < NoiseSize; ++x) {
                    const int left = (x + wholeX) & NoiseMask;
                    const int right = (left + 1) & NoiseMask;
                    const float first = row[left] + (row[right] - row[left]) * partX;
                    const float second = nextRow[left] + (nextRow[right] - nextRow[left]) * partX;
                    out[x] += weight * (first + (second - first) * partY);
                }
            }
        }
    }
    return above;
}

std::uint8_t ToByte(float share) {
    return static_cast<std::uint8_t>(std::min(std::max(share, 0.0f), 1.0f) * ByteMaximum + 0.5f);
}

} // namespace

void SpriteDensity::Build(const std::uint8_t* pixels, std::size_t pixelsPerFrame, std::uint32_t frameCount) {
    frames.assign(pixelsPerFrame > 0 ? frameCount : 0, {});
    for (std::array<float, AlphaCount>& frame : frames) {
        // Counting the pixels of each value first leaves few logarithms.
        std::array<std::size_t, AlphaCount> pixelsWithValue{};
        for (std::size_t i = 0; i < pixelsPerFrame; ++i) {
            ++pixelsWithValue[pixels[i]];
        }
        pixels += pixelsPerFrame;
        for (std::size_t alpha = 0; alpha < AlphaCount; ++alpha) {
            double sum = 0.0;
            for (std::size_t value = 0; value < AlphaCount; ++value) {
                if (pixelsWithValue[value] > 0) {
                    const double opacity = static_cast<double>(alpha * value) / (ByteMaximum * ByteMaximum);
                    const double transmission = std::max(1.0 - opacity, static_cast<double>(MinimumTransmission));
                    sum -= std::log(transmission) * static_cast<double>(pixelsWithValue[value]);
                }
            }
            frame[alpha] = static_cast<float>(RoundProfileScale * sum / static_cast<double>(pixelsPerFrame));
        }
    }
}

std::uint32_t SpriteDensity::ValidFrame(std::uint32_t frame) const {
    return frame < frames.size() ? frame : 0;
}

float SpriteDensity::FrontDensity(std::uint32_t frame, std::uint8_t alpha) const {
    return frames.empty() ? 0.0f : frames[ValidFrame(frame)][alpha];
}

bool MakePuffConstants(const Puff& puff, const float (&eye)[3], const SpriteDensity& density,
    PuffConstants& constants) {
    if (!IsVisible(puff)) {
        return false;
    }

    // The sprite stands upright and faces the eye. Its axes depend only on the line from the eye to the centre, so the
    // smoke does not change when the player turns.
    const double x = static_cast<double>(puff.origin[0]) - eye[0];
    const double y = static_cast<double>(puff.origin[1]) - eye[1];
    const double z = static_cast<double>(puff.origin[2]) - eye[2];
    const double horizontal = std::sqrt(x * x + y * y);
    const double distance = std::sqrt(x * x + y * y + z * z);
    const float distanceSquared = static_cast<float>(distance * distance);
    if (!std::isfinite(distanceSquared)) {
        return false;
    }
    double sideX = 1.0;
    double sideY = 0.0;
    if (horizontal >= VerticalDistance) {
        sideX = y / horizontal;
        sideY = -x / horizontal;
    }
    // Both axes have the length of the distance. The second one is cross(side, centre).
    const double across[3] = {sideX * distance, sideY * distance, 0.0};
    const double upward[3] = {sideY * z, -sideX * z, sideX * y - sideY * x};
    const double roll = puff.rollDegrees * DegreesToRadians;
    const double cosine = std::cos(roll);
    const double sine = std::sin(roll);

    constants = {};
    constants.centre[0] = static_cast<float>(x);
    constants.centre[1] = static_cast<float>(y);
    constants.centre[2] = static_cast<float>(z);
    for (int axis = 0; axis < 3; ++axis) {
        constants.uAxis[axis] = static_cast<float>((across[axis] * cosine - upward[axis] * sine) / puff.side);
        constants.vAxis[axis] = static_cast<float>((-across[axis] * sine - upward[axis] * cosine) / puff.side);
    }
    constants.alpha = puff.alpha / ByteMaximum;
    constants.frame = static_cast<float>(density.ValidFrame(puff.frame));
    constants.grey = puff.grey;
    constants.halfSide = puff.side * 0.5f;
    constants.frontDensity = density.FrontDensity(puff.frame, puff.alpha);
    constants.distanceSquared = distanceSquared;
    return true;
}

void SortFromFar(std::vector<PuffConstants>& puffs) {
    std::stable_sort(puffs.begin(), puffs.end(), [](const PuffConstants& first, const PuffConstants& second) {
        return first.distanceSquared > second.distanceSquared;
    });
}

void TileLists::PrepareTiles(const View& view) {
    columns = std::max(0, (view.width + TileSize - 1) / TileSize);
    rows = std::max(0, (view.height + TileSize - 1) / TileSize);
    const std::size_t tiles = static_cast<std::size_t>(columns) * rows;
    for (std::vector<float>* values : {&axisX, &axisY, &axisZ, &cosines, &sines}) {
        values->resize(tiles);
    }

    // Size of half a tile on a plane at distance 1. Tiles at the edge keep their full size: the last texel of a
    // smaller picture can lie outside the viewport.
    const float halfWidth = TileSize * view.tanHalfWidth / view.width;
    const float halfHeight = TileSize * view.tanHalfHeight / view.height;
    for (int row = 0; row < rows; ++row) {
        const float y = view.tanHalfHeight - (2 * row + 1) * halfHeight;
        for (int column = 0; column < columns; ++column) {
            const float x = (2 * column + 1) * halfWidth - view.tanHalfWidth;
            const float length = std::sqrt(1.0f + x * x + y * y);
            const std::size_t tile = static_cast<std::size_t>(row) * columns + column;
            axisX[tile] = (view.forward[0] + view.right[0] * x + view.up[0] * y) / length;
            axisY[tile] = (view.forward[1] + view.right[1] * x + view.up[1] * y) / length;
            axisZ[tile] = (view.forward[2] + view.right[2] * x + view.up[2] * y) / length;

            // The farthest ray goes through one of the corners. The sine comes from the cross product, because
            // 1 - cosine is lost in rounding when the player looks through a scope.
            float cosine = 1.0f;
            float sine = 0.0f;
            for (const float cornerX : {x - halfWidth, x + halfWidth}) {
                for (const float cornerY : {y - halfHeight, y + halfHeight}) {
                    const float lengths = length * std::sqrt(1.0f + cornerX * cornerX + cornerY * cornerY);
                    const float crossX = y - cornerY;
                    const float crossY = cornerX - x;
                    const float crossZ = x * cornerY - y * cornerX;
                    const float cornerSine = std::sqrt(crossX * crossX + crossY * crossY + crossZ * crossZ) / lengths;
                    if (cornerSine > sine) {
                        sine = cornerSine;
                        cosine = (1.0f + x * cornerX + y * cornerY) / lengths;
                    }
                }
            }
            cosines[tile] = cosine;
            sines[tile] = sine;
        }
    }
}

void TileLists::AddPuff(const PuffConstants& puff, std::uint32_t bit) {
    const float reach = ReachPerHalfSide * ReachMargin * puff.halfSide;
    const float behind = NearPlane - std::max(SpriteDepthBehindEye, FrontDepthPerHalfSide * puff.halfSide);
    const float x = puff.centre[0];
    const float y = puff.centre[1];
    const float z = puff.centre[2];
    const std::size_t tiles = group.size();
    for (std::size_t tile = 0; tile < tiles; ++tile) {
        const float along = axisX[tile] * x + axisY[tile] * y + axisZ[tile] * z;
        const float crossX = axisY[tile] * z - axisZ[tile] * y;
        const float crossY = axisZ[tile] * x - axisX[tile] * z;
        const float crossZ = axisX[tile] * y - axisY[tile] * x;
        const float across = std::sqrt(crossX * crossX + crossY * crossY + crossZ * crossZ);
        // The same for the two rays of the cone that point most toward and most away from the centre. Next to the eye,
        // a ray that leads away from the puff passes its centre closer than one that is turned sideways.
        const float towardAcross = across * cosines[tile] - along * sines[tile];
        const float towardAlong = along * cosines[tile] + across * sines[tile];
        const float awayAcross = across * cosines[tile] + along * sines[tile];
        const float awayAlong = along * cosines[tile] - across * sines[tile];
        const bool reaches = (towardAcross <= reach) | ((awayAcross <= reach) & (awayAlong < 0.0f));
        const bool meets = reaches & (towardAlong > behind);
        group[tile] |= meets ? bit : 0u;
    }
}

void TileLists::FindBounds(const View& view) {
    PixelRect found{std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), 0, 0};
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const auto first = words.begin() + (static_cast<std::size_t>(row) * columns + column) * wordsPerTile;
            if (std::all_of(first, first + wordsPerTile, [](std::uint32_t word) { return word == 0; })) {
                continue;
            }
            found.left = std::min(found.left, column * TileSize);
            found.top = std::min(found.top, row * TileSize);
            found.right = std::max(found.right, std::min((column + 1) * TileSize, view.width));
            found.bottom = std::max(found.bottom, std::min((row + 1) * TileSize, view.height));
        }
    }
    bounds = found.right > 0 ? found : PixelRect{};
}

void TileLists::Build(const View& view, const PuffConstants* puffs, std::size_t count) {
    PrepareTiles(view);
    const std::size_t tiles = axisX.size();
    wordsPerTile = (count + PuffsPerWord - 1) / PuffsPerWord;
    words.resize(tiles * wordsPerTile);
    for (std::size_t word = 0; word < wordsPerTile; ++word) {
        group.assign(tiles, 0);
        const std::size_t firstPuff = word * PuffsPerWord;
        const std::size_t puffsInWord = std::min(PuffsPerWord, count - firstPuff);
        for (std::size_t i = 0; i < puffsInWord; ++i) {
            AddPuff(puffs[firstPuff + i], 1u << i);
        }
        for (std::size_t tile = 0; tile < tiles; ++tile) {
            words[tile * wordsPerTile + word] = group[tile];
        }
    }
    FindBounds(view);
}

std::vector<std::uint8_t> BuildNoiseTile() {
    std::vector<float> density(NoiseTexels, 0.0f);
    float weight = 1.0f;
    for (int octave = 0; octave < NoiseOctaves; ++octave) {
        AddOctave(NoiseFirstCells << octave, NoiseSeed + octave, weight, density);
        weight *= NoiseOctaveWeight;
    }
    Normalize(density, DensityMean, DensityDeviation);
    for (float& value : density) {
        value = std::min(std::max(value, 0.0f), 1.0f);
    }

    std::vector<float> light = SmokeAbove(density);
    for (std::size_t i = 0; i < NoiseTexels; ++i) {
        light[i] = density[i] - LightLoss * light[i];
    }
    Normalize(light, 0.0, 1.0);

    std::vector<std::uint8_t> tile(NoiseBytes);
    for (std::size_t i = 0; i < NoiseTexels; ++i) {
        tile[NoiseChannels * i] = ToByte(density[i]);
        tile[NoiseChannels * i + 1] = ToByte((light[i] - NoiseLightMinimum) / NoiseLightRange);
    }
    return tile;
}

} // namespace softsmoke
} // namespace cse
