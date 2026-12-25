#pragma once

// Which bot plays, ZBot or bbot, when that changes and who may join. No engine
// headers; the caller knows the settings, the map and the bots in the game.

namespace cse::bbot {

enum class BotType { ZBot, Bbot };

// What bot_type says: "zbot" or "bbot", letter case ignored. Anything else, also no
// text, gives ZBot and false.
bool ParseBotType(const char *text, BotType &type);

// The type of the bots in the game. It follows the type wanted at once while no bot
// is there, and otherwise only when a round starts.
class TypeLatch {
public:
    BotType Current() const;

    // No bot is in the game.
    void Idle(BotType wanted);

    // A round starts. True when the bots there must go, for Current() is another
    // type now.
    bool RoundStart(BotType wanted, bool hasBots);

private:
    BotType m_current = BotType::ZBot;
};

// Whether a bot may join: at once, only to learn a map without a .nav, or not.
enum class Join { Yes, ToLearn, No };

struct JoinInput {
    BotType type;
    // bbot's model is loaded.
    bool model;
    // The library has read the map.
    bool map;
    // The map has a .nav.
    bool nav;
    // Learning this map has ended, well or not, since it started.
    bool learned;
    // The bots in the game.
    int bots;
};

// bbot never turns into ZBot: what it lacks keeps it out. One bot at most learns a
// map, and only once.
Join MayJoin(const JoinInput &input);

} // namespace cse::bbot
