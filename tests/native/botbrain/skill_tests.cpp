// What a server's skill lines say of a learned bot, and what each bot makes of them.

#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "botbrain/botbrain.h"
#include "cstrike/regamedll/bbot_skill.h"
#include "map_fixture.h"

namespace {

using namespace botbrain_fixture;
using cse::bbot::BuiltInSkill;
using cse::bbot::BuiltInText;
using cse::bbot::DrawFactors;
using cse::bbot::LevelCount;
using cse::bbot::LevelFor;
using cse::bbot::ParseSkillLine;
using cse::bbot::SkillFactors;
using cse::bbot::SkillLine;
using cse::bbot::SkillOf;
using cse::bbot::SkillReports;

constexpr int Easy = 0;
constexpr int Normal = 1;
constexpr int Hard = 2;
constexpr int Expert = 3;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "skill_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

std::uint32_t Bits(float value) {
    std::uint32_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

bool Same(const SkillLine &left, const SkillLine &right) {
    return Bits(left.reaction) == Bits(right.reaction) && Bits(left.settle) == Bits(right.settle)
        && Bits(left.preaim) == Bits(right.preaim) && Bits(left.vary) == Bits(right.vary);
}

bool Same(const bb_skill &left, const bb_skill &right) {
    return Bits(left.reaction) == Bits(right.reaction) && Bits(left.settle) == Bits(right.settle)
        && Bits(left.preaim_cut) == Bits(right.preaim_cut);
}

// What a line and a message hold before they are written.
constexpr SkillLine Rubbish = { -7.0f, -7.0f, -7.0f, -7.0f };

// Whether text is read as this line, without a message.
bool Reads(const char *text, int level, const SkillLine &expected) {
    SkillLine line = Rubbish;
    std::string error = "an older message";
    if (!ParseSkillLine(text, level, line, error)) {
        std::fprintf(stderr, "refused: %s\n", error.c_str());
        return false;
    }

    return Same(line, expected) && error.empty();
}

// Whether text is refused at every level, for the built-in line, with a message that
// names word and is fit for a console.
bool Refuses(const std::string &text, const std::string &word) {
    constexpr std::size_t LongestMessage = 120;
    for (int level = 0; level < LevelCount; level++) {
        SkillLine line = Rubbish;
        std::string error;
        if (ParseSkillLine(text.c_str(), level, line, error) || !Same(line, BuiltInSkill(level))) {
            std::fprintf(stderr, "not refused for the built-in line\n");
            return false;
        }

        if (error.find(word) == std::string::npos || error.size() > LongestMessage) {
            std::fprintf(stderr, "message: %s\n", error.c_str());
            return false;
        }

        for (const char letter : error) {
            if (letter < ' ' || letter > '~') {
                std::fprintf(stderr, "a letter of the message is %d\n", letter);
                return false;
            }
        }
    }

    return true;
}

// The table of the design.
void TestBuiltInLines() {
    CHECK(LevelCount == 4);
    CHECK(Same(BuiltInSkill(Easy), { 0.30f, 0.30f, 0.25f, 0.2f }));
    CHECK(Same(BuiltInSkill(Normal), { 0.17f, 0.20f, 0.50f, 0.2f }));
    CHECK(Same(BuiltInSkill(Hard), { 0.08f, 0.14f, 0.75f, 0.2f }));
    CHECK(Same(BuiltInSkill(Expert), { 0.0f, 0.1f, 1.0f, 0.0f }));
    CHECK(Same(BuiltInSkill(-1), BuiltInSkill(Easy)));
    CHECK(Same(BuiltInSkill(LevelCount), BuiltInSkill(Expert)));

    // Written out, they read as themselves, whatever the level.
    for (int level = 0; level < LevelCount; level++) {
        CHECK(Reads("reaction 0.30 settle 0.30 preaim 0.25 vary 0.2", level, BuiltInSkill(Easy)));
        CHECK(Reads("reaction 0.17 settle 0.20 preaim 0.50 vary 0.2", level, BuiltInSkill(Normal)));
        CHECK(Reads("reaction 0.08 settle 0.14 preaim 0.75 vary 0.2", level, BuiltInSkill(Hard)));
        CHECK(Reads("reaction 0 settle 0.10 preaim 1 vary 0", level, BuiltInSkill(Expert)));
    }
}

void TestWords() {
    const SkillLine expected = { 0.5f, 0.6f, 0.7f, 0.4f };
    const std::string words[] = { "reaction 0.5", "settle 0.6", "preaim 0.7", "vary 0.4" };
    for (int first = 0; first < 4; first++) {
        for (int second = 0; second < 4; second++) {
            for (int third = 0; third < 4; third++) {
                const int fourth = 6 - first - second - third;
                if (first == second || first == third || second == third) {
                    continue;
                }

                const std::string line =
                    words[first] + ' ' + words[second] + ' ' + words[third] + ' ' + words[fourth];
                CHECK(Reads(line.c_str(), Normal, expected));
            }
        }
    }

    // What a line leaves out is the level's own.
    for (int level = 0; level < LevelCount; level++) {
        const SkillLine builtIn = BuiltInSkill(level);
        SkillLine line = builtIn;
        line.reaction = 0.5f;
        CHECK(Reads("reaction 0.5", level, line));
        line = builtIn;
        line.settle = 0.6f;
        CHECK(Reads("settle 0.6", level, line));
        line = builtIn;
        line.preaim = 0.7f;
        CHECK(Reads("preaim 0.7", level, line));
        line.vary = 0.4f;
        CHECK(Reads("vary 0.4 preaim 0.7", level, line));
        CHECK(Reads("  vary\t0.4   preaim 0.7\t ", level, line));

        for (const char *empty : { "", " ", " \t  " }) {
            CHECK(Reads(empty, level, builtIn));
        }

        CHECK(Reads(nullptr, level, builtIn));
    }

    // A level out of range is the nearest one.
    CHECK(Reads("", -1, BuiltInSkill(Easy)));
    CHECK(Reads("", LevelCount, BuiltInSkill(Expert)));
}

void TestWrongWords() {
    CHECK(Refuses("foo", "foo"));
    CHECK(Refuses("foo 0.3", "foo"));
    CHECK(Refuses("reaction 0.3 foo 0.3", "foo"));
    CHECK(Refuses("reactions 0.3", "reactions"));
    CHECK(Refuses("react 0.3", "react"));
    CHECK(Refuses("Reaction 0.3", "Reaction"));
    CHECK(Refuses("0.3", "0.3"));
    CHECK(Refuses("reaction 0.3 0.4", "0.4"));
    CHECK(Refuses("reaction=0.3", "reaction=0.3"));
    CHECK(Refuses("reaction 0.3, settle 0.3", "reaction"));
    CHECK(Refuses("reaction 0.3\nsettle 0.3", "reaction"));
    for (const std::string word : { "reaction", "settle", "preaim", "vary" }) {
        CHECK(Refuses(word, word));
        CHECK(Refuses(word + " ", word));
        CHECK(Refuses(word + " 0.3 " + word + " 0.3", word));
        CHECK(Refuses("reaction 0.2 settle 0.2 preaim 0.2 vary 0.2 " + word, word));
    }

    CHECK(Refuses("reaction settle 0.3", "reaction"));
    // A line that is wrong at its end changes nothing with its beginning.
    CHECK(Refuses("reaction 0.9 settle 0.9 preaim 0.9 vary 0.4 foo", "foo"));
}

void TestWrongNumbers() {
    for (const std::string word : { "reaction", "settle", "preaim", "vary" }) {
        // Only digits and a point make a number, though other readers take some of these.
        for (const char *number : { "0.3x", "x0.3", "nan", "NaN", "nan(1)", "inf", "infinity", "-0.3", "-0.1", "-0",
                 "+0.3", "0,3", "0.3f", "0x0.4p0", "0x1p-2", "0x0", "3e-1", "0.3e0", "1e-1", "1e999", "1e-999", "0.3.0",
                 ".", "..3", "", "'0.3'", "0.3%", "0.3;", "\xD9\xA3" }) {
            CHECK(Refuses(word + ' ' + number, word));
        }

        for (const char *number : { "1.001", "1.1", "2", "10", "999999999999999", "9999999999999999999999999999999999",
                 "18446744073709551616", "18446744073709551616.3" }) {
            CHECK(Refuses(word + ' ' + number, word));
        }

        CHECK(Refuses(word + ' ' + std::string(400, '9'), word));
    }

    CHECK(Refuses("settle 0", "settle"));
    CHECK(Refuses("settle 0.0999", "settle"));
    CHECK(Refuses("vary 0.501", "vary"));
    CHECK(Refuses("vary 1", "vary"));
}

void TestNumbers() {
    CHECK(Reads("reaction 0 settle 0.1 preaim 0 vary 0", Easy, { 0.0f, 0.1f, 0.0f, 0.0f }));
    CHECK(Reads("reaction 1 settle 1 preaim 1 vary 0.5", Easy, { 1.0f, 1.0f, 1.0f, 0.5f }));
    CHECK(Reads("reaction 1.000 settle 0.1000 preaim 00.5 vary .5", Easy, { 1.0f, 0.1f, 0.5f, 0.5f }));
    CHECK(Reads("reaction 1. settle 1. preaim 0. vary 0.", Easy, { 1.0f, 1.0f, 0.0f, 0.0f }));
    // More digits than a number has, before and behind the point.
    CHECK(Reads("reaction 0.123456789012345678901234567890", Expert, { 0.123456789012345678901234567890f, 0.1f, 1.0f,
        0.0f }));
    CHECK(Reads(("reaction " + std::string(400, '0') + "0.25").c_str(), Expert, { 0.25f, 0.1f, 1.0f, 0.0f }));
    CHECK(Reads(("reaction 0." + std::string(400, '0') + "1").c_str(), Expert, { 0.0f, 0.1f, 1.0f, 0.0f }));
    CHECK(Reads(("reaction 0.25" + std::string(400, '0')).c_str(), Expert, { 0.25f, 0.1f, 1.0f, 0.0f }));

    // Every number as the compiler reads it: the nearest double, then the nearest float.
    constexpr int Steps = 10000;
    int wrong = 0;
    for (int step = 0; step <= Steps; step++) {
        char text[32];
        std::snprintf(text, sizeof(text), "preaim %d.%04d", step / Steps, step % Steps);
        const SkillLine expected = { 0.0f, 0.1f, static_cast<float>(step / 10000.0), 0.0f };
        wrong += Reads(text, Expert, expected) ? 0 : 1;
    }

    CHECK(wrong == 0);
}

// A decimal comma in the server's locale changes neither numbers nor messages.
void TestLocale() {
    bool comma = false;
    for (const char *name : { "de_DE.UTF-8", "de-DE", "fr_FR.UTF-8", "fr-FR" }) {
        if (std::setlocale(LC_ALL, name) != nullptr && std::strcmp(std::localeconv()->decimal_point, ",") == 0) {
            comma = true;
            break;
        }
    }

    if (!comma) {
        std::printf("no locale with a decimal comma here: not tested with one\n");
    }

    CHECK(Reads("reaction 0.30 settle 0.30 preaim 0.25 vary 0.2", Expert, BuiltInSkill(Easy)));
    CHECK(Refuses("reaction 0,30", "reaction"));
    CHECK(Refuses("settle 2", "0.1"));
    std::setlocale(LC_ALL, "C");
}

// The text of a line comes from a file: its messages are short and plain.
void TestMessages() {
    const std::string longWord(5000, 'a');
    CHECK(Refuses(longWord, "aaaa"));
    CHECK(Refuses("reaction " + longWord, "reaction"));
    CHECK(Refuses("vary " + std::string(5000, '1'), "vary"));
    CHECK(Refuses("fo\x01o\x1B[31m\x7F", "fo"));
    CHECK(Refuses("reaction \x02" "0.3\r", "reaction"));
    CHECK(Refuses("\x01" "reaction 0.3", "?reaction"));
    CHECK(Refuses("r\xC3\xA9" "action 0.3", "action"));
    // The message says what is allowed.
    CHECK(Refuses("reaction 1.5", "0 to 1"));
    CHECK(Refuses("settle 1.5", "0.1 to 1"));
    CHECK(Refuses("preaim 1.5", "0 to 1"));
    CHECK(Refuses("vary 1.5", "0 to 0.5"));
    CHECK(Refuses("vary 1.5", "1.5"));
}

// The settings' default texts say what the levels are, to the last bit.
void TestBuiltInTexts() {
    CHECK(BuiltInText(Easy) == "reaction 0.30 settle 0.30 preaim 0.25 vary 0.20");
    CHECK(BuiltInText(Expert) == "reaction 0.00 settle 0.10 preaim 1.00 vary 0.00");
    CHECK(BuiltInText(LevelCount) == BuiltInText(Expert) && BuiltInText(-1) == BuiltInText(Easy));
    for (int level = 0; level < LevelCount; level++) {
        // Read as another level's line, so that no word may be missing.
        SkillLine line {};
        std::string error;
        CHECK(ParseSkillLine(BuiltInText(level).c_str(), LevelCount - 1 - level, line, error));
        CHECK(Same(line, BuiltInSkill(level)) && error.empty());
    }
}

struct FactorRow {
    std::uint32_t seed;
    // In steps of 2^-23.
    int reaction;
    int settle;
    int preaim;
};

// Worked out with another program, for every platform must draw them.
constexpr FactorRow DrawnFactors[] = {
    { 0u, 8247479, 1678807, -1852885 },
    { 1u, -7949181, 1915130, 785512 },
    { 2u, -2282414, 7610944, 922908 },
    { 0xFFFFFFFFu, -4547045, 5193631, -6690416 },
};

void TestFactors() {
    constexpr float Step = 1.0f / 8388608.0f;    // 2^-23
    for (const FactorRow &row : DrawnFactors) {
        const SkillFactors factors = DrawFactors(row.seed);
        CHECK(Bits(factors.reaction) == Bits(static_cast<float>(row.reaction) * Step));
        CHECK(Bits(factors.settle) == Bits(static_cast<float>(row.settle) * Step));
        CHECK(Bits(factors.preaim) == Bits(static_cast<float>(row.preaim) * Step));
    }

    // Seeds one after another, as bots have them, make bots that differ, also in what
    // they are good at, and over many of them no value leans to one side.
    constexpr int Seeds = 20000;
    constexpr float Tolerance = 0.03f;
    constexpr float SquareMean = 1.0f / 3.0f;
    float sums[3] = {};
    float squares[3] = {};
    float products[3] = {};
    SkillFactors before = DrawFactors(static_cast<std::uint32_t>(Seeds));
    bool inRange = true;
    bool differ = true;
    for (std::uint32_t seed = 0; seed < Seeds; seed++) {
        const SkillFactors factors = DrawFactors(seed);
        const SkillFactors again = DrawFactors(seed);
        CHECK(Bits(factors.reaction) == Bits(again.reaction) && Bits(factors.settle) == Bits(again.settle)
            && Bits(factors.preaim) == Bits(again.preaim));
        const float values[] = { factors.reaction, factors.settle, factors.preaim };
        for (int index = 0; index < 3; index++) {
            inRange = inRange && values[index] >= -1.0f && values[index] <= 1.0f;
            sums[index] += values[index];
            squares[index] += values[index] * values[index];
            products[index] += values[index] * values[(index + 1) % 3];
        }

        differ = differ && factors.reaction != before.reaction && factors.settle != before.settle
            && factors.preaim != before.preaim && factors.reaction != factors.settle
            && factors.settle != factors.preaim;
        before = factors;
    }

    CHECK(inRange);
    CHECK(differ);
    for (int index = 0; index < 3; index++) {
        CHECK(std::fabs(sums[index] / Seeds) < Tolerance);
        CHECK(std::fabs(squares[index] / Seeds - SquareMean) < Tolerance);
        CHECK(std::fabs(products[index] / Seeds) < Tolerance);
    }
}

bool Near(float value, float expected) {
    constexpr float Tolerance = 1e-6f;
    return std::fabs(value - expected) < Tolerance;
}

void TestSkillOf() {
    // Expert plays as today's bot to the last bit, whoever plays it.
    constexpr bb_skill Today = { 0.0f, 0.1f, 0.0f };
    constexpr std::uint32_t Seeds = 20000;
    bool same = true;
    for (std::uint32_t seed = 0; seed < Seeds; seed++) {
        same = same && Same(SkillOf(BuiltInSkill(Expert), DrawFactors(seed)), Today);
    }

    CHECK(same);
    for (const float factor : { -1.0f, -0.0f, 0.0f, 1.0f }) {
        CHECK(Same(SkillOf(BuiltInSkill(Expert), { factor, factor, factor }), Today));
    }

    // Without vary a line is what it says; the library takes the pre-aim the other way round.
    const bb_skill plain = SkillOf({ 0.5f, 0.6f, 0.75f, 0.0f }, { 1.0f, -1.0f, 1.0f });
    CHECK(Same(plain, { 0.5f, 0.6f, 0.25f }));
    CHECK(SkillOf({ 0.0f, 0.1f, 0.0f, 0.5f }, { 1.0f, 1.0f, 1.0f }).preaim_cut == 1.0f);

    // Each value goes by its own factor. That of preaim acts on the word of the line, not
    // on the cut: 0.4 * 0.75 is 0.3.
    const SkillLine line = { 0.4f, 0.4f, 0.4f, 0.5f };
    const bb_skill none = SkillOf(line, { 0.0f, 0.0f, 0.0f });
    CHECK(Near(none.reaction, 0.4f) && Near(none.settle, 0.4f) && Near(none.preaim_cut, 0.6f));
    const bb_skill mixed = SkillOf(line, { 1.0f, 0.5f, -0.5f });
    CHECK(Near(mixed.reaction, 0.6f) && Near(mixed.settle, 0.5f) && Near(mixed.preaim_cut, 0.7f));
    const bb_skill other = SkillOf(line, { -1.0f, -0.5f, 0.5f });
    CHECK(Near(other.reaction, 0.2f) && Near(other.settle, 0.3f) && Near(other.preaim_cut, 0.5f));

    // Past the ranges a value stops at their ends.
    const bb_skill low = SkillOf({ 0.0f, 0.1f, 0.0f, 0.5f }, { -1.0f, -1.0f, -1.0f });
    CHECK(Same(low, { 0.0f, 0.1f, 1.0f }));
    const bb_skill high = SkillOf({ 1.0f, 1.0f, 1.0f, 0.5f }, { 1.0f, 1.0f, 1.0f });
    CHECK(Same(high, { 1.0f, 1.0f, 0.0f }));
}

// Whatever a valid line says and whoever plays it, the library takes it.
void TestLibraryTakesIt() {
    const std::vector<std::uint8_t> map = RoomMap();
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(map.size()));
    bb_world_desc worldDesc {};
    worldDesc.map_name = "room";
    worldDesc.bsp_data = map.data();
    worldDesc.bsp_size = static_cast<std::uint32_t>(map.size());
    worldDesc.nav_data = nav.data();
    worldDesc.nav_size = static_cast<std::uint32_t>(nav.size());
    bb_world *world = nullptr;
    CHECK(bb_world_create(&worldDesc, &world) == BB_OK);
    bb_bot_desc desc {};
    desc.policy = BB_POLICY_PASSTHROUGH;
    bb_bot *bot = nullptr;
    CHECK(bb_bot_create(world, &desc, &bot) == BB_OK);

    // It would refuse a wrong one.
    constexpr bb_skill Wrong = { 0.0f, 0.05f, 0.0f };
    CHECK(bb_bot_set_skill(bot, &Wrong) == BB_INVALID_ARGUMENT);

    constexpr std::uint32_t Seeds = 50;
    int lines = 0;
    int refused = 0;
    for (const char *reaction : { "0", "0.0000001", "0.3", "0.7", "0.9999999", "1" }) {
        for (const char *settle : { "0.1", "0.1000001", "0.14", "0.5", "0.9999999", "1" }) {
            for (const char *preaim : { "0", "0.0000001", "0.25", "0.7", "0.9999999", "1" }) {
                for (const char *vary : { "0", "0.0000001", "0.2", "0.4999999", "0.5" }) {
                    const std::string text = std::string("reaction ") + reaction + " settle " + settle + " preaim "
                        + preaim + " vary " + vary;
                    SkillLine line = Rubbish;
                    std::string error;
                    CHECK(ParseSkillLine(text.c_str(), Easy, line, error));
                    lines++;
                    for (std::uint32_t seed = 0; seed < Seeds; seed++) {
                        const bb_skill skill = SkillOf(line, DrawFactors(seed));
                        refused += bb_bot_set_skill(bot, &skill) == BB_OK ? 0 : 1;
                    }

                    for (const float factor : { -1.0f, 1.0f }) {
                        const bb_skill skill = SkillOf(line, { factor, factor, factor });
                        refused += bb_bot_set_skill(bot, &skill) == BB_OK ? 0 : 1;
                    }
                }
            }
        }
    }

    CHECK(lines == 6 * 6 * 6 * 5);
    CHECK(refused == 0);
    bb_bot_destroy(bot);
    bb_world_destroy(world);
}

void TestLevelFor() {
    for (const bool terrorist : { false, true }) {
        for (int level = 0; level < LevelCount; level++) {
            CHECK(LevelFor(terrorist, level, "") == level);
            CHECK(LevelFor(terrorist, level, nullptr) == level);
        }

        CHECK(LevelFor(terrorist, -1, "") == Easy);
        CHECK(LevelFor(terrorist, 7, "") == Expert);
    }

    const struct {
        const char *text;
        int level;
    } own[] = { { "0", Easy }, { "1", Normal }, { "2", Hard }, { "3", Expert }, { "-1", Easy }, { "7", Expert },
        { "02", Hard }, { "99999999999999999999", Expert }, { "-99999999999999999999", Easy } };
    for (const auto &row : own) {
        for (int common = -1; common <= LevelCount; common++) {
            CHECK(LevelFor(true, common, row.text) == row.level);
            CHECK(LevelFor(false, common, row.text) == LevelFor(false, common, ""));
        }
    }

    for (const char *rubbish : { "easy", "x", "2x", "x2", "-", "--1", "2 3", " ", "1.5", "0x2", "+2" }) {
        CHECK(LevelFor(true, Hard, rubbish) == Hard);
        CHECK(LevelFor(true, 7, rubbish) == Expert);
    }
}

void TestReports() {
    SkillReports reports;
    // Each spawn asks again; only a changed line is news.
    CHECK(reports.Fresh(Easy, "foo"));
    CHECK(!reports.Fresh(Easy, "foo"));
    CHECK(!reports.Fresh(Easy, "foo"));
    CHECK(reports.Fresh(Easy, "bar"));
    CHECK(!reports.Fresh(Easy, "bar"));

    // Each level is on its own.
    CHECK(reports.Fresh(Normal, "bar"));
    CHECK(!reports.Fresh(Normal, "bar"));
    CHECK(!reports.Fresh(Easy, "bar"));

    // An empty line is a line too, the first time as well.
    CHECK(reports.Fresh(Hard, ""));
    CHECK(!reports.Fresh(Hard, ""));

    // Put right and broken again as before: news, when it is asked for good lines too.
    CHECK(reports.Fresh(Easy, "reaction 0.3"));
    CHECK(reports.Fresh(Easy, "bar"));

    // A level out of range is the nearest one.
    CHECK(reports.Fresh(LevelCount, "bar"));
    CHECK(!reports.Fresh(Expert, "bar"));
    CHECK(!reports.Fresh(-1, "bar"));
}

} // namespace

int main() {
    TestBuiltInLines();
    TestWords();
    TestWrongWords();
    TestWrongNumbers();
    TestNumbers();
    TestLocale();
    TestMessages();
    TestBuiltInTexts();
    TestFactors();
    TestSkillOf();
    TestLibraryTakesIt();
    TestLevelFor();
    TestReports();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d checks failed\n", g_failures);
        return 1;
    }

    return 0;
}
