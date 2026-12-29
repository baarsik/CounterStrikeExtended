#include "cse_fog.h"

#include <algorithm>
#include <charconv>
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

} // namespace cse::fog
