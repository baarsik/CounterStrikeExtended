// The engine's gamma tables and light pages against values recorded before smooth light existed.

#include "check.h"
#include "engine_light.h"
#include "recorded_light.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

namespace {

using namespace light_test;
using smoke_test::Checks;

constexpr int PixelBytes = 4;
constexpr int SparePixels = 3; // Between the end of a row and the next row.
constexpr std::uint8_t Untouched = 0xcd;
constexpr int ColorBytes = 3; // Of a pixel, without alpha.
constexpr int AllGreysWidth = 16;

constexpr int MixedWidth = 5;
constexpr int MixedHeight = 4;

// Two light styles, one of them weaker than usual, and two moving lights, one of them behind the surface.
Surface MixedSurface() {
    constexpr int Styles = 2;
    constexpr int WeakStyle = 150;
    Surface surface = {MixedWidth, MixedHeight, {NormalStyle, WeakStyle}, {},
        {{{20.0f, 30.0f, 10.0f}, 60.0f, {200, 40, 90}}, {{70.0f, 5.0f, -40.0f}, 50.0f, {10, 255, 60}}}};
    for (int luxel = 0; luxel < Styles * MixedWidth * MixedHeight; ++luxel) {
        surface.light.push_back({std::uint8_t(luxel * 2), std::uint8_t(60 - luxel), std::uint8_t(luxel * 37 % 90)});
    }
    return surface;
}

struct Pixels {
    std::vector<std::uint8_t> bytes;
    int stride;

    const std::uint8_t* At(int x, int y) const {
        return bytes.data() + y * stride + x * PixelBytes;
    }
};

Pixels Build(Checks& checks, const Surface& surface) {
    Pixels pixels;
    pixels.stride = (surface.width + SparePixels) * PixelBytes;
    pixels.bytes.assign(static_cast<std::size_t>(surface.height) * pixels.stride, Untouched);
    BuildLightmap(surface, pixels.bytes.data(), pixels.stride);
    bool untouched = true;
    for (int y = 0; y < surface.height; ++y) {
        const std::uint8_t* end = pixels.At(surface.width, y);
        untouched &= std::all_of(end, end + SparePixels * PixelBytes, [](int byte) { return byte == Untouched; });
    }
    checks.True("nothing written beside the surface", untouched);
    return pixels;
}

std::string Name(const GammaSetting& setting) {
    char text[64];
    std::snprintf(text, sizeof(text), "gamma %.1f, brightness %.0f", setting.gamma, setting.brightness);
    return text;
}

template <class Now, class Recorded>
void Compare(Checks& checks, const std::string& what, const Now* now, const Recorded* recorded, int count) {
    int different = 0;
    for (int index = 0; index < count; ++index) {
        if (now[index] != recorded[index]) {
            if (different == 0) {
                std::printf("     entry %d is %d, recorded %d\n", index, int(now[index]), int(recorded[index]));
            }
            ++different;
        }
    }
    checks.AtMost(what + ", different entries", different, 0);
}

void GammaTables(Checks& checks) {
    for (std::size_t index = 0; index < std::size(GammaSettings); ++index) {
        SetGamma(GammaSettings[index]);
        const std::string name = Name(GammaSettings[index]);
        Compare(checks, name + ", textures", TextureTable(), RecordedGamma[index].textures, TextureValues);
        Compare(checks, name + ", light", LightTable(), RecordedGamma[index].light, LightValues);
    }
}

// Each value that a map can store, in another order for each color.
void LightBytes(Checks& checks) {
    Surface surface = {AllGreysWidth, StoredValues / AllGreysWidth, {NormalStyle}, {}, {}};
    for (int value = 0; value < StoredValues; ++value) {
        surface.light.push_back(
            {std::uint8_t(value), std::uint8_t(StoredValues - 1 - value), std::uint8_t(value ^ 85)});
    }
    for (std::size_t index = 0; index < std::size(GammaSettings); ++index) {
        SetGamma(GammaSettings[index]);
        const Pixels pixels = Build(checks, surface);
        const std::uint8_t* recorded = RecordedGamma[index].bytes;
        std::vector<int> now;
        std::vector<int> expected;
        for (int value = 0; value < StoredValues; ++value) {
            const std::uint8_t* pixel = pixels.At(value % AllGreysWidth, value / AllGreysWidth);
            now.insert(now.end(), pixel, pixel + PixelBytes);
            const Color& stored = surface.light[value];
            expected.insert(expected.end(), {recorded[stored.red], recorded[stored.green], recorded[stored.blue], 255});
        }
        Compare(checks, Name(GammaSettings[index]), now.data(), expected.data(), static_cast<int>(now.size()));
    }
}

// Two light styles and two moving lights on one surface.
void LightSources(Checks& checks) {
    SetGamma(NormalGamma);
    const Pixels pixels = Build(checks, MixedSurface());
    std::vector<int> now;
    bool opaque = true;
    for (int y = 0; y < MixedHeight; ++y) {
        for (int x = 0; x < MixedWidth; ++x) {
            now.insert(now.end(), pixels.At(x, y), pixels.At(x, y) + ColorBytes);
            opaque &= pixels.At(x, y)[ColorBytes] == 255;
        }
    }
    checks.True("opaque", opaque);
    Compare(checks, "styles and moving lights", now.data(), RecordedMixed, static_cast<int>(now.size()));
}

void WholeLight(Checks& checks) {
    SetGamma(NormalGamma);
    const auto everywhere = [&](const std::string& what, const std::vector<int>& expected) {
        const Pixels pixels = Build(checks, MixedSurface());
        bool same = true;
        for (int y = 0; y < MixedHeight; ++y) {
            for (int x = 0; x < MixedWidth; ++x) {
                same &= std::equal(expected.begin(), expected.end(), pixels.At(x, y));
            }
        }
        const std::uint8_t* first = pixels.At(0, 0);
        std::printf("     %s: %d %d %d %d\n", what.c_str(), first[0], first[1], first[2], first[3]);
        checks.True(what, same);
    };
    SetFullBright(true);
    everywhere("full brightness", {255, 255, 255, 255});
    SetFullBright(false);
    SetFilter(true, 0.5f, 0.25f, 1.0f, 0.5f);
    everywhere("color filter", {72, 32, 158, 255});
    SetFilter(false);

    // gl_monolights keeps the light in alpha, and the darker it is the higher.
    const Pixels colors = Build(checks, MixedSurface());
    SetLightInAlpha(true);
    const Pixels alpha = Build(checks, MixedSurface());
    SetLightInAlpha(false);
    bool same = true;
    for (int y = 0; y < MixedHeight; ++y) {
        for (int x = 0; x < MixedWidth; ++x) {
            const std::uint8_t* color = colors.At(x, y);
            const int grey = (76 * color[0] + 149 * color[1] + 29 * color[2]) >> 8;
            const std::uint8_t expected[] = {255, 255, 255, std::uint8_t(255 - grey)};
            same &= std::equal(std::begin(expected), std::end(expected), alpha.At(x, y));
        }
    }
    checks.True("light in alpha", same);
}

} // namespace

int main(int argumentCount, char** arguments) {
    return smoke_test::RunCase(argumentCount, arguments, {
        {"gamma-tables", GammaTables},
        {"light-bytes", LightBytes},
        {"light-sources", LightSources},
        {"whole-light", WholeLight},
    });
}
