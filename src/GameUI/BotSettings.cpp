#include "BotSettings.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace cse::ui {
namespace {

constexpr const char* MapKey = "map";
// Skill lines are for configs only: one that was written into the menu's file by hand is not sent.
constexpr const char* SkillLinePrefix = "bbot_skill_";
constexpr int DefaultQuota = 9;
constexpr int DecimalBase = 10;
constexpr int LowestDifficulty = 0;
constexpr int HighestDifficulty = 3;
constexpr const char* QuotaWithoutBots = "0";
constexpr const char* DifficultyWithoutBots = "-1";

// Names in the file keep whatever case they were written in, and KeyValues finds them in any.
std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
        [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return text;
}

const std::string* Find(const std::vector<BotSetting>& settings, const char* key) {
    for (const BotSetting& setting : settings) {
        if (Lower(setting.name) == key) {
            return &setting.value;
        }
    }
    return nullptr;
}

bool IsNumber(const std::string* value) {
    if (!value) {
        return false;
    }
    char* end = nullptr;
    static_cast<void>(std::strtol(value->c_str(), &end, DecimalBase));
    return end != value->c_str();
}

// A value that is no number, as in a damaged file, counts as missing.
int Number(const std::vector<BotSetting>& settings, const char* key, int missing) {
    const std::string* value = Find(settings, key);
    return IsNumber(value) ? std::atoi(value->c_str()) : missing;
}

bool IsMenuOnly(const std::string& name) {
    return name == MapKey || name == BotsEnabledKey || name == BotTypeKey || name.rfind(SkillLinePrefix, 0) == 0;
}

} // namespace

std::string ShownBotType(const std::string& saved, bool bbotOffered) {
    for (const std::string& type : {Lower(saved), std::string(PreselectedBotType)}) {
        if (type == ZBotType || (type == BbotType && bbotOffered)) {
            return type;
        }
    }
    return ZBotType;
}

std::vector<BotSetting> BotCommands(const std::vector<BotSetting>& saved, const std::string& type, bool enabled) {
    std::vector<BotSetting> commands{{BotTypeKey, type}};
    for (const BotSetting& setting : saved) {
        const std::string name = Lower(setting.name);
        const bool replaced = !enabled && (name == BotQuotaKey || name == BotDifficultyKey);
        if (!replaced && !IsMenuOnly(name)) {
            commands.push_back(setting);
        }
    }
    if (!enabled) {
        commands.push_back({BotDifficultyKey, DifficultyWithoutBots});
        commands.push_back({BotQuotaKey, QuotaWithoutBots});
    }
    return commands;
}

ShownBots BotsToShow(const std::vector<BotSetting>& saved, const std::vector<BotSetting>& live) {
    const int savedDifficulty = Number(saved, BotDifficultyKey, LowestDifficulty);
    const bool known = IsNumber(Find(saved, BotsEnabledKey));
    ShownBots shown{known ? Number(saved, BotsEnabledKey, 0) != 0 : savedDifficulty >= LowestDifficulty,
        Number(saved, BotQuotaKey, DefaultQuota), savedDifficulty};
    if (!known && !shown.enabled && shown.quota <= 0) {
        // Files of older versions lost the number when bots were off.
        shown.quota = DefaultQuota;
    }
    const int liveDifficulty = Number(live, BotDifficultyKey, savedDifficulty);
    if (shown.enabled && liveDifficulty >= LowestDifficulty) {
        shown.quota = Number(live, BotQuotaKey, shown.quota);
        shown.difficulty = liveDifficulty;
    }
    shown.difficulty = std::clamp(shown.difficulty, LowestDifficulty, HighestDifficulty);
    return shown;
}

std::vector<BotSetting> BotsToSave(const ShownBots& bots, const std::string& type, bool typeChosen) {
    std::vector<BotSetting> changes{
        {BotsEnabledKey, bots.enabled ? "1" : "0"},
        {BotDifficultyKey, std::to_string(bots.difficulty)},
        {BotQuotaKey, std::to_string(bots.quota)}};
    if (typeChosen) {
        changes.push_back({BotTypeKey, type});
    }
    return changes;
}

} // namespace cse::ui
