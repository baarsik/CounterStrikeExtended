#pragma once

#include <cstddef>
#include <string>

// Fills the string arguments of a chat, console or center message. The format comes from the server or is looked up in
// localization data by a server-supplied name, so it must never reach a printf-style function.
namespace cse::messageformat {

inline constexpr int kMaxArguments = 4;

enum class Style {
    Printf,    // "%s1" is the next argument and the character 1; "% s" is an argument too.
    Localized,    // "%s1" is the first argument, as in localized strings.
};

// Understands %%, %s and a precision (titles.txt has "%s:%.2s"). Any other percent sign is text, and an argument past
// the last one is empty.
template <typename Character>
std::basic_string<Character> Expand(const Character* format, const Character* const (&arguments)[kMaxArguments],
    Style style) {
    constexpr std::size_t kMaxPrecision = 1024;
    const auto isDigit = [](Character character) {
        return character >= '0' && character <= '9';
    };
    std::basic_string<Character> text;
    int sequential = 0;
    while (*format) {
        if (*format != '%') {
            text += *format++;
            continue;
        }
        const Character* scan = format + 1;
        if (*scan == '%') {
            text += *scan;
            format = scan + 1;
            continue;
        }
        while (style == Style::Printf && *scan == ' ') {
            ++scan;
        }
        std::size_t precision = std::basic_string<Character>::npos;
        if (*scan == '.') {
            ++scan;
            precision = 0;
            while (isDigit(*scan)) {
                precision = precision * 10 + static_cast<std::size_t>(*scan++ - '0');
                if (precision > kMaxPrecision) {
                    precision = kMaxPrecision;
                }
            }
        }
        if (*scan != 's') {
            text += *format++;
            continue;
        }
        ++scan;
        int argument = sequential++;
        if (style == Style::Localized && *scan >= '1' && *scan < '1' + kMaxArguments) {
            argument = static_cast<int>(*scan++ - '1');
        }
        if (argument < kMaxArguments) {
            text += std::basic_string<Character>(arguments[argument]).substr(0, precision);
        }
        format = scan;
    }
    return text;
}

}
