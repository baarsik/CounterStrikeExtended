#pragma once

// The engine's own gamma tables and light of a surface, for tests without a game.

#include <cstdint>
#include <vector>

namespace light_test {

constexpr int TextureValues = 256;
constexpr int LightValues = 1024;
constexpr int LuxelSpacing = 16;  // Units between two luxels.
constexpr int NormalStyle = 264;  // Brightness of a light that does not flicker.
constexpr int NormalScale = 338;  // How R_BuildLightMap scales all light when it draws without its own shaders.

// Values of the console variables gamma and brightness.
struct GammaSetting {
    float gamma;
    float brightness;
};

// The limits of the game and usual values between them.
constexpr GammaSetting GammaSettings[] = {{1.8f, 0.0f}, {2.2f, 0.0f}, {2.2f, 1.0f}, {3.0f, 1.0f}, {3.0f, 2.0f}};
constexpr GammaSetting NormalGamma = GammaSettings[1];

struct Color {
    std::uint8_t red;
    std::uint8_t green;
    std::uint8_t blue;
};

struct MovingLight {
    float origin[3]; // The surface lies at z = 0 and its first luxel at x = y = 0.
    float radius;
    Color color;
};

struct Surface {
    int width; // In luxels.
    int height;
    std::vector<int> styles;    // Brightness of each light style.
    std::vector<Color> light;   // width x height luxels for each style, as in the map file.
    std::vector<MovingLight> movingLights;
};

void SetGamma(const GammaSetting& setting);
const std::uint8_t* TextureTable();
const int* LightTable();

// Writes four bytes for each luxel, as R_BuildLightMap does for a light page.
void BuildLightmap(const Surface& surface, std::uint8_t* pixels, int stride);

// They stay in force until they are set again.
void SetFullBright(bool enabled);
void SetLightInAlpha(bool enabled);
void SetFilter(bool enabled, float red = 0.0f, float green = 0.0f, float blue = 0.0f, float brightness = 0.0f);

} // namespace light_test
