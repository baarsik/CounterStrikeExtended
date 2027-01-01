// What the log of learned bots tells: when a bot stays and why, which destinations
// have no way, what a round came to, and that navtool reads back every line.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "cstrike/regamedll/bot_brain_watch.h"
#include "navtool/nav_log.h"

namespace {

using namespace cse::botbrain_watch;
namespace navtool = cse::botbrain::navtool;

int g_failures = 0;
std::string g_scratch;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "bot_watch_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr int Bot = 3;
constexpr float Start = 50.0f;
// What bots stay before they are told of.
constexpr float StuckSeconds = 5.0f;
constexpr float CommandSeconds = 0.01f;
constexpr float SlowCommandSeconds = 0.125f;

bool Near(float value, float expected, float slack = 0.02f) {
    return std::fabs(value - expected) <= slack;
}

bool SamePlace(const bb_vec3 &left, const bb_vec3 &right) {
    return left.x == right.x && left.y == right.y && left.z == right.z;
}

bool SamePlace(const cse::botbrain::Vec3 &left, const bb_vec3 &right) {
    return left.x == right.x && left.y == right.y && left.z == right.z;
}

bool Contains(const std::string &text, const std::string &part) {
    return text.find(part) != std::string::npos;
}

using Course = std::function<void(float seconds, BotStand &stand)>;

// The news of a bot that gives its commands along a course, which changes the
// standing bot of each command.
struct Watch {
    std::vector<StayNews> began;
    std::vector<StayNews> ended;
};

void Follow(BotStays &stays, Watch &watch, float from, float to, const Course &course, float step = CommandSeconds,
    int bot = Bot) {
    const int commands = static_cast<int>(std::lround((to - from) / step));
    for (int command = 0; command <= commands; command++) {
        const float seconds = from + static_cast<float>(command) * step;
        BotStand stand;
        stand.time = Start + seconds;
        course(seconds, stand);
        const StayNews news = stays.Follow(bot, stand);
        CHECK(!(news.began && news.ended));
        if (news.began) {
            watch.began.push_back(news);
        }

        if (news.ended) {
            watch.ended.push_back(news);
        }
    }
}

void Stand(float, BotStand &) {
}

void TestStays() {
    for (const float step : { CommandSeconds, SlowCommandSeconds }) {
        BotStays stays;
        Watch watch;
        Follow(stays, watch, 0.0f, 4.9f, Stand, step);
        CHECK(watch.began.empty());
        Follow(stays, watch, 4.9f + step, 60.0f, Stand, step);
        CHECK(watch.began.size() == 1 && watch.ended.empty());
        if (!watch.began.empty()) {
            const BotStay &stay = watch.began[0].stay;
            CHECK(stay.number == 1 && stay.since == Start && Near(stay.seconds, StuckSeconds, step));
            CHECK(Near(stay.movers[0], stay.seconds));
        }

        // A slow drift leaves the place, a small one does not.
        for (const float distance : { 33.0f, 31.0f }) {
            Watch drifts;
            stays.Clear();
            Follow(stays, drifts, 0.0f, 8.0f,
                [distance](float seconds, BotStand &stand) {
                    stand.feet.x = seconds < 4.0f ? 0.0f : distance;
                },
                step);
            CHECK(drifts.began.size() == (distance > 32.0f ? 0u : 1u));
        }

        // With an excuse the time starts again.
        for (const StayExcuse excuse : { StayExcuse::NoWay, StayExcuse::Stands, StayExcuse::Arrived,
                 StayExcuse::Freeze, StayExcuse::Fight }) {
            Watch excused;
            stays.Clear();
            Follow(stays, excused, 0.0f, 8.9f,
                [excuse, step](float seconds, BotStand &stand) {
                    stand.excuse = std::fabs(seconds - 4.0f) < step * 0.5f ? excuse : StayExcuse::None;
                },
                step);
            CHECK(excused.began.empty() && excused.ended.empty());
        }
    }

    // Bots do not disturb each other, and nobody is watched beyond the players.
    BotStays stays;
    Watch watch;
    Follow(stays, watch, 0.0f, 6.0f, Stand, CommandSeconds, MaxPlayers);
    Follow(stays, watch, 0.0f, 6.0f, Stand, CommandSeconds, 1);
    CHECK(watch.began.size() == 2 && watch.began[1].stay.number == 2);
    for (const int nobody : { -1, 0, MaxPlayers + 1 }) {
        Watch none;
        Follow(stays, none, 0.0f, 6.0f, Stand, CommandSeconds, nobody);
        CHECK(none.began.empty() && !stays.End(nobody, StayEnd::Died, Start).ended);
    }
}

// The stay of a bot along a course, as it is told of.
BotStay StayOn(const Course &course) {
    BotStays stays;
    Watch watch;
    Follow(stays, watch, 0.0f, 6.0f, course);
    CHECK(watch.began.size() == 1);
    return watch.began.empty() ? BotStay() : watch.began[0].stay;
}

std::string CauseOn(const Course &course, bool holds = false) {
    return StayCause(StayOn(course), holds);
}

// The clock of a rule that began to run so long after the stay.
Course RuleSince(float began) {
    return [began](float seconds, BotStand &stand) {
        if (seconds < began) {
            stand.clock.reset = StallReset::Moving;
            stand.clock.resetAt = stand.time;
            return;
        }

        stand.clock.rule = StallRule::WalkOn;
        stand.clock.since = Start + began;
        stand.clock.limit = 8.0f;
        stand.clock.reset = StallReset::Moving;
        stand.clock.resetAt = Start + began;
    };
}

Course ResetBy(StallReset reset) {
    return [reset](float, BotStand &stand) {
        stand.clock.reset = reset;
        stand.clock.resetAt = stand.time;
    };
}

void TestCauses() {
    const Course throws = [](float seconds, BotStand &stand) { stand.throwing = seconds < 3.0f; };
    const Course pushes = [](float seconds, BotStand &stand) { stand.keys = seconds < 3.0f; };
    const Course driven = [](float seconds, BotStand &stand) {
        stand.mover = seconds < 3.0f ? BotMover::Unstick : BotMover::Policy;
    };
    CHECK(CauseOn(throws) == "throw");
    CHECK(CauseOn(pushes) == "pushes");
    CHECK(CauseOn(driven) == "driven");
    CHECK(CauseOn(Stand, true) == "holds");
    CHECK(CauseOn(RuleSince(0.5f)) == "rule-late");
    CHECK(CauseOn(RuleSince(1.1f)) == "rule-reset");
    for (const StallReset reset : { StallReset::Moving, StallReset::Keys, StallReset::TookOver, StallReset::Held }) {
        CHECK(CauseOn(ResetBy(reset)) == "rule-reset");
    }

    CHECK(CauseOn(ResetBy(StallReset::Near)) == "rule-off");
    CHECK(CauseOn(Stand) == "unknown");

    // Less than half of the stay is none, nor is what was before it.
    CHECK(CauseOn([](float seconds, BotStand &stand) { stand.keys = seconds < 2.4f; }) == "unknown");
    CHECK(CauseOn([](float, BotStand &stand) {
        stand.clock.reset = StallReset::Keys;
        stand.clock.resetAt = Start - 1.0f;
    }) == "unknown");

    // Of two the first counts.
    const auto both = [](const Course &first, const Course &second) {
        return [first, second](float seconds, BotStand &stand) {
            second(seconds, stand);
            first(seconds, stand);
        };
    };
    CHECK(CauseOn(both(throws, pushes)) == "throw");
    CHECK(CauseOn(both(pushes, driven)) == "pushes");
    CHECK(CauseOn(driven, true) == "driven");
    CHECK(CauseOn(RuleSince(0.5f), true) == "holds");

    // The shares of a stay with some of everything.
    const BotStay stay = StayOn([](float seconds, BotStand &stand) {
        stand.mover = seconds <= 2.0f ? BotMover::Hurry : BotMover::Policy;
        stand.policyKeys = seconds <= 1.0f;
        stand.zbotKeys = seconds > 4.0f;
        stand.keys = seconds <= 0.5f;
        stand.throwing = seconds > 4.5f;
    });
    CHECK(Near(stay.movers[static_cast<std::size_t>(BotMover::Hurry)], 2.0f) && Near(stay.movers[0], 3.0f));
    CHECK(Near(stay.policyKeys, 1.0f) && Near(stay.zbotKeys, 1.0f));
    CHECK(Near(stay.keys, 0.5f) && Near(stay.throwing, 0.5f));
}

void TestEnds() {
    // From the stay's sixth second on the bot follows the course.
    const auto afterStay = [](const Course &course, float seconds) {
        BotStays stays;
        Watch watch;
        Follow(stays, watch, 0.0f, 6.0f, Stand);
        Follow(stays, watch, 6.0f + CommandSeconds, 6.0f + seconds, course);
        CHECK(watch.began.size() == 1);
        return watch;
    };
    struct Case {
        StayExcuse excuse;
        StayEnd how;
    };
    for (const Case &one : { Case { StayExcuse::NoWay, StayEnd::NoWay }, Case { StayExcuse::Stands, StayEnd::Stands },
             Case { StayExcuse::Arrived, StayEnd::Arrived }, Case { StayExcuse::Freeze, StayEnd::Freeze },
             Case { StayExcuse::Fight, StayEnd::Fight } }) {
        // It ends once, and the bot that stays on is not told of again.
        const Watch watch = afterStay(
            [&one](float seconds, BotStand &stand) {
                stand.excuse = seconds >= 7.0f && seconds < 8.0f ? one.excuse : StayExcuse::None;
                stand.mover = BotMover::Hurry;
            },
            20.0f);
        CHECK(watch.ended.size() == 1);
        if (!watch.ended.empty()) {
            CHECK(watch.ended[0].how == one.how && watch.ended[0].stay.number == 1);
            CHECK(Near(watch.ended[0].stay.seconds, 7.0f) && watch.ended[0].mover == BotMover::Hurry);
        }
    }

    // On leaving the place, where it is then; after that it may stay again.
    const bb_vec3 there { 40.0f, 0.0f, 0.0f };
    const Watch moved = afterStay(
        [&there](float seconds, BotStand &stand) {
            stand.feet = seconds >= 7.0f ? there : bb_vec3 {};
            stand.mover = seconds >= 7.0f ? BotMover::WalkOn : BotMover::Policy;
        },
        5.0f);
    CHECK(moved.ended.size() == 1 && moved.began.size() == 1);
    if (!moved.ended.empty()) {
        CHECK(moved.ended[0].how == StayEnd::Moved && moved.ended[0].mover == BotMover::WalkOn);
        CHECK(SamePlace(moved.ended[0].feet, there) && Near(moved.ended[0].stay.seconds, 7.0f));
    }

    // Told from outside, once; a bot that has given no command for long has gone.
    for (const StayEnd how : { StayEnd::Died, StayEnd::Round }) {
        for (const bool late : { false, true }) {
            BotStays stays;
            Watch watch;
            CHECK(!stays.End(Bot, how, Start).ended);
            Follow(stays, watch, 0.0f, 6.0f, Stand);
            const StayNews news = stays.End(Bot, how, Start + (late ? 9.0f : 6.1f));
            CHECK(news.ended && news.how == (late ? StayEnd::Gone : how));
            CHECK(Near(news.stay.seconds, late ? 6.0f : 6.1f));
            CHECK(!stays.End(Bot, how, Start + 6.1f).ended);
        }
    }

    BotStays stays;
    Watch watch;
    Follow(stays, watch, 0.0f, 6.0f, Stand);
    Follow(stays, watch, 8.0f, 14.0f, Stand);
    CHECK(watch.ended.size() == 1 && watch.ended[0].how == StayEnd::Gone && Near(watch.ended[0].stay.seconds, 6.0f));
    CHECK(watch.began.size() == 2 && watch.began[1].stay.number == 2);

    // A new map counts from 1 again.
    stays.Clear();
    Watch next;
    Follow(stays, next, 0.0f, 6.0f, Stand);
    CHECK(next.began.size() == 1 && next.began[0].stay.number == 1 && next.ended.empty());
}

void TestNoWays() {
    const bb_vec3 there { 500.0f, 0.0f, 0.0f };
    const auto fails = [&there](NoWays &noWays, float from, float to, float step, int bot = Bot) {
        int told = 0;
        for (float seconds = from; seconds <= to; seconds += step) {
            told += noWays.Follow(bot, BotSent::Lead, there, false, Start + seconds) ? 1 : 0;
        }

        return told;
    };
    NoWays once;
    CHECK(!once.Follow(Bot, BotSent::Lead, there, false, Start));
    CHECK(fails(once, 0.0f, 1.4f, 0.1f) == 0);

    NoWays between;
    CHECK(fails(between, 0.0f, 1.4f, 0.1f) == 0);
    CHECK(!between.Follow(Bot, BotSent::Lead, there, true, Start + 1.45f));
    CHECK(fails(between, 1.5f, 2.9f, 0.1f) == 0);

    NoWays told;
    CHECK(fails(told, 0.0f, 10.0f, 0.1f) == 1 && fails(told, 0.0f, 10.0f, 0.1f, Bot + 1) == 0);
    told.Clear();
    CHECK(fails(told, 0.0f, 10.0f, 0.1f) == 1);

    // Asked for once a second, as while ZBot's path is followed instead, which is
    // another destination with a way.
    NoWays rarely;
    int count = 0;
    for (int second = 0; second < 4; second++) {
        const float time = Start + static_cast<float>(second);
        count += rarely.Follow(Bot, BotSent::Lead, there, false, time) ? 1 : 0;
        CHECK(!rarely.Follow(Bot, BotSent::ZBot, bb_vec3 {}, true, time + 0.5f));
    }

    CHECK(count == 1);

    // Another destination and a long silence start anew, a small step does not.
    NoWays moves;
    for (const float step : { 60.0f, 70.0f }) {
        moves.Clear();
        CHECK(!moves.Follow(Bot, BotSent::Lead, there, false, Start));
        CHECK(moves.Follow(Bot, BotSent::Lead, { there.x + step, 0.0f, 0.0f }, false, Start + 1.6f) == (step < 64.0f));
    }

    moves.Clear();
    CHECK(!moves.Follow(Bot, BotSent::Lead, there, false, Start));
    CHECK(!moves.Follow(Bot, BotSent::Lead, there, false, Start + 10.5f));
    CHECK(!moves.Follow(Bot, BotSent::Nowhere, there, false, Start + 12.5f));
    CHECK(!moves.Follow(0, BotSent::Lead, there, false, Start) && !moves.Follow(0, BotSent::Lead, there, false, 60.0f));

    // No more than there may be.
    NoWays many;
    std::size_t logged = 0;
    for (std::size_t place = 0; place <= MaxNoWays; place++) {
        const bb_vec3 to { static_cast<float>(place) * 100.0f, 0.0f, 0.0f };
        many.Follow(Bot, BotSent::Lead, to, false, Start);
        logged += many.Follow(Bot, BotSent::Lead, to, false, Start + 1.5f) ? 1 : 0;
    }

    CHECK(logged == MaxNoWays);
}

// The game that navtool reads from these lines.
navtool::NavGame ReadLines(const std::string &map, const std::vector<std::string> &lines, bool &read) {
    const std::string path = g_scratch + "/bot_watch.log";
    std::string text = "bot_brain: " + MapLine(map, 0x97408A07u, 3, 0x5B1F09C2u) + "\n";
    for (const std::string &line : lines) {
        CHECK(line.size() <= MaxLineLength && line.find('\n') == std::string::npos);
        text += "bot_brain: " + line + "\n";
    }

    std::FILE *file = std::fopen(path.c_str(), "wb");
    CHECK(file != nullptr);
    if (file != nullptr) {
        CHECK(std::fwrite(text.data(), 1, text.size(), file) == text.size());
        std::fclose(file);
    }

    std::vector<navtool::NavGame> games;
    std::string error;
    read = navtool::ReadNavGames(path, games, error) && games.size() == 1;
    CHECK(read);
    return read ? games[0] : navtool::NavGame();
}

void TestRound() {
    RoundTally tally;
    CHECK(tally.Line("de_test", 1).empty());
    // Frames before the first command, as in the freeze period, do not count.
    tally.Frame(Start - 3.0f);
    tally.Frame(Start);
    CHECK(tally.Line("de_test", 1).empty());
    constexpr int Frames = 1000;
    constexpr float FrameSeconds = 0.01f;
    constexpr int OtherBot = 7;
    for (int frame = 0; frame <= Frames; frame++) {
        const float seconds = static_cast<float>(frame) * FrameSeconds;
        if (frame > 0) {
            tally.Frame(Start + seconds);
        }

        // Two seconds of each three it hurries, from the start.
        const BotMover mover = std::fmod(seconds, 3.0f) < 2.0f ? BotMover::Hurry : BotMover::Policy;
        tally.Command(Bot, true, Start + seconds, mover, frame % 3 == 0, seconds < 1.0f);
    }

    // One that dies and is back later; the time between counts only half a second.
    tally.Command(OtherBot, false, Start + 1.0f, BotMover::Route, true, false);
    tally.Command(OtherBot, false, Start + 1.2f, BotMover::Route, true, false);
    tally.Command(OtherBot, false, Start + 3.2f, BotMover::Route, true, false);
    tally.Command(0, true, Start, BotMover::Route, true, true);
    tally.Command(MaxPlayers + 1, true, Start, BotMover::Route, true, true);
    tally.Frame(Start + 10.25f);
    tally.Throws(4);
    tally.Blinded(2);
    tally.Blinded(1);
    tally.Stay();
    const std::string line = tally.Line("de_test", 7);
    CHECK(line
        == "round de_test 7 bots 2 lived 10.7 s game 10.2 s frames 1001 longest 0.250 s decisions 337 lived-t "
           "10.0 s decisions-t 334 throws 4 blinded 3 noway 1.0 s stays 1 movers policy 3.0 s 3, hurry 7.0 s 4, route 0.7 s 1");

    bool read = false;
    const navtool::NavGame game = ReadLines("de_test", { line, line }, read);
    CHECK(game.rounds == 2 && game.stats.malformed == 0);
    double moved = 0.0;
    for (const auto &[mover, share] : game.movers) {
        moved += share.seconds;
    }

    CHECK(std::fabs(moved - game.lived) < 0.3 && std::fabs(game.lived - 21.4) < 0.01);
    CHECK(game.bySide && std::fabs(game.livedT - 20.0) < 0.01 && game.decisionsT == 668.0);
    CHECK(game.decisions == 674.0 && game.frames == 2002.0 && game.throws == 8 && game.blinded == 6);
    CHECK(std::fabs(game.noWay - 2.0) < 0.01 && game.movers.count("other") == 0);

    tally.Clear();
    CHECK(tally.Line("de_test", 8).empty());

    // While the log is off nobody counts: that is no frame, and no time of the game.
    tally.Command(Bot, true, Start, BotMover::Policy, true, false);
    tally.Frame(Start);
    tally.Frame(Start + 0.2f);
    tally.Command(Bot, true, Start + 0.2f, BotMover::Policy, true, false);
    tally.Frame(Start + 30.0f);
    tally.Frame(Start + 30.1f);
    CHECK(tally.Line("de_test", 9).find(" game 0.3 s frames 2 longest 0.200 s ") != std::string::npos);
}

// The names that a map may give, with all that would break a line.
std::string HostileName() {
    std::string name;
    while (name.size() < 2 * MaxWordLength) {
        name += "\"%s\n\r(x) \xE4";
    }

    return name;
}

void TestStayLines() {
    const std::string hostile = HostileName();
    const std::string map = LogWord(hostile.c_str());
    CHECK(map.size() == MaxWordLength);
    CHECK(LogWord(nullptr) == "_" && LogWord("") == "_" && LogWord("func_door") == "func_door");
    CHECK(LogWord("a b%c\"d(e)f") == "a_b_c_d_e_f" && LogWord("*12/x.y,z:w+v-u") == "_12/x.y,z:w+v-u");

    struct Case {
        const char *cause;
        Course course;
        bool holds;
    };
    const Case cases[] = {
        { "throw", [](float, BotStand &stand) { stand.throwing = true; }, false },
        { "pushes", [](float, BotStand &stand) { stand.keys = true; }, false },
        { "driven", [](float, BotStand &stand) { stand.mover = BotMover::Route; }, false },
        { "holds", Stand, true },
        { "rule-late", RuleSince(0.0f), false },
        { "rule-reset", ResetBy(StallReset::Keys), false },
        { "rule-off", ResetBy(StallReset::Near), false },
        { "unknown", Stand, false },
    };
    const bb_vec3 farAway { -32768.0f, -32768.0f, -32768.0f };
    std::vector<std::string> lines;
    std::vector<bb_vec3> places;
    for (const Case &one : cases) {
        // The longest numbers there are.
        const bb_vec3 at { -32000.0f + 100.0f * static_cast<float>(places.size()), -32000.0f, -32000.0f };
        places.push_back(at);
        BotStay stay = StayOn([&](float seconds, BotStand &stand) {
            stand.feet = at;
            stand.policyKeys = true;
            stand.zbotKeys = true;
            one.course(seconds, stand);
        });
        constexpr int FirstNumber = 1000000;
        stay.number = FirstNumber + static_cast<int>(places.size());
        StayFacts facts;
        facts.goal = farAway;
        facts.holds = one.holds;
        facts.sent = BotSent::Hostage;
        facts.left = 32768.0f;
        facts.next = farAway;
        facts.move = 3;
        facts.front = hostile.c_str();
        const std::string line = StuckLine(map, stay, facts);
        CHECK(Contains(line, std::string(" cause ") + one.cause + " "));
        CHECK(Contains(line, one.holds ? " place hold " : " place way "));
        CHECK(Contains(line, std::string(one.cause) == "pushes" ? " pushing 5.0 s to " : " standing 5.0 s to "));
        CHECK(line.size() <= MaxLineLength);
        lines.push_back(line);
        StayNews news;
        news.ended = true;
        news.stay = stay;
        news.stay.seconds = 8.4f;
        news.how = StayEnd::Moved;
        news.mover = BotMover::WalkOn;
        news.feet = farAway;
        lines.push_back(UnstuckLine(map, news));
        CHECK(Contains(lines.back(), " after 8.4 s how moved by walk-on at (-32768 -32768 -32768)"));
    }

    bool read = false;
    const navtool::NavGame game = ReadLines(map, lines, read);
    CHECK(game.map == map && game.crc == 0x97408A07u && game.graph == 0x5B1F09C2u && game.ways == 3);
    CHECK(game.stats.malformed == 0 && game.stays == static_cast<int>(places.size()));
    CHECK(game.places.size() == places.size());
    for (std::size_t index = 0; index < game.places.size() && index < places.size(); index++) {
        const navtool::NavPlace &place = game.places[index];
        CHECK(SamePlace(place.from, places[index]) && SamePlace(place.to, farAway));
        CHECK(PlaceDetail(place) == cases[index].cause && Near(place.seconds, 8.4f));
    }

    // A line with short words has every key.
    BotStay stay = StayOn(RuleSince(0.2f));
    StayFacts facts;
    facts.goal = { 700.0f, -1144.0f, -415.0f };
    facts.next = { 650.4f, -1120.0f, -415.0f };
    facts.sent = BotSent::Lead;
    facts.left = 312.4f;
    CHECK(StuckLine("de_nuke", stay, facts)
        == "stuck de_nuke (0 0 0) standing 5.0 s to (700 -1144 -415) stay 1 cause rule-late place way sent lead "
           "left 312 next (650 -1120 -415) move walk on ground by policy share 100 asked 0 keys 0 zbot 0 throw 0 "
           "rule walk-on clock 4.8/8.0 reset moving front none");

    // Numbers no map has do not reach the text.
    const float infinite = HUGE_VALF;
    facts.next = { infinite, -infinite, std::nanf("") };
    facts.left = infinite;
    CHECK(Contains(StuckLine("de_nuke", stay, facts), " left 0 next (0 0 0) "));
}

void TestMoveLines() {
    bb_route_event event {};
    event.kind = BB_ROUTE_EVENT_FAILED;
    event.move = 3;
    event.cause = BB_ROUTE_CAUSE_TIME;
    event.from = { 1368.0f, 2440.0f, 34.0f };
    event.to = { 1352.0f, 2424.0f, 94.0f };
    event.seconds = 3.4f;
    event.at = { 1367.0f, 2438.0f, 34.0f };
    const std::string move = bb_route_move_name(event.move);
    const std::string head = " de_dust2 (1368 2440 34) -> (1352 2424 94) " + move;
    // A break has no tries.
    CHECK(MoveLine("de_dust2", event, true)
        == "failed" + head + " time after 3.4 s enemy yes at (1367 2438 34)");
    event.attempt.known = 1;
    CHECK(MoveLine("de_dust2", event, false)
        == "failed" + head + " time after 3.4 s enemy no tries 0 at (1367 2438 34)");
    event.attempt.tries = 2;
    event.attempt.took_off = { 1370.0f, 2441.0f, 34.0f };
    event.attempt.speed = 92.0f;
    event.attempt.rest = 1.3f;
    event.attempt.rose = 58.0f;
    const std::string inAir = MoveLine("de_dust2", event, false);
    CHECK(inAir
        == "failed" + head + " time after 3.4 s enemy no tries 2 took-off (1370 2441 34) speed 92 rest 1.3 "
                             "rose 58/60 at (1367 2438 34)");
    event.attempt.touched = 1;
    event.attempt.touch = event.at;
    const std::string low = MoveLine("de_dust2", event, false);
    CHECK(Contains(low, " rose 58/60 touched (1367 2438 34) at (1367 2438 34)"));
    event.attempt.rose = 63.0f;
    const std::string fellShort = MoveLine("de_dust2", event, false);
    event.kind = BB_ROUTE_EVENT_LANDED;
    event.attempt.rose = -200.0f;
    const std::string landed = MoveLine("de_dust2", event, false);
    CHECK(Contains(landed, "landed" + head + " after 3.4 s enemy no tries 2 ") && Contains(landed, " rose -200/60 "));
    event.kind = BB_ROUTE_EVENT_FAILED;
    event.cause = BB_ROUTE_CAUSE_WAITED;
    event.attempt.tries = 0;
    const std::string waited = MoveLine("de_dust2", event, false);
    const std::string noWay =
        NoWayLine("de_dust2", { 632.0f, -1144.0f, -415.0f }, { 100.0f, 200.0f, -300.0f }, BotSent::Bomb);
    CHECK(noWay == "noway de_dust2 (632 -1144 -415) to (100 200 -300) sent bomb");

    const LogPairs settings = { { "log", "2" }, { "model", "1a2b3c4d" }, { "temperature", "0.85" } };
    const std::string set = SettingsLine("de_dust2", settings);
    CHECK(set == "settings de_dust2 log 2 model 1a2b3c4d temperature 0.85");
    constexpr std::uint32_t LargestStart = 16777216;
    const std::string start = StartLine("de_dust2", LargestStart);
    CHECK(start == "start de_dust2 seed 16777216");
    bool read = false;
    const navtool::NavGame game =
        ReadLines("de_dust2", { set, start, inAir, low, fellShort, landed, waited, noWay }, read);
    CHECK(game.stats.malformed == 0 && game.settings == settings && !game.settingsChanged && game.landings);
    const auto moves = game.moves.find(move);
    CHECK(moves != game.moves.end());
    if (moves != game.moves.end()) {
        CHECK(moves->second.landed == 1 && moves->second.failed == 3 && moves->second.waited == 1);
        CHECK(std::fabs(moves->second.lost - 4 * 3.4) < 0.01);
    }

    std::vector<std::string> details;
    for (const navtool::NavPlace &place : game.places) {
        details.push_back(PlaceDetail(place));
    }

    // What failed rose too little, was still in the air, came down short or stayed.
    const std::vector<std::string> expected = { move + " time: low 2, short 1", move, move + " waited: stayed 1",
        "bomb" };
    CHECK(details == expected);
}

void TestLimits() {
    // Pairs that do not fit are left out whole.
    LogPairs settings;
    for (int index = 0; index < 60; index++) {
        settings.emplace_back("key", std::string(MaxWordLength, 'x'));
    }

    const std::string line = SettingsLine("de_test", settings);
    CHECK(line.size() <= MaxLineLength && line.size() > MaxLineLength - MaxWordLength - 8);
    CHECK(line.substr(line.size() - MaxWordLength) == std::string(MaxWordLength, 'x'));

    // Known values of the checksum.
    const std::string text = "foobar";
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(text.data());
    CHECK(Checksum(nullptr, 0) == 0x811C9DC5u && Checksum(bytes, 1) == Checksum(bytes, 1));
    CHECK(Checksum(bytes, text.size()) == 0xBF9CF968u);
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: bot_watch_tests <scratch directory>\n");
        return 2;
    }

    g_scratch = argv[1];
    TestStays();
    TestCauses();
    TestEnds();
    TestNoWays();
    TestRound();
    TestStayLines();
    TestMoveLines();
    TestLimits();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d log check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("bot watch: all checks passed");
    return 0;
}
