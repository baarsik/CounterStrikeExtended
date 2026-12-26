#pragma once

#include <algorithm>
#include <string>

namespace cse {
namespace ascii_text {

// Independent of the locale. Other characters, including UTF-8, stay as they are.
inline std::string Lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](char character) {
        return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
    });
    return text;
}

} // namespace ascii_text
} // namespace cse
