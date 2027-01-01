#pragma once

// What the log of bot_brain_nav_log tells of learned bots: where one stays though
// its route leads on, and why; which destinations have no way; what a round came to;
// and the text of its lines. No engine headers, and nothing here is read back into a
// bot's command: bot_brain_nav.cpp gathers the facts and prints.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <botbrain/botbrain.h>

namespace cse::botbrain_watch {

// A line of the log has no more characters than this, and a word in it no more than
// that.
constexpr std::size_t MaxLineLength = 480;
constexpr std::size_t MaxWordLength = 64;
// Players have the entity indexes from 1 to this; others are ignored.
constexpr int MaxPlayers = 32;
// The longest time between two commands of a bot that is alive and watched.
constexpr float MaxCommandGap = 0.5f;
// Destinations without a way that a map logs.
constexpr std::size_t MaxNoWays = 64;

// Who has the bot's movement at a command.
enum class BotMover : std::uint8_t {
    Policy = 0,
    Hurry,       // the keys were set to hurry through a quiet place
    Edge,        // held back from a pit
    WalkOn,      // a stall rule, along the bot's route
    Unstick,     // a stall rule, by ZBot
    Route,       // the route steers
    Fetch,       // runs to a dropped bomb
    Regroup,     // waits for its team before a retake, or for hostages
    Errand,      // the last stretch to a hostage or into the rescue zone
    Talk,        // to a hostage
    Task,        // ZBot, to finish what it is about
    ZBot,        // ZBot runs the bot outright
    Throw,       // the rules for throws, while it throws a grenade
};

constexpr std::size_t BotMoverCount = 13;

// The rule that moves on a bot that stands, whose clock runs.
enum class StallRule : std::uint8_t { None = 0, Blocked, Opening, Hurry, Far, Bomb, WalkOn };

// What last kept that clock at zero.
enum class StallReset : std::uint8_t {
    None = 0,
    Moving,      // the bot moved
    Keys,        // the policy pressed a movement key
    Near,        // its goal is near and ZBot stands too
    TookOver,    // a rule moved it
    Held,        // something other than the policy had the bot
    Freeze,
};

// Who chose the bot's destination.
enum class BotSent : std::uint8_t { Nowhere = 0, Lead, Bomb, Hostage, ZBot };

constexpr std::size_t BotSentCount = 5;

// Why a bot need not get on; None when it should.
enum class StayExcuse : std::uint8_t { None = 0, NoWay, Stands, Arrived, Freeze, Fight };

// What ended a stay.
enum class StayEnd : std::uint8_t { Moved = 0, NoWay, Stands, Arrived, Freeze, Fight, Died, Round, Gone };

struct StallClock {
    StallRule rule = StallRule::None;
    // With a rule: since when its clock runs, and at how many seconds it acts.
    float since = 0.0f;
    float limit = 0.0f;
    StallReset reset = StallReset::None;
    float resetAt = 0.0f;
};

// One command of a living learned bot.
struct BotStand {
    float time = 0.0f;
    bb_vec3 feet {};
    StayExcuse excuse = StayExcuse::None;
    BotMover mover = BotMover::Policy;
    // Movement keys: the policy's, those of the final command, and ZBot's.
    bool policyKeys = false;
    bool keys = false;
    bool zbotKeys = false;
    // It carries out a planned throw.
    bool throwing = false;
    StallClock clock;
};

// A stay near one place, though the bot's route led on.
struct BotStay {
    int number = 0;
    bb_vec3 place {};
    float since = 0.0f;
    float seconds = 0.0f;
    // How long each mover had the bot, and how long what else of BotStand held.
    std::array<float, BotMoverCount> movers {};
    float policyKeys = 0.0f;
    float keys = 0.0f;
    float zbotKeys = 0.0f;
    float throwing = 0.0f;
    StallClock clock;
};

// What a command, or its bot's end, says of a stay: at most one of began and ended.
struct StayNews {
    bool began = false;
    bool ended = false;
    BotStay stay;
    // With ended: how, who moved the bot then, and its feet.
    StayEnd how = StayEnd::Moved;
    BotMover mover = BotMover::Policy;
    bb_vec3 feet {};
};

// Tells when a bot has stayed within a player's width of one place for longer than
// anything that frees blocked bots takes, once until it leaves the place, and when
// that ends.
class BotStays {
public:
    StayNews Follow(int bot, const BotStand &stand);
    // Ends the bot's stay from outside. One whose last command is long ago is gone,
    // whatever how says.
    StayNews End(int bot, StayEnd how, float time);
    void Clear();

private:
    struct Watched {
        bool known = false;
        // Told of; the bot has to leave the place before it is again.
        bool reported = false;
        // Told of, and its end not yet.
        bool open = false;
        float lastTime = 0.0f;
        bb_vec3 lastFeet {};
        BotMover lastMover = BotMover::Policy;
        BotStay stay;
    };

    std::array<Watched, MaxPlayers + 1> m_bots {};
    int m_count = 0;
};

// Finds the destinations that routes find no way to.
class NoWays {
public:
    // Whether to log that the bot has no way to where it is sent: it has found none
    // for some time, and that destination was not logged yet.
    bool Follow(int bot, BotSent sent, const bb_vec3 &to, bool found, float time);
    void Clear();

private:
    struct Search {
        bool failing = false;
        bb_vec3 to {};
        float since = 0.0f;
        float lastTime = 0.0f;
    };

    std::array<std::array<Search, BotSentCount>, MaxPlayers + 1> m_searches {};
    std::vector<bb_vec3> m_told;
};

// What a round came to, from the first command it is told of.
class RoundTally {
public:
    // Once each server frame, before its commands.
    void Frame(float time);
    void Command(int bot, bool terrorist, float time, BotMover mover, bool decided, bool noWay);
    void Blinded(int count);
    void Throws(int count);
    void Stay();
    // Its line, empty when no bot lived.
    std::string Line(const std::string &map, int round) const;
    void Clear();

private:
    struct Player {
        bool known = false;
        float lastTime = 0.0f;
        BotMover mover = BotMover::Policy;
    };

    struct Share {
        double seconds = 0.0;
        int times = 0;
    };

    std::array<Player, MaxPlayers + 1> m_players {};
    std::array<Share, BotMoverCount> m_movers {};
    bool m_began = false;
    bool m_hasFrame = false;
    float m_frameTime = 0.0f;
    double m_lived = 0.0;
    // Of them, the terrorists': each side may play a model with a pace of its own.
    double m_livedT = 0.0;
    double m_game = 0.0;
    double m_noWay = 0.0;
    float m_longest = 0.0f;
    int m_frames = 0;
    int m_decisions = 0;
    int m_decisionsT = 0;
    int m_throws = 0;
    int m_blinded = 0;
    int m_stays = 0;
};

// What a line about a stay says besides the stay.
struct StayFacts {
    // The goal the route gave the bot.
    bb_vec3 goal {};
    // The bot is in the region of its destination.
    bool holds = false;
    BotSent sent = BotSent::Nowhere;
    // How far its way still runs, its next point and the move that leads there.
    float left = 0.0f;
    bb_vec3 next {};
    std::int32_t move = 0;
    // "ladder", "ground", "water" or "air".
    const char *on = "ground";
    // What a player's hull meets toward that point: "none", "world", "player" or an
    // entity's class.
    const char *front = "none";
};

using LogPairs = std::vector<std::pair<std::string, std::string>>;

// The first cause that explains a stay; holds as in StayFacts.
const char *StayCause(const BotStay &stay, bool holds);

// A name as a word of the log: "_" for each character that a word may not have.
std::string LogWord(const char *name);

// FNV-1a, 32 bits.
std::uint32_t Checksum(const std::uint8_t *data, std::size_t size);

// The lines, without the "bot_brain: " before them. map is a LogWord.
std::string MapLine(const std::string &map, std::uint32_t crc, int ways, std::uint32_t graph);
std::string SettingsLine(const std::string &map, const LogPairs &settings);
// The number that the server took from the clock for the seeds of its bots.
std::string StartLine(const std::string &map, std::uint32_t start);
std::string StuckLine(const std::string &map, const BotStay &stay, const StayFacts &facts);
std::string UnstuckLine(const std::string &map, const StayNews &news);
std::string MoveLine(const std::string &map, const bb_route_event &event, bool enemy);
std::string NoWayLine(const std::string &map, const bb_vec3 &from, const bb_vec3 &to, BotSent sent);

} // namespace cse::botbrain_watch
