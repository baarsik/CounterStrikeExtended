#pragma once

#include <string>

namespace cse {

// Text that can travel as one quoted console argument: the console splits arguments on quotes and ends a command at
// a line break or a semicolon, so each of those becomes an apostrophe. A setting saved this way is compared in the
// same form, so names that held one of these characters still match.
inline std::string CommandSafeText(const std::string& text) {
    std::string safe = text;
    for (char& character : safe) {
        if (character == '"' || character == '\n' || character == '\r' || character == ';') {
            character = '\'';
        }
    }
    return safe;
}

} // namespace cse
