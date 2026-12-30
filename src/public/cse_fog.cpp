#include "cse_fog.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <system_error>
#include <vector>

namespace cse::fog {
namespace {
// What flat fog needs to hide about as much as free fog: 1.5 times the density and 0.6 times the color.
constexpr double kFlatDensityScale = 1.5;
constexpr int kFlatColorNumerator = 6;
constexpr int kFlatColorDenominator = 10;

struct Field {
    int Fog::*member;
    Range range;
};

// In the order of the line, after the density.
constexpr Field kMatchedFields[] = {
    {&Fog::light, kLightRange},
    {&Fog::skyColor, kSkyColorRange},
    {&Fog::skyBrightness, kSkyBrightnessRange},
    {&Fog::tint, kTintRange},
};
constexpr Field kFreeFields[] = {
    {&Fog::base, kBaseRange},
    {&Fog::falloff, kFalloffRange},
    {&Fog::sun, kSunRange},
};
constexpr Field kSunAngleFields[] = {
    {&Fog::sunYaw, kSunYawRange},
    {&Fog::sunPitch, kSunPitchRange},
};

struct Value {
    int* number;
    Range range;
};

template <std::size_t Count>
void AddFields(Fog& fog, const Field (&fields)[Count], std::vector<Value>& values) {
    for (const Field& field : fields) {
        values.push_back({&(fog.*field.member), field.range});
    }
}

// Every number of the line after locked and kind.
std::vector<Value> LineValues(Fog& fog) {
    std::vector<Value> values;
    for (int& channel : fog.color) {
        values.push_back({&channel, kColorRange});
    }
    values.push_back({&fog.density, DensityRange(fog.kind)});
    if (fog.kind == Kind::Free) {
        AddFields(fog, kFreeFields, values);
    } else {
        AddFields(fog, kMatchedFields, values);
    }
    if (fog.hasSunAngle) {
        AddFields(fog, kSunAngleFields, values);
    }
    return values;
}

// Reads a number exactly as it is written: no plus sign, no zeros in front.
bool ParseWhole(std::string_view text, const Range& range, int& number) {
    const char* const end = text.data() + text.size();
    const std::from_chars_result result = std::from_chars(text.data(), end, number);
    return result.ec == std::errc() && result.ptr == end && std::to_string(number) == text &&
           Contains(range, number);
}

std::vector<std::string_view> SplitWords(std::string_view line) {
    std::vector<std::string_view> words;
    while (true) {
        const std::size_t space = line.find(' ');
        words.push_back(line.substr(0, space));
        if (space == std::string_view::npos) {
            return words;
        }
        line.remove_prefix(space + 1);
    }
}

// Mean of exp(-x) for x from 0 to span.
double MeanFalloff(double span) {
    return span > 0.0 ? -std::expm1(-span) / span : 1.0;
}

// Density of free fog between two heights over the base, as a share of the density at the base.
double MeanFreeDensity(double from, double to, double falloff) {
    const double low = std::min(from, to);
    const double high = std::max(from, to);
    if (falloff <= 0.0 || high <= 0.0) {
        return 1.0;
    }
    const double lowAboveBase = std::max(low, 0.0);
    const double spanAboveBase = high - lowAboveBase;
    const double above = std::exp(-lowAboveBase / falloff) * MeanFalloff(spanAboveBase / falloff);
    if (low >= 0.0) {
        return above;
    }
    return (spanAboveBase * above - low) / (high - low);
}
} // namespace

std::string WriteFogLine(const Fog& fog) {
    if (fog.kind != Kind::Matched && fog.kind != Kind::Free) {
        return {};
    }
    std::string line = fog.locked ? "1 " : "0 ";
    line += std::to_string(static_cast<int>(fog.kind));
    Fog copy = fog;
    for (const Value& value : LineValues(copy)) {
        if (!Contains(value.range, *value.number)) {
            return {};
        }
        line.append(1, ' ').append(std::to_string(*value.number));
    }
    return line;
}

bool ParseFogLine(std::string_view line, Fog& fog) {
    constexpr Range kLockedRange{0, 1};
    constexpr Range kKindRange{static_cast<int>(Kind::Matched), static_cast<int>(Kind::Free)};
    constexpr std::size_t kFirstValue = 2;
    const std::vector<std::string_view> words = SplitWords(line);
    int locked = 0;
    int kind = 0;
    if (words.size() < kFirstValue || !ParseWhole(words[0], kLockedRange, locked) ||
        !ParseWhole(words[1], kKindRange, kind)) {
        return false;
    }

    Fog parsed;
    parsed.locked = locked != 0;
    parsed.kind = static_cast<Kind>(kind);
    std::vector<Value> values = LineValues(parsed);
    const std::size_t count = words.size() - kFirstValue;
    if (count == values.size() + std::size(kSunAngleFields)) {
        parsed.hasSunAngle = true;
        values = LineValues(parsed);
    }
    if (count != values.size()) {
        return false;
    }
    for (std::size_t index = 0; index < count; ++index) {
        if (!ParseWhole(words[kFirstValue + index], values[index].range, *values[index].number)) {
            return false;
        }
    }
    fog = parsed;
    return true;
}

FlatFog ToFlatFog(const Fog& fog) {
    FlatFog flat{fog.color, 0.0f};
    double density = static_cast<double>(fog.density) / kDensityScale;
    if (fog.kind == Kind::Free) {
        density *= kFlatDensityScale;
        for (int& channel : flat.color) {
            channel = (channel * kFlatColorNumerator + kFlatColorDenominator / 2) / kFlatColorDenominator;
        }
    }
    flat.density = static_cast<float>(density);
    return flat;
}

float VisibleShare(const Fog& fog, bool drawnAsFree, const float (&eye)[3], const float (&forward)[3],
    const float (&point)[3]) {
    double depth = 0.0;
    double distanceSquared = 0.0;
    for (int axis = 0; axis < 3; ++axis) {
        const double offset = static_cast<double>(point[axis]) - eye[axis];
        depth += offset * forward[axis];
        distanceSquared += offset * offset;
    }
    if (fog.kind == Kind::Free && drawnAsFree) {
        constexpr int kUp = 2;
        const double density = static_cast<double>(fog.density) / kDensityScale;
        // The part of the way to the point that has fog in the picture.
        const double part = depth > kFreeFogDepth ? kFreeFogDepth / depth : 1.0;
        const double eyeHeight = static_cast<double>(eye[kUp]) - fog.base;
        const double climb = static_cast<double>(point[kUp]) - eye[kUp];
        const double share = MeanFreeDensity(eyeHeight, eyeHeight + climb * part, fog.falloff);
        return static_cast<float>(std::exp(-density * share * std::sqrt(distanceSquared) * part));
    }
    // Nothing behind the eye is hidden.
    const double thickness = ToFlatFog(fog).density * std::max(depth, 0.0);
    return static_cast<float>(std::exp(-thickness * thickness));
}

} // namespace cse::fog
