// Which bot plays, ZBot or bbot, when that changes and who may join.

#include <cstdio>
#include <initializer_list>

#include "cstrike/regamedll/bbot_type.h"

namespace {

using cse::bbot::BotType;
using cse::bbot::Join;
using cse::bbot::JoinInput;
using cse::bbot::MayJoin;
using cse::bbot::ParseBotType;
using cse::bbot::TypeLatch;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "bot_type_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

// Whether text is read as this type, or refused as ZBot, whatever the type was before.
bool Parses(const char *text, BotType expected, bool known) {
    for (const BotType before : { BotType::ZBot, BotType::Bbot }) {
        BotType type = before;
        if (ParseBotType(text, type) != known || type != expected) {
            return false;
        }
    }

    return true;
}

void TestParsing() {
    for (const char *text : { "zbot", "ZBot", "ZBOT", "zBoT" }) {
        CHECK(Parses(text, BotType::ZBot, true));
    }

    for (const char *text : { "bbot", "BBot", "BBOT", "bBoT" }) {
        CHECK(Parses(text, BotType::Bbot, true));
    }

    // Only the two words as they are: empty text is neither of them.
    for (const char *text : { "", "foo", "bot", "bbo", "bbots", "zbo", "zbotx", "bbot ", " bbot", "bbot zbot",
             "0", "1", "2", "\xC2\xC2\xC2\xC2" }) {
        CHECK(Parses(text, BotType::ZBot, false));
    }

    CHECK(Parses(nullptr, BotType::ZBot, false));
}

void TestEmptyGame() {
    TypeLatch latch;
    CHECK(latch.Current() == BotType::ZBot);

    latch.Idle(BotType::Bbot);
    CHECK(latch.Current() == BotType::Bbot);
    latch.Idle(BotType::Bbot);
    CHECK(latch.Current() == BotType::Bbot);
    latch.Idle(BotType::ZBot);
    CHECK(latch.Current() == BotType::ZBot);

    // A round that starts with no bot changes the type too, with nobody to remove.
    CHECK(!latch.RoundStart(BotType::Bbot, false));
    CHECK(latch.Current() == BotType::Bbot);
    CHECK(!latch.RoundStart(BotType::ZBot, false));
    CHECK(latch.Current() == BotType::ZBot);
}

void TestRoundWithBots() {
    for (const BotType first : { BotType::ZBot, BotType::Bbot }) {
        const BotType second = first == BotType::ZBot ? BotType::Bbot : BotType::ZBot;
        TypeLatch latch;
        latch.Idle(first);
        CHECK(!latch.RoundStart(first, true));
        CHECK(latch.Current() == first);

        // Said once; the bots that refill the game stay.
        CHECK(latch.RoundStart(second, true));
        CHECK(latch.Current() == second);
        CHECK(!latch.RoundStart(second, true));
        CHECK(!latch.RoundStart(second, true));
        CHECK(latch.Current() == second);

        CHECK(latch.RoundStart(first, true));
        CHECK(latch.Current() == first);
    }
}

// The latch learns of a wish only at a round start or in an empty game, so a setting
// changed and changed back while bots play leaves them alone.
void TestChangedAndBack() {
    TypeLatch latch;
    latch.Idle(BotType::Bbot);
    // bot_type zbot and bot_type bbot again, within the round.
    CHECK(latch.Current() == BotType::Bbot);
    CHECK(!latch.RoundStart(BotType::Bbot, true));
    CHECK(latch.Current() == BotType::Bbot);
}

// The adapter wants ZBot while a career match runs.
void TestCareer() {
    TypeLatch latch;
    latch.Idle(BotType::Bbot);
    CHECK(latch.Current() == BotType::Bbot);
    CHECK(latch.RoundStart(BotType::ZBot, true));
    CHECK(latch.Current() == BotType::ZBot);
    CHECK(!latch.RoundStart(BotType::ZBot, true));
}

struct JoinRow {
    bool model;
    bool map;
    bool nav;
    bool learned;
    Join emptyGame;
    Join withBots;
};

// Every case for bbot, from the design: it needs its model and the map. Where only
// the .nav is missing, one bot joins to learn the map, once.
constexpr JoinRow BbotRows[] = {
    // model  map    nav    learned no bot         with bots
    { false, false, false, false, Join::No, Join::No },
    { false, false, false, true, Join::No, Join::No },
    { false, false, true, false, Join::No, Join::No },
    { false, false, true, true, Join::No, Join::No },
    { false, true, false, false, Join::No, Join::No },
    { false, true, false, true, Join::No, Join::No },
    { false, true, true, false, Join::No, Join::No },
    { false, true, true, true, Join::No, Join::No },
    { true, false, false, false, Join::ToLearn, Join::No },
    { true, false, false, true, Join::No, Join::No },
    { true, false, true, false, Join::No, Join::No },
    { true, false, true, true, Join::No, Join::No },
    { true, true, false, false, Join::Yes, Join::Yes },
    { true, true, false, true, Join::Yes, Join::Yes },
    { true, true, true, false, Join::Yes, Join::Yes },
    { true, true, true, true, Join::Yes, Join::Yes },
};

constexpr int BotCounts[] = { 0, 1, 2, 10, 32 };

void TestBbotJoin() {
    constexpr int Inputs = 4;
    bool seen[1 << Inputs] = {};
    for (const JoinRow &row : BbotRows) {
        seen[row.model * 8 + row.map * 4 + row.nav * 2 + row.learned] = true;
        for (const int bots : BotCounts) {
            const Join expected = bots == 0 ? row.emptyGame : row.withBots;
            const Join got = MayJoin({ BotType::Bbot, row.model, row.map, row.nav, row.learned, bots });
            if (got != expected) {
                std::fprintf(stderr, "model %d map %d nav %d learned %d bots %d\n", row.model, row.map, row.nav,
                    row.learned, bots);
            }

            CHECK(got == expected);
        }
    }

    // The table leaves no case out.
    for (const bool present : seen) {
        CHECK(present);
    }
}

void TestZBotJoin() {
    for (const bool model : { false, true }) {
        for (const bool map : { false, true }) {
            for (const bool nav : { false, true }) {
                for (const bool learned : { false, true }) {
                    for (const int bots : BotCounts) {
                        CHECK(MayJoin({ BotType::ZBot, model, map, nav, learned, bots }) == Join::Yes);
                    }
                }
            }
        }
    }
}

// A map that stays unreadable after it was learned gets no second learner.
void TestNoSecondLearning() {
    JoinInput input { BotType::Bbot, true, false, false, false, 0 };
    CHECK(MayJoin(input) == Join::ToLearn);
    input.bots = 1;
    CHECK(MayJoin(input) == Join::No);
    input.learned = true;
    CHECK(MayJoin(input) == Join::No);
    input.bots = 0;
    CHECK(MayJoin(input) == Join::No);
}

} // namespace

int main() {
    TestParsing();
    TestEmptyGame();
    TestRoundWithBots();
    TestChangedAndBack();
    TestCareer();
    TestBbotJoin();
    TestZBotJoin();
    TestNoSecondLearning();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d checks failed\n", g_failures);
        return 1;
    }

    return 0;
}
