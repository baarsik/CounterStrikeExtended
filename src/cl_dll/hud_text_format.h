#ifndef CSE_HL_HUD_TEXT_FORMAT_H
#define CSE_HL_HUD_TEXT_FORMAT_H

#include <cstddef>
#include <cstring>

constexpr int HudTextArguments = 4;

// Fills the string arguments of a HUD message. The format comes from the server or from a title that the server names,
// so it must never reach a printf-style function. "%%" and "%s" work as in printf, including the space and minus flags,
// width and precision. Any other percent sign is text, and an argument past the last one is empty.
inline void FormatHudText(char* output, std::size_t capacity, const char* format,
    const char* const (&arguments)[HudTextArguments]) {
    if (capacity == 0) {
        return;
    }
    std::size_t length = 0;
    const auto append = [&](char character) {
        if (length + 1 < capacity) {
            output[length++] = character;
        }
    };
    const auto readNumber = [](const char*& cursor) {
        constexpr std::size_t DecimalBase = 10;
        constexpr std::size_t MaxNumber = 65535; // Far above any text that a HUD message holds.
        std::size_t value = 0;
        while (*cursor >= '0' && *cursor <= '9') {
            value = value * DecimalBase + static_cast<std::size_t>(*cursor++ - '0');
            value = value < MaxNumber ? value : MaxNumber;
        }
        return value;
    };

    int argument = 0;
    while (*format) {
        if (*format != '%') {
            append(*format++);
            continue;
        }
        const char* cursor = format + 1;
        if (*cursor == '%') {
            append('%');
            format = cursor + 1;
            continue;
        }
        bool leftAligned = false;
        while (*cursor == '-' || *cursor == ' ') {
            leftAligned = leftAligned || *cursor == '-';
            ++cursor;
        }
        const std::size_t width = readNumber(cursor);
        std::size_t precision = static_cast<std::size_t>(-1);
        if (*cursor == '.') {
            ++cursor;
            precision = readNumber(cursor);
        }
        if (*cursor != 's') {
            append(*format++);
            continue;
        }
        format = cursor + 1;

        const char* text = argument < HudTextArguments ? arguments[argument++] : "";
        std::size_t textLength = std::strlen(text);
        textLength = textLength < precision ? textLength : precision;
        std::size_t padding = width > textLength ? width - textLength : 0;
        padding = padding < capacity ? padding : capacity;
        for (std::size_t index = 0; !leftAligned && index < padding; ++index) {
            append(' ');
        }
        for (std::size_t index = 0; index < textLength; ++index) {
            append(text[index]);
        }
        for (std::size_t index = 0; leftAligned && index < padding; ++index) {
            append(' ');
        }
    }
    output[length] = '\0';
}

#endif
