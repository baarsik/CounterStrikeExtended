#include "smooth_light_page.h"

#include <algorithm>

namespace cse {
namespace smoothlight {
namespace {

// Light is counted in halves of a step of the light table, 0 to 2040. The lightmaps cut a table value to 8 bits, which
// takes away 1.5 steps on average. The same is taken away here, so that the average brightness stays.
constexpr int UnitsPerStep = 2;
constexpr int CutUnits = 3;
constexpr int FullLight = 255 * 4 * UnitsPerStep;

// Along each axis a texel takes three parts from its own luxel and one part from the next luxel on its side.
constexpr int OwnParts = 3;
constexpr int AllParts = (OwnParts + 1) * (OwnParts + 1);
constexpr int FullSum = FullLight * AllParts;

// The luxels with one more on each side. A single row or column needs the most room.
constexpr int MostBorderedLuxels = (MostLuxels + 2) * (1 + 2);

struct PackedFormat {
    int bits; // Of each color.
    std::uint32_t opaque;
};

constexpr PackedFormat Packed(PageFormat format) {
    return format == PageFormat::RGB10A2 ? PackedFormat{10, 3u << 30} : PackedFormat{8, 255u << 24};
}

// Continues the light in a straight line past both ends of a row or column of count values. A single value is repeated.
void ExtendLine(int* first, int count, int step) {
    int* last = first + (count - 1) * step;
    const int before = count > 1 ? 2 * first[0] - first[step] : first[0];
    const int after = count > 1 ? 2 * last[0] - last[-step] : last[0];
    first[-step] = before;
    last[step] = after;
}

int Texel(int sum, int fullTexel) {
    return (std::clamp(sum, 0, FullSum) * fullTexel + FullSum / 2) / FullSum;
}

} // namespace

void WriteBlock(const Luxel* luxels, int width, int height, PageFormat format, std::uint32_t* texels, int stride) {
    const PackedFormat packed = Packed(format);
    const int fullTexel = (1 << packed.bits) - 1;
    const int lightStride = width + 2;
    int light[MostBorderedLuxels];
    int* const firstLuxel = light + lightStride + 1;
    int mixed[MostLuxels + 2]; // One row of luxels, mixed with the row beside it.
    int* const mixedLuxel = mixed + 1;

    for (int y = 0; y < height * TexelsPerLuxel; ++y) {
        std::fill_n(texels + y * stride, width * TexelsPerLuxel, packed.opaque);
    }
    for (int channel = 0; channel < ColorChannels; ++channel) {
        for (int y = 0; y < height; ++y) {
            int* row = firstLuxel + y * lightStride;
            for (int x = 0; x < width; ++x) {
                const int value = luxels[y * width + x].color[channel];
                row[x] = std::clamp(value * UnitsPerStep - CutUnits, 0, FullLight);
            }
            ExtendLine(row, width, 1);
        }
        for (int x = -1; x <= width; ++x) {
            ExtendLine(firstLuxel + x, height, lightStride);
        }

        const int shift = channel * packed.bits;
        for (int y = 0; y < height * TexelsPerLuxel; ++y) {
            const int* own = firstLuxel + y / TexelsPerLuxel * lightStride;
            const int* beside = y % TexelsPerLuxel == 0 ? own - lightStride : own + lightStride;
            for (int x = -1; x <= width; ++x) {
                mixedLuxel[x] = OwnParts * own[x] + beside[x];
            }
            std::uint32_t* row = texels + y * stride;
            for (int x = 0; x < width; ++x) {
                const int middle = OwnParts * mixedLuxel[x];
                const std::uint32_t left = Texel(middle + mixedLuxel[x - 1], fullTexel);
                const std::uint32_t right = Texel(middle + mixedLuxel[x + 1], fullTexel);
                row[TexelsPerLuxel * x] |= left << shift;
                row[TexelsPerLuxel * x + 1] |= right << shift;
            }
        }
    }
}

} // namespace smoothlight
} // namespace cse
