// The page writer against the reference, and how surfaces look when a picture reads the pages.

#include "check.h"
#include "engine_light.h"
#include "random.h"
#include "recorded_light.h"
#include "reference.h"
#include "smooth_light_page.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace light_test;
using cse::smoothlight::ColorChannels;
using cse::smoothlight::Luxel;
using cse::smoothlight::MostLuxels;
using cse::smoothlight::PageFormat;
using cse::smoothlight::TexelsPerLuxel;
using smoke_test::Checks;
using smoke_test::Random;

constexpr int LargestLightValue = LightValues - 1;
constexpr int LongestSide = 18;
constexpr int Around = 3; // Texels of other surfaces on each side of a block.

struct Format {
    PageFormat format;
    const char* name;
    double full; // Largest value of a color.
    int alphaShift;
};

constexpr Format Formats[] = {{PageFormat::RGBA8, "8 bits", 255.0, 24}, {PageFormat::RGB10A2, "10 bits", 1023.0, 30}};

struct Size {
    int width;
    int height;
};

// A page with one block in the middle. Everything else belongs to other surfaces.
struct Page {
    Page(Size luxels, Random& random)
        : size(luxels), stride(luxels.width * TexelsPerLuxel + 2 * Around),
          rows(luxels.height * TexelsPerLuxel + 2 * Around) {
        for (int texel = 0; texel < stride * rows; ++texel) {
            texels.push_back(static_cast<std::uint32_t>(random.Next()));
        }
    }

    void Write(const std::vector<Luxel>& luxels, PageFormat format) {
        WriteBordered(WithoutNeighbors(luxels, size.width, size.height), format);
    }

    void WriteBordered(const std::vector<Luxel>& bordered, PageFormat format) {
        cse::smoothlight::WriteBlock(bordered.data(), size.width, size.height, format, First(), stride);
    }

    std::uint32_t* First() {
        return texels.data() + Around * stride + Around;
    }

    Image Block(PageFormat format, int channel) {
        return ReadPage(First(), stride, size.width * TexelsPerLuxel, size.height * TexelsPerLuxel, format, channel);
    }

    bool IsInside(int texel) const {
        const int x = texel % stride;
        const int y = texel / stride;
        return x >= Around && x < stride - Around && y >= Around && y < rows - Around;
    }

    Size size;
    int stride;
    int rows;
    std::vector<std::uint32_t> texels;
};

std::vector<Luxel> RandomLuxels(Size size, Random& random, int low, int high) {
    std::vector<Luxel> luxels(static_cast<std::size_t>(size.width) * size.height);
    for (Luxel& luxel : luxels) {
        for (std::uint16_t& color : luxel.color) {
            color = static_cast<std::uint16_t>(low + random.Below(high - low + 1));
        }
    }
    return luxels;
}

// Only full light and darkness, where straight lines past the edge leave the range the farthest.
std::vector<Luxel> HardLuxels(Size size, Random& random) {
    std::vector<Luxel> luxels = RandomLuxels(size, random, 0, 1);
    for (Luxel& luxel : luxels) {
        for (std::uint16_t& color : luxel.color) {
            color = static_cast<std::uint16_t>(color * LargestLightValue);
        }
    }
    return luxels;
}

Image LightOf(const std::vector<Luxel>& luxels, Size size, int channel) {
    Image light = {size.width, size.height, {}};
    for (const Luxel& luxel : luxels) {
        light.values.push_back(Light(luxel.color[channel]));
    }
    return light;
}

// Every size up to 18 x 18, and the longest surfaces that the engine accepts.
std::vector<Size> Sizes() {
    std::vector<Size> sizes = {{MostLuxels, 1}, {1, MostLuxels}, {MostLuxels / 2, 2}, {2, MostLuxels / 2}, {100, 3}};
    for (int height = 1; height <= LongestSide; ++height) {
        for (int width = 1; width <= LongestSide; ++width) {
            sizes.push_back({width, height});
        }
    }
    return sizes;
}

void Writer(Checks& checks) {
    constexpr double RoundingRoom = 1e-9; // Of the reference.
    Random random(1);
    for (const Format& format : Formats) {
        double worst = 0.0;
        bool opaque = true;
        bool othersUntouched = true;
        for (const Size size : Sizes()) {
            for (const auto& luxels : {RandomLuxels(size, random, 0, LargestLightValue), HardLuxels(size, random)}) {
                Page page(size, random);
                const std::vector<std::uint32_t> before = page.texels;
                page.Write(luxels, format.format);
                for (int channel = 0; channel < ColorChannels; ++channel) {
                    const Image block = page.Block(format.format, channel);
                    const Image expected = ReferenceBlock(LightOf(luxels, size, channel));
                    for (std::size_t texel = 0; texel < block.values.size(); ++texel) {
                        const double error = std::abs(block.values[texel] - expected.values[texel]);
                        worst = std::max(worst, error * format.full);
                    }
                }
                const std::uint32_t fullAlpha = ~0u >> format.alphaShift;
                for (int texel = 0; texel < static_cast<int>(before.size()); ++texel) {
                    if (page.IsInside(texel)) {
                        opaque &= page.texels[texel] >> format.alphaShift == fullAlpha;
                    } else {
                        othersUntouched &= page.texels[texel] == before[texel];
                    }
                }
            }
        }
        const std::string name = format.name;
        checks.AtMost(name + ", difference from the reference in steps of the page", worst, 0.5 + RoundingRoom);
        checks.True(name + ", opaque", opaque);
        checks.True(name + ", texels of other surfaces stay", othersUntouched);
    }
}

// The luxels with others around them, of which the given share is known.
std::vector<Luxel> WithNeighbors(const std::vector<Luxel>& luxels, Size size, double knownShare, Random& random) {
    std::vector<Luxel> bordered = WithoutNeighbors(luxels, size.width, size.height);
    const std::vector<Luxel> others = RandomLuxels({size.width + 2, size.height + 2}, random, 0, LargestLightValue);
    for (std::size_t luxel = 0; luxel < bordered.size(); ++luxel) {
        const bool isOutside = bordered[luxel].color[0] == cse::smoothlight::UnknownLight;
        if (isOutside && random.Between(0.0, 1.0) < knownShare) {
            bordered[luxel] = others[luxel];
        }
    }
    return bordered;
}

Image AroundOf(const std::vector<Luxel>& bordered, Size size, int channel) {
    Image around = {size.width + 2, size.height + 2, {}};
    for (const Luxel& luxel : bordered) {
        const bool isKnown = luxel.color[channel] != cse::smoothlight::UnknownLight;
        around.values.push_back(isKnown ? Light(luxel.color[channel]) : std::numeric_limits<double>::quiet_NaN());
    }
    return around;
}

// The light of other surfaces around a block goes into its outer texels, wherever it is known.
void Neighbors(Checks& checks) {
    constexpr double RoundingRoom = 1e-9; // Of the reference.
    Random random(6);
    for (const Format& format : Formats) {
        for (const double knownShare : {1.0, 0.7, 0.2}) {
            double worst = 0.0;
            for (const Size size : Sizes()) {
                for (const auto& luxels :
                    {RandomLuxels(size, random, 0, LargestLightValue), HardLuxels(size, random)}) {
                    const std::vector<Luxel> bordered = WithNeighbors(luxels, size, knownShare, random);
                    Page page(size, random);
                    page.WriteBordered(bordered, format.format);
                    for (int channel = 0; channel < ColorChannels; ++channel) {
                        const Image block = page.Block(format.format, channel);
                        const Image around = AroundOf(bordered, size, channel);
                        const Image expected = ReferenceBlock(LightOf(luxels, size, channel), &around);
                        for (std::size_t texel = 0; texel < block.values.size(); ++texel) {
                            const double error = std::abs(block.values[texel] - expected.values[texel]);
                            worst = std::max(worst, error * format.full);
                        }
                    }
                }
            }
            char name[64];
            std::snprintf(name, sizeof(name), "%s, %.0f %% of the neighbors known", format.name, knownShare * 100.0);
            checks.AtMost(std::string(name) + ", difference from the reference in steps of the page", worst,
                0.5 + RoundingRoom);
        }
    }
}

// Two pieces of one wall that know each other's light have the same light on their shared edge, whatever it is.
void SharedEdge(Checks& checks) {
    constexpr int Walls = 300;
    constexpr int PlacesPerLuxel = 5;
    Random random(7);
    double worstTexel = 0.0;
    double worstLow = 0.0;
    double worstHigh = 0.0;
    double worstAlone = 0.0;
    for (int number = 0; number < Walls; ++number) {
        // The pieces share the column of luxels on their edge. A luxel of the wall lies around both of them.
        const Size left = {2 + random.Below(LongestSide - 1), 1 + random.Below(LongestSide)};
        const Size right = {2 + random.Below(LongestSide - 1), left.height};
        const Size wall = {left.width + right.width + 1, left.height + 2};
        const std::vector<Luxel> light = HardLuxels(wall, random);
        const auto part = [&](Size size, int firstColumn) {
            std::vector<Luxel> bordered;
            for (int y = 0; y < size.height + 2; ++y) {
                const auto row = light.begin() + static_cast<std::ptrdiff_t>(y) * wall.width + firstColumn;
                bordered.insert(bordered.end(), row, row + size.width + 2);
            }
            return bordered;
        };
        const auto inside = [](const std::vector<Luxel>& bordered, Size size) {
            std::vector<Luxel> luxels;
            for (int y = 1; y <= size.height; ++y) {
                const auto row = bordered.begin() + static_cast<std::ptrdiff_t>(y) * (size.width + 2) + 1;
                luxels.insert(luxels.end(), row, row + size.width);
            }
            return luxels;
        };
        const std::vector<Luxel> leftLight = part(left, 0);
        const std::vector<Luxel> rightLight = part(right, left.width - 1);
        Page leftPage(left, random);
        Page rightPage(right, random);
        const auto compare = [&](double& low, double& high) {
            const Image leftBlock = leftPage.Block(PageFormat::RGB10A2, 0);
            const Image rightBlock = rightPage.Block(PageFormat::RGB10A2, 0);
            for (int place = 0; place <= (left.height - 1) * PlacesPerLuxel; ++place) {
                const double t = static_cast<double>(place) / PlacesPerLuxel;
                const double edge = left.width - 1;
                low = std::max(low, std::abs(ReadLow(leftBlock, edge, t) - ReadLow(rightBlock, 0.0, t)));
                high = std::max(high, std::abs(ReadHigh(leftBlock, edge, t) - ReadHigh(rightBlock, 0.0, t)));
            }
            return std::pair(leftBlock, rightBlock);
        };
        leftPage.WriteBordered(leftLight, PageFormat::RGB10A2);
        rightPage.WriteBordered(rightLight, PageFormat::RGB10A2);
        const auto [leftBlock, rightBlock] = compare(worstLow, worstHigh);
        for (int y = 0; y < leftBlock.height; ++y) {
            for (int side = 0; side < TexelsPerLuxel; ++side) {
                const int column = leftBlock.width - TexelsPerLuxel + side;
                worstTexel = std::max(worstTexel, std::abs(leftBlock.At(column, y) - rightBlock.At(side, y)));
            }
        }
        double unused = 0.0;
        leftPage.Write(inside(leftLight, left), PageFormat::RGB10A2);
        rightPage.Write(inside(rightLight, right), PageFormat::RGB10A2);
        compare(unused, worstAlone);
    }
    constexpr double Levels = 255.0;
    checks.AtMost("difference between the texels that both have", worstTexel, 0.0);
    checks.AtMost("Low: step on the edge in levels", worstLow * Levels, 1e-9);
    checks.AtMost("High: step on the edge in levels", worstHigh * Levels, 1e-9);
    checks.AtLeast("High: step without the light of the other piece", worstAlone * Levels, 10.0);
}

// A surface with the same light everywhere looks as before, for each value of a map file.
void EvenLight(Checks& checks) {
    constexpr Size EvenSize = {5, 4};
    constexpr double Levels = 255.0;
    Random random(2);
    for (std::size_t setting = 0; setting < std::size(GammaSettings); ++setting) {
        SetGamma(GammaSettings[setting]);
        for (const Format& format : Formats) {
            double worst = 0.0;
            double sum = 0.0;
            bool even = true;
            for (int stored = 0; stored < StoredValues; ++stored) {
                const std::uint16_t value = static_cast<std::uint16_t>(LightValue(stored));
                Page page(EvenSize, random);
                page.Write(std::vector<Luxel>(EvenSize.width * EvenSize.height, {{value, value, value}}),
                    format.format);
                for (int channel = 0; channel < ColorChannels; ++channel) {
                    const Image block = page.Block(format.format, channel);
                    even &= std::count(block.values.begin(), block.values.end(), block.values.front())
                        == static_cast<int>(block.values.size());
                    const double difference = block.values.front() * Levels - RecordedGamma[setting].bytes[stored];
                    worst = std::max(worst, std::abs(difference));
                    sum += difference;
                }
            }
            char name[64];
            std::snprintf(name, sizeof(name), "gamma %.1f, brightness %.0f, %s", GammaSettings[setting].gamma,
                GammaSettings[setting].brightness, format.name);
            // A page with 8 bits holds exactly the byte of a lightmap.
            const bool sameBytes = format.format == PageFormat::RGBA8;
            checks.True(std::string(name) + ", the same everywhere", even);
            checks.AtMost(std::string(name) + ", largest difference in levels", worst, sameBytes ? 0.0 : 0.51);
            checks.AtMost(std::string(name) + ", average difference in levels",
                std::abs(sum) / (StoredValues * ColorChannels), sameBytes ? 0.0 : 0.03);
        }
    }
}

// Light that changes only across an edge has the value of the outer luxel there, and so has every corner.
void Edges(Checks& checks) {
    constexpr int Blocks = 200;
    // So far from darkness and full light that no straight line past the edge is cut off.
    constexpr int Low = 400;
    constexpr int High = 600;
    Random random(3);
    for (const Format& format : Formats) {
        double worst = 0.0;
        for (int number = 0; number < Blocks; ++number) {
            const Size size = {1 + random.Below(LongestSide), 1 + random.Below(LongestSide)};
            const auto check = [&](const std::vector<Luxel>& luxels, double s, double t) {
                Page page(size, random);
                page.Write(luxels, format.format);
                const Luxel& luxel = luxels[static_cast<int>(t) * size.width + static_cast<int>(s)];
                for (int channel = 0; channel < ColorChannels; ++channel) {
                    const Image block = page.Block(format.format, channel);
                    const double expected = Light(luxel.color[channel]);
                    worst = std::max(worst, std::abs(ReadLow(block, s, t) - expected) * format.full);
                    worst = std::max(worst, std::abs(ReadHigh(block, s, t) - expected) * format.full);
                }
            };
            const int right = size.width - 1;
            const int bottom = size.height - 1;
            const std::vector<Luxel> luxels = RandomLuxels(size, random, Low, High);
            check(luxels, 0, 0);
            check(luxels, right, 0);
            check(luxels, 0, bottom);
            check(luxels, right, bottom);
            std::vector<Luxel> rows = luxels;
            std::vector<Luxel> columns = luxels;
            for (int luxel = 0; luxel < size.width * size.height; ++luxel) {
                rows[luxel] = luxels[luxel / size.width * size.width];
                columns[luxel] = luxels[luxel % size.width];
            }
            const int s = random.Below(size.width);
            const int t = random.Below(size.height);
            check(rows, s, 0);
            check(rows, s, bottom);
            check(columns, 0, t);
            check(columns, right, t);
        }
        checks.AtMost(std::string(format.name) + ", difference at the edge in steps of the page", worst, 0.51);
    }
}

// Reading inside a surface never touches the texels around it.
void OtherSurfaces(Checks& checks) {
    constexpr int Blocks = 300;
    constexpr int Reads = 100;
    Random random(4);
    double worst = 0.0;
    for (int number = 0; number < Blocks; ++number) {
        const Size size = {1 + random.Below(LongestSide), 1 + random.Below(LongestSide)};
        const std::vector<Luxel> luxels = RandomLuxels(size, random, 0, LargestLightValue);
        Page page(size, random);
        page.Write(luxels, PageFormat::RGB10A2);
        const Image alone = page.Block(PageFormat::RGB10A2, 0);
        const Image whole = ReadPage(page.texels.data(), page.stride, page.stride, page.rows, PageFormat::RGB10A2, 0);
        constexpr double Moved = static_cast<double>(Around) / TexelsPerLuxel;
        for (int read = 0; read < Reads; ++read) {
            // Also the four edges themselves.
            const double s = std::clamp(random.Between(-1.0, size.width), 0.0, size.width - 1.0);
            const double t = std::clamp(random.Between(-1.0, size.height), 0.0, size.height - 1.0);
            worst = std::max(worst, std::abs(ReadLow(alone, s, t) - ReadLow(whole, s + Moved, t + Moved)));
            worst = std::max(worst, std::abs(ReadHigh(alone, s, t) - ReadHigh(whole, s + Moved, t + Moved)));
        }
    }
    checks.AtMost("influence of other surfaces", worst, 1e-12);
}

// Four reads give the smooth curve through the light, which has no creases.
void SmoothCurve(Checks& checks) {
    constexpr int Blocks = 300;
    constexpr int Reads = 100;
    // Light that is never cut off, not even past the edges.
    constexpr double Low = 0.3;
    constexpr double High = 0.7;
    Random random(5);
    double worst = 0.0;
    double worstWithNeighbors = 0.0;
    for (int number = 0; number < Blocks; ++number) {
        Image light = {1 + random.Below(LongestSide), 1 + random.Below(LongestSide), {}};
        for (int luxel = 0; luxel < light.width * light.height; ++luxel) {
            light.values.push_back(random.Between(Low, High));
        }
        Image around = {light.width + 2, light.height + 2, {}};
        for (int luxel = 0; luxel < around.width * around.height; ++luxel) {
            around.values.push_back(random.Between(Low, High));
        }
        const Image block = ReferenceBlock(light);
        const Image blockWithNeighbors = ReferenceBlock(light, &around);
        for (int read = 0; read < Reads; ++read) {
            const double s = random.Between(0.0, light.width - 1.0);
            const double t = random.Between(0.0, light.height - 1.0);
            worst = std::max(worst, std::abs(ReadHigh(block, s, t) - Spline(light, s, t)));
            worstWithNeighbors = std::max(worstWithNeighbors,
                std::abs(ReadHigh(blockWithNeighbors, s, t) - Spline(light, s, t, &around)));
        }
    }
    checks.AtMost("difference between four reads and the curve", worst, 1e-9);
    checks.AtMost("the same with light around the surface", worstWithNeighbors, 1e-9);
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"writer", Writer},
        {"neighbors", Neighbors},
        {"shared-edge", SharedEdge},
        {"even-light", EvenLight},
        {"edges", Edges},
        {"other-surfaces", OtherSurfaces},
        {"smooth-curve", SmoothCurve},
    });
}
