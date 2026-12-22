#pragma once

// Printed text includes names and messages from other machines, which must not control the terminal. Chat colour codes
// (1 to 4) do nothing there and stay in the text.
inline void ReplaceControlCharacters(char* text) {
    constexpr unsigned char FirstColourCode = 1;
    constexpr unsigned char LastColourCode = 4;
    constexpr unsigned char FirstPrintable = 0x20;
    constexpr unsigned char Delete = 0x7F;
    for (; *text; ++text) {
        const unsigned char character = static_cast<unsigned char>(*text);
        const bool layout = character == '\n' || character == '\r' || character == '\t';
        const bool colour = character >= FirstColourCode && character <= LastColourCode;
        if ((character < FirstPrintable && !layout && !colour) || character == Delete) {
            *text = ' ';
        }
    }
}
