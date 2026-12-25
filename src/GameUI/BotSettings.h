#pragma once

#include <string>
#include <vector>

// What the New Game dialog shows, saves and sends about bots. No VGUI and no game headers, so that
// its test builds alone.
namespace cse::ui {

struct BotSetting {
    std::string name;
    std::string value;
};

constexpr const char* ZBotType = "zbot";
constexpr const char* BbotType = "bbot";
constexpr const char* PreselectedBotType = ZBotType;

constexpr const char* BotTypeKey = "bot_type";
constexpr const char* BotQuotaKey = "bot_quota";
constexpr const char* BotDifficultyKey = "bot_difficulty";
// Whether bots are on: saved, never sent, since the number and level are saved even with bots off.
constexpr const char* BotsEnabledKey = "bots_enabled";

// The type to show: the saved one if it may be offered, else the preselected.
std::string ShownBotType(const std::string& saved, bool bbotOffered);

// What Start sends, in order: bot_type first, whatever its place in the file, since the server must know it before
// bot_quota brings the first bot; then the saved settings without those that are the menu's own. Without bots,
// bot_quota is 0 and bot_difficulty -1.
std::vector<BotSetting> BotCommands(const std::vector<BotSetting>& saved, const std::string& type, bool enabled);

struct ShownBots {
    bool enabled;
    int quota;
    int difficulty;
};

// The number and level come from the live settings, those of the running server, if there are any. After a game
// without bots they are the saved ones, since such a game itself has 0 bots and level -1.
// A file without bots_enabled counts as on when its difficulty is 0 or more.
ShownBots BotsToShow(const std::vector<BotSetting>& saved, const std::vector<BotSetting>& live);

// What Start changes in the saved settings. The type is among them only once the player has chosen one.
std::vector<BotSetting> BotsToSave(const ShownBots& bots, const std::string& type, bool typeChosen);

} // namespace cse::ui
