#pragma once

// The texts of the app in every language that the game brings.

#include <cstddef>
#include <initializer_list>
#include <string>
#include <vector>

namespace cse::game_app {

// Every text has a line in each file of the translations folder, in the same order.
enum class TextId : std::size_t {
#define CSE_TEXT(name, text) name,
#include "translations/english.inc"
#undef CSE_TEXT
    Count,
};

constexpr std::size_t TextCount = static_cast<std::size_t>(TextId::Count);

// Selects one of the game's languages by its Steam name, such as "polish". Returns false and
// selects English when there is no such language. Call it before other threads start.
bool UseLanguage(const std::string& language);

// The text in the selected language, in UTF-8.
const char* Translate(TextId text);

// The same with the values in place of %1 to %9.
std::string Translate(TextId text, std::initializer_list<std::string> values);

// The game's language for a locale such as "pl-PL", or an empty string.
std::string LanguageForLocale(const std::string& locale);

// The language that the player saved in the game, else the first locale with a translation, else English.
std::string ChooseLanguage(const std::string& saved, const std::vector<std::string>& locales);

} // namespace cse::game_app
