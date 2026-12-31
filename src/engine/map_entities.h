#pragma once

// Reads the entity text of a map. It knows nothing about the engine.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <string_view>

namespace cse {
namespace mapentities {

using Entity = std::map<std::string, std::string>;

// Splits the entity text of a map into its entities. Text that breaks off ends the list.
class EntityReader {
public:
    explicit EntityReader(std::string_view entities) : text(entities) {
    }

    bool Next(Entity& entity) {
        Token token;
        do {
            if (!ReadToken(token)) {
                return false;
            }
        } while (!token.IsMark('{'));

        entity.clear();
        while (true) {
            Token value;
            if (!ReadToken(token)) {
                return false;
            }
            if (token.IsMark('}')) {
                return true;
            }
            if (!ReadToken(value)) {
                return false;
            }
            if (value.IsMark('}')) {
                return true;
            }
            // Like the engine: spaces after a key do not count, and the last value of a key wins.
            token.text.erase(token.text.find_last_not_of(' ') + 1);
            entity[token.text] = value.text;
        }
    }

private:
    struct Token {
        std::string text;
        bool quoted = false;

        bool IsMark(char mark) const {
            return !quoted && text.size() == 1 && text[0] == mark;
        }
    };

    static bool IsSpace(char character) {
        return static_cast<unsigned char>(character) <= ' ';
    }

    static bool IsBrace(char character) {
        return character == '{' || character == '}';
    }

    void SkipSpaceAndComments() {
        while (position < text.size()) {
            if (IsSpace(text[position])) {
                ++position;
            } else if (text.substr(position, 2) == "//") {
                position = std::min(text.find('\n', position), text.size());
            } else {
                return;
            }
        }
    }

    bool ReadToken(Token& token) {
        SkipSpaceAndComments();
        if (position >= text.size()) {
            return false;
        }
        token.quoted = text[position] == '"';
        if (token.quoted) {
            const std::size_t first = position + 1;
            const std::size_t end = std::min(text.find('"', first), text.size());
            token.text = text.substr(first, end - first);
            position = end + 1;
            return true;
        }
        const std::size_t first = position;
        ++position;
        while (!IsBrace(text[first]) && position < text.size() && !IsSpace(text[position])
            && !IsBrace(text[position])) {
            ++position;
        }
        token.text = text.substr(first, position - first);
        return true;
    }

    std::string_view text;
    std::size_t position = 0;
};

inline std::string ValueOf(const Entity& entity, const char* key) {
    const auto found = entity.find(key);
    return found == entity.end() ? std::string() : found->second;
}

inline std::size_t SkipDigits(const std::string& text, std::size_t position) {
    return std::min(text.find_first_not_of("0123456789", position), text.size());
}

inline std::size_t SkipSign(const std::string& text, std::size_t position) {
    const bool sign = position < text.size() && (text[position] == '+' || text[position] == '-');
    return sign ? position + 1 : position;
}

// Where the number that begins at this place ends, or the place itself if none does.
inline std::size_t EndOfNumber(const std::string& text, std::size_t first) {
    const std::size_t whole = SkipSign(text, first);
    std::size_t end = SkipDigits(text, whole);
    std::size_t digits = end - whole;
    if (end < text.size() && text[end] == '.') {
        const std::size_t fraction = end + 1;
        end = SkipDigits(text, fraction);
        digits += end - fraction;
    }
    if (digits == 0) {
        return first;
    }
    if (end < text.size() && (text[end] == 'e' || text[end] == 'E')) {
        const std::size_t exponent = SkipSign(text, end + 1);
        const std::size_t exponentEnd = SkipDigits(text, exponent);
        if (exponentEnd > exponent) {
            end = exponentEnd;
        }
    }
    return end;
}

// Reads numbers until there are enough or something else follows. The rest keeps its value.
template <std::size_t Count>
std::size_t ReadNumbers(const std::string& text, double (&numbers)[Count]) {
    std::size_t count = 0;
    std::size_t position = 0;
    while (count < Count) {
        const std::size_t first = std::min(text.find_first_not_of(" \t\r\n\v\f", position), text.size());
        position = EndOfNumber(text, first);
        // The stream gets the number alone: some libraries refuse all of "45deg", others read 45.
        std::istringstream stream(text.substr(first, position - first));
        stream.imbue(std::locale::classic());
        double number = 0.0;
        if (!(stream >> number)) {
            break;
        }
        numbers[count] = number;
        ++count;
    }
    return count;
}

inline double ReadNumber(const std::string& text) {
    double number[1] = {};
    ReadNumbers(text, number);
    return number[0];
}

// The way of the sunlight ------------------------------------------------------

constexpr double DegreesToRadians = 3.14159265358979323846 / 180.0;
// Values of "angle" that mean straight up and straight down.
constexpr double AngleUp = -1.0;
constexpr double AngleDown = -2.0;

struct LightTravel {
    double x;
    double y;
    double z;
};

inline LightTravel TravelOf(double yaw, double pitch) {
    const double level = std::cos(pitch * DegreesToRadians);
    return {level * std::cos(yaw * DegreesToRadians), level * std::sin(yaw * DegreesToRadians),
        std::sin(pitch * DegreesToRadians)};
}

// The keys of the map's compiler, where 0 is the same as a missing key.
inline LightTravel TravelOf(const Entity& light) {
    double angles[3] = {};
    ReadNumbers(ValueOf(light, "angles"), angles);
    double yaw = ReadNumber(ValueOf(light, "angle"));
    double pitch = ReadNumber(ValueOf(light, "pitch"));
    if (pitch == 0.0) {
        pitch = angles[0];
    }
    if (yaw == AngleUp || yaw == AngleDown) {
        return {0.0, 0.0, std::sin(pitch * DegreesToRadians)};
    }
    if (yaw == 0.0) {
        yaw = angles[1];
    }
    return TravelOf(yaw, pitch);
}

} // namespace mapentities
} // namespace cse
