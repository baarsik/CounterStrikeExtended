#include "test_support.h"
#include "translation.h"

#include "../../../src/common/interface_language_catalogue.h"

#include <algorithm>
#include <cstring>

using namespace cse::game_app;

namespace {

int Count(const std::string& text, const std::string& part) {
    int count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) {
        ++count;
    }
    return count;
}

std::vector<std::string> Texts() {
    std::vector<std::string> texts;
    for (std::size_t index = 0; index < TextCount; ++index) {
        texts.push_back(Translate(static_cast<TextId>(index)));
    }
    return texts;
}

void TestEveryLanguage() {
    UseLanguage("english");
    const std::vector<std::string> english = Texts();
    for (const auto& language : cse::interface_language::BundledLanguages) {
        Require(UseLanguage(language.id), language.id);
        const std::vector<std::string> texts = Texts();
        std::size_t translated = 0;
        for (std::size_t index = 0; index < TextCount; ++index) {
            const std::string name = std::string(language.id) + ": " + english[index];
            Require(!texts[index].empty(), name.c_str());
            for (const char* part : {"%1", "%2", "Counter-Strike Extended", "Steam", "Half-Life", "cstrike"}) {
                Require(Count(texts[index], part) == Count(english[index], part), name.c_str());
            }
            translated += texts[index] != english[index];
        }
        // A few short words, such as "Import", are the same in two languages.
        constexpr std::size_t SameWords = 3;
        Require(std::strcmp(language.id, "english") == 0 || translated + SameWords >= TextCount, language.id);
    }
}

void TestUnknownLanguage() {
    UseLanguage("polish");
    const std::string polish = Translate(TextId::Cancel);
    Require(!UseLanguage("klingon") && Translate(TextId::Cancel) == std::string("Cancel"), "English is the fallback");
    Require(polish == "Anuluj", "Polish text");
}

void TestValues() {
    UseLanguage("english");
    Require(Translate(TextId::UnableToCopy, {"maps/%2.bsp", "disk error"})
        == "Unable to copy maps/%2.bsp: disk error", "values are inserted once");
}

void TestLocales() {
    struct Expected {
        const char* locale;
        const char* language;
    };
    const Expected cases[] = {
        {"en-GB", "english"}, {"fr", "french"}, {"fr-CA", "french"}, {"de_AT", "german"}, {"it-IT", "italian"},
        {"es-419", "spanish"}, {"ko-KR", "koreana"}, {"ru-RU", "russian"}, {"PL-pl", "polish"},
        {"zh", "schinese"}, {"zh-CN", "schinese"}, {"zh-Hans-HK", "schinese"}, {"zh-TW", "tchinese"},
        {"zh-HK", "tchinese"}, {"zh-Hant", "tchinese"}, {"zh-Hant-US", "tchinese"}, {"zh_MO", "tchinese"},
        {"cs-CZ", ""}, {"fil-PH", ""}, {"", ""},
    };
    for (const Expected& expected : cases) {
        Require(LanguageForLocale(expected.locale) == expected.language, expected.locale);
    }
}

void TestChoice() {
    Require(ChooseLanguage("polish", {"de-DE"}) == "polish", "the game's language comes first");
    Require(ChooseLanguage("", {"cs-CZ", "de-DE", "fr-FR"}) == "german", "then the first language that exists");
    Require(ChooseLanguage("", {"cs-CZ"}) == "english" && ChooseLanguage("", {}) == "english", "then English");
}

} // namespace

int main() {
    TestEveryLanguage();
    TestUnknownLanguage();
    TestValues();
    TestLocales();
    TestChoice();
    std::puts("PASS: translations");
}
