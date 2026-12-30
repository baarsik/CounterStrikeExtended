// The fog of a server: its values, their limits, and the line that brings them to our clients.
// Shared by the engine, the client library and the csextended module: standard library only.
#pragma once

#include <array>
#include <string>
#include <string_view>

namespace cse::fog {

enum class Kind { Matched = 1, Free = 2 };

struct Range {
    int lowest;
    int highest;
};

inline constexpr Range kColorRange{0, 255};
// Densities are sent in millionths.
inline constexpr int kDensityScale = 1000000;
inline constexpr Range kMatchedDensityRange{0, 10000};
inline constexpr Range kFreeDensityRange{0, 1000};
inline constexpr int kMatchedDensity = 500;
inline constexpr int kFreeDensity = 400;
inline constexpr Range kLightRange{0, 20};
inline constexpr Range kSkyColorRange{0, 100};
inline constexpr Range kSkyBrightnessRange{0, 35};
inline constexpr Range kTintRange{0, 100};
inline constexpr Range kBaseRange{-4096, 4096};
inline constexpr Range kFalloffRange{0, 4096};
inline constexpr Range kSunRange{0, 400};
inline constexpr Range kSunYawRange{-360, 360};
inline constexpr Range kSunPitchRange{-90, 90};

// Whole numbers, as they are sent.
struct Fog {
    // The player cannot turn the fog off.
    bool locked = false;
    Kind kind = Kind::Matched;
    std::array<int, 3> color{200, 190, 170};
    int density = kMatchedDensity;

    // Matched fog only, in percent.
    int light = 15;
    int skyColor = 90;
    int skyBrightness = 15;
    int tint = 100;

    // Free fog only: a height, a distance and a percentage.
    int base = 0;
    int falloff = 500;
    int sun = 300;

    // Without an angle the map's own sun counts. In degrees, the way the light travels: pitch -90 is straight down.
    bool hasSunAngle = false;
    int sunYaw = 0;
    int sunPitch = 0;
};

constexpr bool Contains(const Range& range, int value) {
    return value >= range.lowest && value <= range.highest;
}

constexpr Range DensityRange(Kind kind) {
    return kind == Kind::Free ? kFreeDensityRange : kMatchedDensityRange;
}

constexpr int DefaultDensity(Kind kind) {
    return kind == Kind::Free ? kFreeDensity : kMatchedDensity;
}

// Empty when a value is outside its limits.
std::string WriteFogLine(const Fog& fog);

// Accepts only what WriteFogLine writes. Otherwise returns false and leaves the fog as it was.
bool ParseFogLine(std::string_view line, Fog& fog);

// The game's own fog.
struct FlatFog {
    std::array<int, 3> color;
    float density;
};

// What players without the feature see. Free fog gets replacement values that hide about as much.
FlatFog ToFlatFog(const Fog& fog);

// The depth of the grid that free fog is drawn from: kFogGridDepth in shared/volumetric_fog.h of the shaders.
inline constexpr double kFreeFogDepth = 4096.0;

// Share of a point's light that gets through, 0 to 1. Uses the depth along forward for matched and flat fog and the
// true distance for free fog, which adds nothing behind kFreeFogDepth. drawnAsFree is false for clients that draw the
// flat replacement. forward has length 1.
float VisibleShare(const Fog& fog, bool drawnAsFree, const float (&eye)[3], const float (&forward)[3],
    const float (&point)[3]);

} // namespace cse::fog
