#include "bbot_skill.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string_view>

namespace cse::bbot {

namespace {

constexpr SkillLine BuiltInLines[LevelCount] = {
    // reaction, settle, preaim, vary
    { 0.30f, 0.30f, 0.25f, 0.2f },
    { 0.17f, 0.20f, 0.50f, 0.2f },
    { 0.08f, 0.14f, 0.75f, 0.2f },
    // Today's bot to the last bit; 0.1f is the library's own time to settle.
    { 0.0f, 0.1f, 1.0f, 0.0f },
};

// The ranges are those bb_skill takes.
struct Range {
    float low;
    float high;
    // As a message says it, whatever the locale.
    const char *text;
};

constexpr Range ReactionRange = { 0.0f, 1.0f, "0 to 1" };
constexpr Range SettleRange = { 0.1f, 1.0f, "0.1 to 1" };
constexpr Range PreaimRange = { 0.0f, 1.0f, "0 to 1" };
constexpr Range VaryRange = { 0.0f, 0.5f, "0 to 0.5" };

struct Word {
    std::string_view name;
    float SkillLine::*value;
    Range range;
};

constexpr Word Words[] = {
    { "reaction", &SkillLine::reaction, ReactionRange },
    { "settle", &SkillLine::settle, SettleRange },
    { "preaim", &SkillLine::preaim, PreaimRange },
    { "vary", &SkillLine::vary, VaryRange },
};

// A built-in value: whole hundredths, below 10. Not printf, which goes by the locale.
std::string Hundredths(float value) {
    constexpr int PerUnit = 100;
    constexpr int PerTenth = 10;
    const int hundredths = static_cast<int>(value * static_cast<float>(PerUnit) + 0.5f);
    return std::to_string(hundredths / PerUnit) + "." + std::to_string(hundredths % PerUnit / PerTenth)
        + std::to_string(hundredths % PerTenth);
}

int ClampLevel(int level) {
    return std::clamp(level, 0, LevelCount - 1);
}

bool IsDigit(char letter) {
    return letter >= '0' && letter <= '9';
}

// Takes the next word off text; empty at its end.
std::string_view NextWord(std::string_view &text) {
    constexpr std::string_view Blanks = " \t";
    text.remove_prefix(std::min(text.find_first_not_of(Blanks), text.size()));
    const std::string_view word = text.substr(0, text.find_first_of(Blanks));
    text.remove_prefix(word.size());
    return word;
}

// Digits with at most one point and nothing else: no sign, no exponent. Not
// std::from_chars, which Apple's library has for float only from macOS 26 on, and not
// strtof, which goes by the locale and takes "nan" and "0x1".
bool ParseNumber(std::string_view text, float &value) {
    constexpr int Base = 10;
    // As many as a double holds exactly. The rest is too small to matter, and a number with
    // more before its point is far above every range without them.
    constexpr int MostDigits = 15;
    std::uint64_t digits = 0;
    double scale = 1.0;
    int kept = 0;
    bool point = false;
    bool any = false;
    for (const char letter : text) {
        if (letter == '.' && !point) {
            point = true;
            continue;
        }

        if (!IsDigit(letter)) {
            return false;
        }

        any = true;
        if (kept == MostDigits) {
            continue;
        }

        digits = digits * Base + static_cast<std::uint64_t>(letter - '0');
        // Zeros in front do not count.
        if (digits != 0) {
            kept++;
        }

        if (point) {
            scale *= Base;
        }
    }

    value = static_cast<float>(static_cast<double>(digits) / scale);
    return any;
}

// What a config says, fit for a console message: not long, and plain letters alone.
std::string Quoted(std::string_view text) {
    constexpr std::size_t MostLetters = 32;
    std::string quoted = "\"";
    for (const char letter : text.substr(0, MostLetters)) {
        const bool plain = letter >= ' ' && letter <= '~';
        quoted += plain ? letter : '?';
    }

    quoted += text.size() > MostLetters ? "...\"" : "\"";
    return quoted;
}

// Reads the words of text into line; the reason when one is wrong, or nothing.
std::string ReadWords(std::string_view text, SkillLine &line) {
    bool seen[std::size(Words)] = {};
    for (std::string_view name = NextWord(text); !name.empty(); name = NextWord(text)) {
        const Word *word = std::find_if(std::begin(Words), std::end(Words), [name](const Word &candidate) {
            return candidate.name == name;
        });
        if (word == std::end(Words)) {
            return "unknown word " + Quoted(name);
        }

        bool &wasSeen = seen[word - std::begin(Words)];
        if (wasSeen) {
            return std::string(name) + " is there twice";
        }

        wasSeen = true;
        const std::string_view number = NextWord(text);
        if (number.empty()) {
            return std::string(name) + " has no number";
        }

        float value = 0.0f;
        if (!ParseNumber(number, value) || value < word->range.low || value > word->range.high) {
            return std::string(name) + " must be a number from " + word->range.text + ", not " + Quoted(number);
        }

        line.*word->value = value;
    }

    return {};
}

// SplitMix64, as published; the library draws a bot's play the same way.
std::uint64_t NextNumber(std::uint64_t &state) {
    state += 0x9E3779B97F4A7C15ull;
    std::uint64_t value = state;
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
}

// Evenly from -1 up to 1, which it never quite reaches.
float NextFactor(std::uint64_t &state) {
    // As many as a float holds exactly, so that nothing is rounded.
    constexpr int FactorBits = 24;
    constexpr float Half = static_cast<float>(1u << (FactorBits - 1));
    return static_cast<float>(NextNumber(state) >> (64 - FactorBits)) / Half - 1.0f;
}

float Varied(float value, float vary, float factor, const Range &range) {
    return std::clamp(value * (1.0f + vary * factor), range.low, range.high);
}

} // namespace

SkillLine BuiltInSkill(int level) {
    return BuiltInLines[ClampLevel(level)];
}

std::string BuiltInText(int level) {
    const SkillLine line = BuiltInSkill(level);
    std::string text;
    for (const Word &word : Words) {
        text += text.empty() ? "" : " ";
        text += word.name;
        text += " " + Hundredths(line.*word.value);
    }

    return text;
}

bool ParseSkillLine(const char *text, int level, SkillLine &line, std::string &error) {
    line = BuiltInSkill(level);
    error.clear();
    if (text == nullptr) {
        return true;
    }

    SkillLine read = line;
    error = ReadWords(text, read);
    if (!error.empty()) {
        return false;
    }

    line = read;
    return true;
}

SkillFactors DrawFactors(std::uint32_t seed) {
    // "bbotskil": a bot's id may seed its play too, and how good it is must not go
    // together with what it does first.
    constexpr std::uint64_t Salt = 0x62626F74736B696Cull;
    std::uint64_t state = seed ^ Salt;
    // One after another: the order in which a call takes its arguments is open.
    SkillFactors factors {};
    factors.reaction = NextFactor(state);
    factors.settle = NextFactor(state);
    factors.preaim = NextFactor(state);
    return factors;
}

bb_skill SkillOf(const SkillLine &line, const SkillFactors &factors) {
    bb_skill skill {};
    skill.reaction = Varied(line.reaction, line.vary, factors.reaction, ReactionRange);
    skill.settle = Varied(line.settle, line.vary, factors.settle, SettleRange);
    // vary acts on preaim as the line has it, like on the other two (section 6.1 of the
    // design), and the cut comes last. On the cut it would work the other way round: no
    // difference between bots at preaim 1, the most at 0.
    skill.preaim_cut = 1.0f - Varied(line.preaim, line.vary, factors.preaim, PreaimRange);
    return skill;
}

int LevelFor(bool terrorist, int difficulty, const char *difficultyT) {
    const int common = ClampLevel(difficulty);
    if (!terrorist || difficultyT == nullptr) {
        return common;
    }

    std::string_view text = difficultyT;
    const bool negative = !text.empty() && text.front() == '-';
    if (negative) {
        text.remove_prefix(1);
    }

    if (text.empty() || !std::all_of(text.begin(), text.end(), IsDigit)) {
        return common;
    }

    if (negative) {
        return 0;
    }

    constexpr int Base = 10;
    int level = 0;
    for (const char letter : text) {
        // No number is too long: past the last level it stays there.
        level = ClampLevel(level * Base + (letter - '0'));
    }

    return level;
}

bool SkillReports::Fresh(int level, const std::string &line) {
    std::optional<std::string> &last = m_last[static_cast<std::size_t>(ClampLevel(level))];
    if (last == line) {
        return false;
    }

    last = line;
    return true;
}

} // namespace cse::bbot
