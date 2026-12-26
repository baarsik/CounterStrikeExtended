#include "translation.h"

#include "../common/ascii_text.h"

namespace cse::game_app {
namespace {

struct Entry {
    TextId id;
    const char* text;
};

#define CSE_TEXT(name, text) {TextId::name, text},
constexpr Entry English[] = {
#include "translations/english.inc"
};
constexpr Entry French[] = {
#include "translations/french.inc"
};
constexpr Entry German[] = {
#include "translations/german.inc"
};
constexpr Entry Italian[] = {
#include "translations/italian.inc"
};
constexpr Entry Spanish[] = {
#include "translations/spanish.inc"
};
constexpr Entry SimplifiedChinese[] = {
#include "translations/schinese.inc"
};
constexpr Entry TraditionalChinese[] = {
#include "translations/tchinese.inc"
};
constexpr Entry Korean[] = {
#include "translations/koreana.inc"
};
constexpr Entry Russian[] = {
#include "translations/russian.inc"
};
constexpr Entry Polish[] = {
#include "translations/polish.inc"
};
#undef CSE_TEXT

template <std::size_t Count>
constexpr bool IsComplete(const Entry (&entries)[Count]) {
    for (std::size_t index = 0; index < Count; ++index) {
        if (entries[index].id != static_cast<TextId>(index)) {
            return false;
        }
    }
    return Count == TextCount;
}

static_assert(IsComplete(English) && IsComplete(French) && IsComplete(German) && IsComplete(Italian)
        && IsComplete(Spanish) && IsComplete(SimplifiedChinese) && IsComplete(TraditionalChinese)
        && IsComplete(Korean) && IsComplete(Russian) && IsComplete(Polish),
    "Every translation needs the texts of english.inc in the same order");

struct Language {
    const char* id;
    // The language part of a locale. Chinese has two, which LanguageForLocale tells apart.
    const char* code;
    const Entry* entries;
};

constexpr char ChineseCode[] = "zh";
constexpr Language Languages[] = {
    {"english", "en", English},
    {"french", "fr", French},
    {"german", "de", German},
    {"italian", "it", Italian},
    {"spanish", "es", Spanish},
    {"schinese", ChineseCode, SimplifiedChinese},
    {"tchinese", ChineseCode, TraditionalChinese},
    {"koreana", "ko", Korean},
    {"russian", "ru", Russian},
    {"polish", "pl", Polish},
};

const Entry* selected = English;

const Language* FindLanguage(const std::string& id) {
    for (const Language& language : Languages) {
        if (id == language.id) {
            return &language;
        }
    }
    return nullptr;
}

// A named script decides. Without one, the regions that write traditional characters do.
bool IsTraditionalChinese(const std::string& subtags) {
    const auto has = [&subtags](const char* tag) { return (subtags + '-').find(tag) != std::string::npos; };
    if (has("-hans-") || has("-hant-")) {
        return has("-hant-");
    }
    return has("-tw-") || has("-hk-") || has("-mo-");
}

} // namespace

bool UseLanguage(const std::string& id) {
    const Language* const language = FindLanguage(id);
    selected = language ? language->entries : English;
    return language != nullptr;
}

const char* Translate(TextId text) {
    return selected[static_cast<std::size_t>(text)].text;
}

std::string Translate(TextId text, std::initializer_list<std::string> values) {
    const std::string pattern = Translate(text);
    std::string result;
    for (std::size_t index = 0; index < pattern.size(); ++index) {
        if (pattern[index] == '%' && index + 1 < pattern.size()) {
            const std::size_t position = static_cast<std::size_t>(pattern[index + 1] - '1');
            if (position < values.size()) {
                result += values.begin()[position];
                ++index;
                continue;
            }
        }
        result += pattern[index];
    }
    return result;
}

std::string LanguageForLocale(const std::string& locale) {
    std::string normalized = ascii_text::Lowercase(locale);
    for (char& character : normalized) {
        if (character == '_') {
            character = '-';
        }
    }
    const std::string code = normalized.substr(0, normalized.find('-'));
    if (code == ChineseCode) {
        return IsTraditionalChinese(normalized.substr(code.size())) ? "tchinese" : "schinese";
    }
    for (const Language& language : Languages) {
        if (code == language.code) {
            return language.id;
        }
    }
    return {};
}

std::string ChooseLanguage(const std::string& saved, const std::vector<std::string>& locales) {
    if (FindLanguage(saved)) {
        return saved;
    }
    for (const std::string& locale : locales) {
        const std::string language = LanguageForLocale(locale);
        if (!language.empty()) {
            return language;
        }
    }
    return "english";
}

} // namespace cse::game_app
