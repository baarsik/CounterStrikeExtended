#pragma once

#include <string>

namespace cse::game_app {

std::wstring Wide(const std::string& utf8);
std::string Utf8(const std::wstring& text);

// Windows' own text for an error code, in UTF-8.
std::string SystemMessage(unsigned long code);

// Quotes an argument so that CommandLineToArgvW returns it unchanged.
std::wstring QuoteArgument(const std::wstring& argument);

} // namespace cse::game_app
