#include "gamma.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace {

using byte = unsigned char;

struct Variable {
    float value;
};

Variable v_gamma;
Variable v_brightness;
// Counter-Strike does not let players change these two.
Variable v_lightgamma = {2.5f};
Variable v_texgamma = {2.0f};
byte texgammatable[256];
int lightgammatable[1024];
int lineargammatable[1024];
int screengammatable[1024];

#include "gamma.inc"

// Between the values of a table, so that steps of the map's light do not count here.
template <typename Value, std::size_t Size>
double Read(const Value (&table)[Size], double place) {
    const double inside = std::clamp(place, 0.0, static_cast<double>(Size - 1));
    const std::size_t first = std::min(static_cast<std::size_t>(inside), Size - 2);
    const double share = inside - static_cast<double>(first);
    return (table[first] * (1.0 - share) + table[first + 1] * share) / static_cast<double>(Size - 1);
}

} // namespace

namespace occlusion_test {

void SetGamma(float gamma, float brightness) {
    v_gamma.value = gamma;
    v_brightness.value = brightness;
    BuildGammaTable(gamma);
}

double TextureLevel(double texture) {
    return Read(texgammatable, texture * static_cast<double>(std::size(texgammatable) - 1));
}

double LightLevel(double stored) {
    // As R_BuildLightMap does with a light that does not flicker.
    constexpr double Scale = 338.0 * 264.0 / 16384.0;
    return Read(lightgammatable, stored * Scale);
}

} // namespace occlusion_test
