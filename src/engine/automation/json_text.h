#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>

namespace cse::automation {

// Marks text that was cut.
constexpr char CutMark[] = "...";

// Where to cut text to at most maxBytes without splitting a UTF-8 sequence. Unlike cse::Utf8PrefixBytes, it does not
// stop at invalid bytes, which console text can contain.
inline std::size_t WholeCharacterBytes(const std::string& text, std::size_t maxBytes) {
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

// The text, or its start with the cut mark when it is longer than maxBytes. The mark counts towards the limit.
inline std::string Shortened(const std::string& text, std::size_t maxBytes) {
    if (text.size() <= maxBytes) {
        return text;
    }
    return text.substr(0, WholeCharacterBytes(text, maxBytes - (sizeof(CutMark) - 1))) + CutMark;
}

// Quotes text the way JSON does, so a line stays one line and can be parsed back. Text cut at maxBytes gets the cut
// mark on top.
inline std::string JsonQuote(const std::string& text, std::size_t maxBytes = std::string::npos) {
    constexpr unsigned char FirstPrintable = 0x20;
    // Room for the six-character JSON escape of a control character and its terminator.
    constexpr std::size_t EscapedCharacterBytes = 8;
    const std::size_t length = WholeCharacterBytes(text, maxBytes);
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
        out += CutMark;
    }
    out += "\"";
    return out;
}

} // namespace cse::automation
