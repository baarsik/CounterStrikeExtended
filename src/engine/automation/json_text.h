#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>

namespace cse::automation {

// The size of the longest start of the text that has at most maxBytes bytes and does not cut a UTF-8 sequence in half.
inline std::size_t Utf8PrefixBytes(const std::string& text, std::size_t maxBytes) {
    constexpr unsigned char ContinuationMask = 0xC0;
    constexpr unsigned char ContinuationTag = 0x80;
    std::size_t length = std::min(text.size(), maxBytes);
    if (length == text.size()) {
        return length;
    }
    while (length > 0 && (static_cast<unsigned char>(text[length]) & ContinuationMask) == ContinuationTag) {
        --length;
    }
    return length;
}

// Quotes text the way JSON does, so a line stays one line and can be parsed back. Text cut at maxBytes ends in "...".
inline std::string JsonQuote(const std::string& text, std::size_t maxBytes = std::string::npos) {
    constexpr unsigned char FirstPrintable = 0x20;
    // Room for the six-character JSON escape of a control character and its terminator.
    constexpr std::size_t EscapedCharacterBytes = 8;
    const std::size_t length = Utf8PrefixBytes(text, maxBytes);
    std::string out = "\"";
    for (std::size_t index = 0; index < length; ++index) {
        const char character = text[index];
        switch (character) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(character) < FirstPrintable) {
                char escaped[EscapedCharacterBytes];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(character));
                out += escaped;
            } else {
                out += character;
            }
            break;
        }
    }
    if (length < text.size()) {
        out += "...";
    }
    out += "\"";
    return out;
}

} // namespace cse::automation
