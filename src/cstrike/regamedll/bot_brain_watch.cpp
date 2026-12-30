#include "bot_brain_watch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace cse::botbrain_watch {

namespace {

// Half of a stay, from which on something counts as its cause.
constexpr float HalfShare = 0.5f;

constexpr std::array<const char *, BotMoverCount> MoverNames = { "policy", "hurry", "edge", "walk-on", "unstick",
    "route", "fetch", "regroup", "errand", "talk", "task", "zbot", "throw" };
constexpr std::array<const char *, 7> RuleNames = { "none", "blocked", "opening", "hurry", "far", "bomb", "walk-on" };
constexpr std::array<const char *, 7> ResetNames = { "none", "moving", "keys", "near", "took-over", "held", "freeze" };
constexpr std::array<const char *, BotSentCount> SentNames = { "nowhere", "lead", "bomb", "hostage", "zbot" };
constexpr std::array<const char *, 9> EndNames = { "moved", "noway", "stands", "arrived", "freeze", "fight", "died",
    "round", "gone" };

template <std::size_t Count, typename Value>
const char *NameOf(const std::array<const char *, Count> &names, Value value) {
    const std::size_t index = static_cast<std::size_t>(value);
    return index < names.size() ? names[index] : "unknown";
}

const char *CauseName(std::int32_t cause) {
    switch (cause) {
    case BB_ROUTE_CAUSE_TIME:
        return "time";
    case BB_ROUTE_CAUSE_WAITED:
        return "waited";
    case BB_ROUTE_CAUSE_TURNED_BACK:
        return "turned-back";
    case BB_ROUTE_CAUSE_JUMPED_OFF:
        return "jumped-off";
    default:
        return "unknown";
    }
}

bool IsPlayer(int bot) {
    return bot >= 1 && bot <= MaxPlayers;
}

float Distance(const bb_vec3 &a, const bb_vec3 &b) {
    const float x = a.x - b.x;
    const float y = a.y - b.y;
    const float z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}

// A coordinate or a distance in whole units.
std::string Whole(float value) {
    // No map is larger.
    constexpr float Bound = 32768.0f;
    return std::to_string(std::isfinite(value) ? std::lround(std::clamp(value, -Bound, Bound)) : 0L);
}

std::string PlaceText(const bb_vec3 &place) {
    return "(" + Whole(place.x) + " " + Whole(place.y) + " " + Whole(place.z) + ")";
}

std::string Decimal(double value, int digits) {
    constexpr double Bound = 1.0e6;
    constexpr std::size_t MaxLength = 32;
    char text[MaxLength];
    std::snprintf(text, sizeof(text), "%.*f", digits, std::isfinite(value) ? std::clamp(value, -Bound, Bound) : 0.0);
    return text;
}

// Seconds as most lines give them.
std::string Tenths(double seconds) {
    return Decimal(seconds, 1);
}

std::string Hex(std::uint32_t value) {
    constexpr std::size_t MaxLength = 16;
    char text[MaxLength];
    std::snprintf(text, sizeof(text), "%08x", static_cast<unsigned int>(value));
    return text;
}

// Adds a key with its value to a line, unless that would make it too long: a reader
// has no use for half a pair.
void AddPair(std::string &line, const char *key, const std::string &value) {
    const std::size_t length = 1 + std::strlen(key) + 1 + value.size();
    if (line.size() + length <= MaxLineLength) {
        line.append(" ").append(key).append(" ").append(value);
    }
}

// What part of a stay something held, in per cent.
std::string Percent(const BotStay &stay, float seconds) {
    constexpr float Whole100 = 100.0f;
    const float share = stay.seconds > 0.0f ? std::clamp(seconds / stay.seconds, 0.0f, 1.0f) : 0.0f;
    return Whole(Whole100 * share);
}

BotMover LongestMover(const BotStay &stay) {
    const auto longest = std::max_element(stay.movers.begin(), stay.movers.end());
    return static_cast<BotMover>(longest - stay.movers.begin());
}

bool IsHalf(const BotStay &stay, float seconds) {
    return seconds >= HalfShare * stay.seconds;
}

StayEnd EndOf(StayExcuse excuse) {
    switch (excuse) {
    case StayExcuse::NoWay:
        return StayEnd::NoWay;
    case StayExcuse::Arrived:
        return StayEnd::Arrived;
    case StayExcuse::Freeze:
        return StayEnd::Freeze;
    case StayExcuse::Fight:
        return StayEnd::Fight;
    case StayExcuse::None:
    case StayExcuse::Stands:
        break;
    }

    return StayEnd::Stands;
}

} // namespace

StayNews BotStays::Follow(int bot, const BotStand &stand) {
    // A bot within a player's width of one place for longer than anything that frees
    // blocked bots takes is one nothing helped.
    constexpr float StuckRadius = 32.0f;
    constexpr float StuckSeconds = 5.0f;
    StayNews news;
    if (!IsPlayer(bot)) {
        return news;
    }

    Watched &watched = m_bots[static_cast<std::size_t>(bot)];
    const float elapsed = stand.time - watched.lastTime;
    const bool lost = !watched.known || elapsed < 0.0f || elapsed > MaxCommandGap;
    if (lost || Distance(stand.feet, watched.stay.place) > StuckRadius) {
        if (lost) {
            news = End(bot, StayEnd::Gone, stand.time);
        } else if (watched.open) {
            news.ended = true;
            news.stay = watched.stay;
            news.stay.seconds = stand.time - watched.stay.since;
            news.how = StayEnd::Moved;
            news.mover = stand.mover;
            news.feet = stand.feet;
        }

        watched = Watched();
        watched.known = true;
        watched.lastTime = stand.time;
        watched.lastFeet = stand.feet;
        watched.lastMover = stand.mover;
        watched.stay.place = stand.feet;
        watched.stay.since = stand.time;
        return news;
    }

    watched.lastTime = stand.time;
    watched.lastFeet = stand.feet;
    watched.lastMover = stand.mover;
    BotStay &stay = watched.stay;
    if (stand.excuse != StayExcuse::None) {
        if (watched.open) {
            news.ended = true;
            news.stay = stay;
            news.stay.seconds = stand.time - stay.since;
            news.how = EndOf(stand.excuse);
            news.mover = stand.mover;
            news.feet = stand.feet;
            watched.open = false;
        }

        // The time starts again; the place too, unless it was told of.
        const bb_vec3 place = watched.reported ? stay.place : stand.feet;
        stay = BotStay();
        stay.place = place;
        stay.since = stand.time;
        return news;
    }

    stay.movers[static_cast<std::size_t>(stand.mover)] += elapsed;
    stay.policyKeys += stand.policyKeys ? elapsed : 0.0f;
    stay.keys += stand.keys ? elapsed : 0.0f;
    stay.zbotKeys += stand.zbotKeys ? elapsed : 0.0f;
    stay.throwing += stand.throwing ? elapsed : 0.0f;
    stay.clock = stand.clock;
    stay.seconds = stand.time - stay.since;
    if (watched.reported || stay.seconds < StuckSeconds) {
        return news;
    }

    watched.reported = true;
    watched.open = true;
    m_count++;
    stay.number = m_count;
    news.began = true;
    news.stay = stay;
    return news;
}

StayNews BotStays::End(int bot, StayEnd how, float time) {
    StayNews news;
    if (!IsPlayer(bot)) {
        return news;
    }

    Watched &watched = m_bots[static_cast<std::size_t>(bot)];
    if (watched.known && watched.open) {
        const float elapsed = time - watched.lastTime;
        const bool gone = how == StayEnd::Gone || elapsed < 0.0f || elapsed > MaxCommandGap;
        news.ended = true;
        news.stay = watched.stay;
        news.stay.seconds = (gone ? watched.lastTime : time) - watched.stay.since;
        news.how = gone ? StayEnd::Gone : how;
        news.mover = watched.lastMover;
        news.feet = watched.lastFeet;
    }

    watched = Watched();
    return news;
}

void BotStays::Clear() {
    m_bots = {};
    m_count = 0;
}

bool NoWays::Follow(int bot, BotSent sent, const bb_vec3 &to, bool found, float time) {
    // Two plans of a route: one from the middle of a fall fails once.
    constexpr float NoWaySeconds = 1.5f;
    // Destinations nearer to each other than this are one; a route plans anew for one
    // that moved further.
    static constexpr float SamePlaceDistance = 64.0f;
    // While a bot follows ZBot's path instead it asks only now and then.
    constexpr float ForgetSeconds = 10.0f;
    const std::size_t index = static_cast<std::size_t>(sent);
    if (!IsPlayer(bot) || sent == BotSent::Nowhere || index >= BotSentCount) {
        return false;
    }

    Search &search = m_searches[static_cast<std::size_t>(bot)][index];
    if (found) {
        search = Search();
        return false;
    }

    const float elapsed = time - search.lastTime;
    if (!search.failing || elapsed < 0.0f || elapsed > ForgetSeconds || Distance(to, search.to) > SamePlaceDistance) {
        search.failing = true;
        search.to = to;
        search.since = time;
    }

    search.lastTime = time;
    const auto isNear = [&to](const bb_vec3 &told) { return Distance(told, to) <= SamePlaceDistance; };
    if (time - search.since < NoWaySeconds || m_told.size() >= MaxNoWays
        || std::any_of(m_told.begin(), m_told.end(), isNear)) {
        return false;
    }

    m_told.push_back(to);
    return true;
}

void NoWays::Clear() {
    m_searches = {};
    m_told.clear();
}

void RoundTally::Frame(float time) {
    // The engine lets no frame be longer than 0.25 s. In a longer gap nobody counted, as
    // while the log or the brain is off.
    constexpr float MaxFrameGap = 0.5f;
    const float elapsed = time - m_frameTime;
    if (m_began && m_hasFrame && elapsed >= 0.0f && elapsed <= MaxFrameGap) {
        m_frames++;
        m_game += elapsed;
        m_longest = std::max(m_longest, elapsed);
    }

    m_hasFrame = true;
    m_frameTime = time;
}

void RoundTally::Command(int bot, bool terrorist, float time, BotMover mover, bool decided, bool noWay) {
    if (!IsPlayer(bot)) {
        return;
    }

    m_began = true;
    Player &player = m_players[static_cast<std::size_t>(bot)];
    const float elapsed = player.known ? std::clamp(time - player.lastTime, 0.0f, MaxCommandGap) : 0.0f;
    Share &share = m_movers[static_cast<std::size_t>(mover)];
    share.seconds += elapsed;
    share.times += !player.known || player.mover != mover ? 1 : 0;
    m_lived += elapsed;
    m_livedT += terrorist ? elapsed : 0.0f;
    m_noWay += noWay ? elapsed : 0.0f;
    m_decisions += decided ? 1 : 0;
    m_decisionsT += decided && terrorist ? 1 : 0;
    player.known = true;
    player.lastTime = time;
    player.mover = mover;
}

void RoundTally::Blinded(int count) {
    m_blinded += count;
}

void RoundTally::Throws(int count) {
    m_throws += count;
}

void RoundTally::Stay() {
    m_stays++;
}

std::string RoundTally::Line(const std::string &map, int round) const {
    constexpr int FrameDigits = 3;
    if (!(m_lived > 0.0)) {
        return std::string();
    }

    const auto bots =
        std::count_if(m_players.begin(), m_players.end(), [](const Player &player) { return player.known; });
    std::string line = "round " + map + " " + std::to_string(round);
    AddPair(line, "bots", std::to_string(bots));
    AddPair(line, "lived", Tenths(m_lived) + " s");
    AddPair(line, "game", Tenths(m_game) + " s");
    AddPair(line, "frames", std::to_string(m_frames));
    AddPair(line, "longest", Decimal(static_cast<double>(m_longest), FrameDigits) + " s");
    AddPair(line, "decisions", std::to_string(m_decisions));
    AddPair(line, "lived-t", Tenths(m_livedT) + " s");
    AddPair(line, "decisions-t", std::to_string(m_decisionsT));
    AddPair(line, "throws", std::to_string(m_throws));
    AddPair(line, "blinded", std::to_string(m_blinded));
    AddPair(line, "noway", Tenths(m_noWay) + " s");
    AddPair(line, "stays", std::to_string(m_stays));
    std::string movers;
    for (std::size_t mover = 0; mover < m_movers.size(); mover++) {
        const Share &share = m_movers[mover];
        if (share.times > 0) {
            movers += std::string(movers.empty() ? "" : ", ") + MoverNames[mover] + " " + Tenths(share.seconds) + " s "
                + std::to_string(share.times);
        }
    }

    AddPair(line, "movers", movers);
    return line;
}

void RoundTally::Clear() {
    *this = RoundTally();
}

const char *StayCause(const BotStay &stay, bool holds) {
    // A bot of 250 units a second stops in less.
    constexpr float ClockStartSeconds = 1.0f;
    if (IsHalf(stay, stay.throwing)) {
        return "throw";
    }

    if (IsHalf(stay, stay.keys)) {
        return "pushes";
    }

    for (std::size_t mover = 0; mover < stay.movers.size(); mover++) {
        if (static_cast<BotMover>(mover) != BotMover::Policy && IsHalf(stay, stay.movers[mover])) {
            return "driven";
        }
    }

    if (holds) {
        return "holds";
    }

    const StallClock &clock = stay.clock;
    if (clock.rule != StallRule::None && clock.since - stay.since <= ClockStartSeconds) {
        return "rule-late";
    }

    const bool resets = clock.reset == StallReset::Moving || clock.reset == StallReset::Keys
        || clock.reset == StallReset::TookOver || clock.reset == StallReset::Held;
    if (resets && clock.resetAt >= stay.since) {
        return "rule-reset";
    }

    return clock.reset == StallReset::Near ? "rule-off" : "unknown";
}

std::string LogWord(const char *name) {
    constexpr char Others[] = "_.,:/+-";
    std::string word = name != nullptr ? std::string(name).substr(0, MaxWordLength) : std::string();
    for (char &letter : word) {
        const bool plain = (letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z')
            || (letter >= '0' && letter <= '9');
        if (!plain && std::strchr(Others, letter) == nullptr) {
            letter = '_';
        }
    }

    return word.empty() ? "_" : word;
}

std::uint32_t Checksum(const std::uint8_t *data, std::size_t size) {
    constexpr std::uint32_t Start = 2166136261u;
    constexpr std::uint32_t Prime = 16777619u;
    std::uint32_t sum = Start;
    for (std::size_t index = 0; index < size; index++) {
        sum = (sum ^ data[index]) * Prime;
    }

    return sum;
}

std::string MapLine(const std::string &map, std::uint32_t crc, int ways, std::uint32_t graph) {
    return "map " + map + " crc " + Hex(crc) + " ways " + std::to_string(ways) + " graph " + Hex(graph);
}

std::string SettingsLine(const std::string &map, const LogPairs &settings) {
    std::string line = "settings " + map;
    for (const auto &[key, value] : settings) {
        AddPair(line, LogWord(key.c_str()).c_str(), LogWord(value.c_str()));
    }

    return line;
}

std::string StartLine(const std::string &map, std::uint32_t start) {
    return "start " + map + " seed " + std::to_string(start);
}

std::string StuckLine(const std::string &map, const BotStay &stay, const StayFacts &facts) {
    const BotMover longest = LongestMover(stay);
    const StallClock &clock = stay.clock;
    const float now = stay.since + stay.seconds;
    const float ran = clock.rule != StallRule::None ? now - clock.since : 0.0f;
    const float limit = clock.rule != StallRule::None ? clock.limit : 0.0f;
    std::string line = "stuck " + map + " " + PlaceText(stay.place)
        + (IsHalf(stay, stay.keys) ? " pushing " : " standing ") + Tenths(stay.seconds) + " s to "
        + PlaceText(facts.goal);
    AddPair(line, "stay", std::to_string(stay.number));
    AddPair(line, "cause", StayCause(stay, facts.holds));
    AddPair(line, "place", facts.holds ? "hold" : "way");
    AddPair(line, "sent", NameOf(SentNames, facts.sent));
    AddPair(line, "left", Whole(facts.left));
    AddPair(line, "next", PlaceText(facts.next));
    AddPair(line, "move", bb_route_move_name(facts.move));
    AddPair(line, "on", LogWord(facts.on));
    AddPair(line, "by", NameOf(MoverNames, longest));
    AddPair(line, "share", Percent(stay, stay.movers[static_cast<std::size_t>(longest)]));
    AddPair(line, "asked", Percent(stay, stay.policyKeys));
    AddPair(line, "keys", Percent(stay, stay.keys));
    AddPair(line, "zbot", Percent(stay, stay.zbotKeys));
    AddPair(line, "throw", Percent(stay, stay.throwing));
    AddPair(line, "rule", NameOf(RuleNames, clock.rule));
    AddPair(line, "clock", Tenths(ran) + "/" + Tenths(limit));
    AddPair(line, "reset", NameOf(ResetNames, clock.reset));
    AddPair(line, "front", LogWord(facts.front));
    return line;
}

std::string UnstuckLine(const std::string &map, const StayNews &news) {
    std::string line = "unstuck " + map + " " + PlaceText(news.stay.place);
    AddPair(line, "stay", std::to_string(news.stay.number));
    AddPair(line, "after", Tenths(news.stay.seconds) + " s");
    AddPair(line, "how", NameOf(EndNames, news.how));
    AddPair(line, "by", NameOf(MoverNames, news.mover));
    AddPair(line, "at", PlaceText(news.feet));
    return line;
}

std::string MoveLine(const std::string &map, const bb_route_event &event, bool enemy) {
    const bool landed = event.kind == BB_ROUTE_EVENT_LANDED;
    std::string line = std::string(landed ? "landed " : "failed ") + map + " " + PlaceText(event.from) + " -> "
        + PlaceText(event.to) + " " + bb_route_move_name(event.move);
    if (!landed) {
        line += std::string(" ") + CauseName(event.cause);
    }

    line += " after " + Tenths(event.seconds) + " s enemy " + (enemy ? "yes" : "no");
    const bb_route_attempt &attempt = event.attempt;
    if (attempt.known != 0) {
        AddPair(line, "tries", std::to_string(attempt.tries));
    }

    if (attempt.known != 0 && attempt.tries > 0) {
        AddPair(line, "took-off", PlaceText(attempt.took_off));
        AddPair(line, "speed", Whole(attempt.speed));
        AddPair(line, "rest", Tenths(attempt.rest));
        AddPair(line, "rose", Whole(attempt.rose) + "/" + Whole(event.to.z - event.from.z));
        if (attempt.touched != 0) {
            AddPair(line, "touched", PlaceText(attempt.touch));
        }
    }

    AddPair(line, "at", PlaceText(event.at));
    return line;
}

std::string NoWayLine(const std::string &map, const bb_vec3 &from, const bb_vec3 &to, BotSent sent) {
    return "noway " + map + " " + PlaceText(from) + " to " + PlaceText(to) + " sent " + NameOf(SentNames, sent);
}

} // namespace cse::botbrain_watch
