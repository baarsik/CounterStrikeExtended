#include "BotSettings.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

using cse::ui::BotCommands;
using cse::ui::BotSetting;
using cse::ui::BotsToSave;
using cse::ui::BotsToShow;
using cse::ui::ShownBots;
using cse::ui::ShownBotType;

using Settings = std::vector<BotSetting>;

constexpr int Easy = 0;
constexpr int Normal = 1;
constexpr int Hard = 2;
constexpr int Expert = 3;
constexpr int DefaultBots = 9;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", message);
        std::exit(1);
    }
}

int Count(const Settings& settings, const std::string& name) {
    return static_cast<int>(std::count_if(settings.begin(), settings.end(),
        [&](const BotSetting& setting) { return setting.name == name; }));
}

std::string Value(const Settings& settings, const std::string& name) {
    for (const BotSetting& setting : settings) {
        if (setting.name == name) {
            return setting.value;
        }
    }
    return "<none>";
}

// What the file holds after Start, as KeyValues does it: a known name keeps its place, a new one goes last.
Settings Saved(Settings file, const Settings& changes) {
    for (const BotSetting& change : changes) {
        const auto found = std::find_if(file.begin(), file.end(),
            [&](const BotSetting& setting) { return setting.name == change.name; });
        if (found == file.end()) {
            file.push_back(change);
        } else {
            found->value = change.value;
        }
    }
    return file;
}

void RequireShown(const ShownBots& shown, bool enabled, int quota, int difficulty, const char* message) {
    Require(shown.enabled == enabled && shown.quota == quota && shown.difficulty == difficulty, message);
}

void TestTypeIsSentFirst() {
    const Settings last = {{"bot_quota", "9"}, {"bot_difficulty", "1"}, {"bot_type", "bbot"}};
    Settings commands = BotCommands(last, "bbot", true);
    Require(commands.front().name == "bot_type" && commands.front().value == "bbot", "last in the file, sent first");
    Require(Count(commands, "bot_type") == 1, "last in the file, sent once");

    commands = BotCommands({{"bot_quota", "9"}}, "zbot", true);
    Require(commands.front().name == "bot_type" && commands.front().value == "zbot", "missing in the file, sent first");

    const Settings twice = {{"bot_type", "bbot"}, {"bot_quota", "9"}, {"BOT_TYPE", "zbot"}};
    commands = BotCommands(twice, "bbot", true);
    Require(commands.size() == 2 && commands[0].name == "bot_type" && commands[0].value == "bbot" &&
        commands[1].name == "bot_quota", "twice in the file, in any case, sent once with the shown type");
}

void TestOtherSettingsKeepTheirOrder() {
    const Settings file = {{"bot_prefix", "a b"}, {"bot_difficulty", "2"}, {"bot_allow_rogues", "0"},
        {"bot_quota", "5"}};
    const Settings commands = BotCommands(file, "zbot", true);
    Require(commands.size() == file.size() + 1, "nothing lost or added but the type");
    for (std::size_t index = 0; index < file.size(); ++index) {
        Require(commands[index + 1].name == file[index].name && commands[index + 1].value == file[index].value,
            "file order and values");
    }
}

void TestMenuOnlySettingsAreNotSent() {
    const Settings file = {{"map", "de_dust2"}, {"bots_enabled", "1"}, {"Map", "de_nuke"}, {"Bots_Enabled", "0"},
        {"bot_quota", "9"}};
    for (const bool enabled : {true, false}) {
        for (const BotSetting& command : BotCommands(file, "zbot", enabled)) {
            Require(command.name == "bot_type" || command.name == "bot_quota" || command.name == "bot_difficulty",
                "neither the map nor whether bots are on is sent");
        }
    }
}

void TestSkillLinesAreNotSent() {
    const Settings file = {{"bbot_skill_easy", "reaction 1"}, {"bbot_skill_normal", "vary 0"},
        {"BBOT_SKILL_HARD", "settle 1"}, {"bbot_skill_expert", "preaim 0"}, {"bot_quota", "9"}};
    const Settings commands = BotCommands(file, "bbot", true);
    Require(commands.size() == 2 && commands[0].name == "bot_type" && commands[1].name == "bot_quota",
        "skill lines belong in configs, not in the menu's file");
    for (const BotSetting& change : BotsToSave({true, DefaultBots, Hard}, "bbot", true)) {
        Require(change.name.find("skill") == std::string::npos, "no skill line is saved");
    }
}

void TestWithoutBots() {
    Settings file = {{"bot_quota", "7"}, {"bot_difficulty", "2"}};
    file = Saved(file, BotsToSave({false, 7, Hard}, "zbot", false));
    Require(Value(file, "bot_quota") == "7" && Value(file, "bot_difficulty") == "2", "number and level are saved");
    Require(Value(file, "bots_enabled") == "0", "that bots are off is saved");

    const Settings commands = BotCommands(file, "zbot", false);
    Require(Value(commands, "bot_quota") == "0" && Value(commands, "bot_difficulty") == "-1", "no bots are sent");
    Require(Count(commands, "bot_quota") == 1 && Count(commands, "bot_difficulty") == 1, "each is sent once");
    Require(commands.front().name == "bot_type", "the type is sent without bots too");

    // The game just played had no bots, so its own values say 0 and -1.
    RequireShown(BotsToShow(file, {{"bot_quota", "0"}, {"bot_difficulty", "-1"}}), false, 7, Hard,
        "the saved number and level come back in the same session");
    RequireShown(BotsToShow(file, {}), false, 7, Hard, "and after a restart");

    const Settings bare = BotCommands({}, "zbot", false);
    Require(Value(bare, "bot_quota") == "0" && Value(bare, "bot_difficulty") == "-1", "an empty file sends no bots");
}

void TestFilesWithoutTheEnabledKey() {
    RequireShown(BotsToShow({{"bot_difficulty", "-1"}, {"bot_quota", "0"}}, {}), false, DefaultBots, Easy,
        "an old file saved without bots");
    RequireShown(BotsToShow({{"bot_difficulty", "0"}, {"bot_quota", "4"}}, {}), true, 4, Easy,
        "an old file saved with Easy bots");
    RequireShown(BotsToShow({{"bot_difficulty", "3"}, {"bot_quota", "4"}}, {}), true, 4, Expert,
        "an old file saved with Expert bots");
}

void TestValuesThatAreNoNumbers() {
    for (const char* value : {"", " ", "many", "-", "\"9"}) {
        RequireShown(BotsToShow({{"bot_quota", value}, {"bot_difficulty", value}, {"bots_enabled", value}}, {}), true,
            DefaultBots, Easy, "a value that is no number counts as missing");
    }
    RequireShown(BotsToShow({{"bot_quota", "4 bots"}, {"bot_difficulty", " 2"}}, {}), true, 4, Hard,
        "a number is read as far as it goes");
}

void TestLiveSettings() {
    const Settings file = {{"bots_enabled", "1"}, {"bot_difficulty", "1"}, {"bot_quota", "4"}};
    RequireShown(BotsToShow(file, {{"bot_quota", "12"}, {"bot_difficulty", "3"}}), true, 12, Expert,
        "the running game's values win");
    RequireShown(BotsToShow(file, {}), true, 4, Normal, "the saved ones without a game");
    RequireShown(BotsToShow(file, {{"bot_quota", "0"}, {"bot_difficulty", "-1"}}), true, 4, Normal,
        "a game without bots has no number and level to show");
    RequireShown(BotsToShow(file, {{"bot_quota", "2"}, {"bot_difficulty", "7"}}), true, 2, Expert,
        "a level above Expert shows as Expert");
    RequireShown(BotsToShow({{"bots_enabled", "0"}, {"bot_difficulty", "2"}, {"bot_quota", "7"}},
        {{"bot_quota", "3"}, {"bot_difficulty", "1"}}), false, 7, Hard,
        "the saved ones win when the saved game had bots off");
    RequireShown(BotsToShow({{"bots_enabled", "0"}, {"bot_difficulty", "2"}, {"bot_quota", "0"}}, {}), false, 0, Hard,
        "a number that the player set to 0 stays 0");
}

void TestShownType() {
    Require(ShownBotType("", true) == cse::ui::PreselectedBotType, "nothing chosen yet");
    Require(std::string(cse::ui::PreselectedBotType) == "zbot", "ZBot is preselected");
    Require(ShownBotType("bbot", true) == "bbot", "a saved bbot");
    Require(ShownBotType("BBot", true) == "bbot", "a saved bbot in any case");
    Require(ShownBotType("zbot", true) == "zbot", "a saved ZBot");
    Require(ShownBotType("bot9000\"; quit", true) == "zbot", "an unknown type");
}

void TestSavedBbotWithoutModel() {
    const Settings file = {{"bot_quota", "9"}, {"bot_difficulty", "1"}, {"bot_type", "bbot"}};
    const std::string shown = ShownBotType(Value(file, "bot_type"), false);
    Require(shown == "zbot", "bbot is not shown without its model");
    const Settings commands = BotCommands(file, shown, true);
    Require(commands.front().value == "zbot" && Count(commands, "bot_type") == 1, "nor sent");
    Require(Value(Saved(file, BotsToSave({true, DefaultBots, Normal}, shown, false)), "bot_type") == "bbot",
        "but the file keeps the choice");
}

void TestTypeIsSavedOnlyOnceChosen() {
    const Settings file = {{"bot_quota", "9"}, {"bot_difficulty", "0"}};
    Require(Count(Saved(file, BotsToSave({true, DefaultBots, Easy}, "zbot", false)), "bot_type") == 0,
        "Start alone saves no type");
    Require(Value(Saved(file, BotsToSave({true, DefaultBots, Easy}, "bbot", true)), "bot_type") == "bbot",
        "a chosen type is saved");
    Require(Value(Saved(file, BotsToSave({true, DefaultBots, Easy}, "zbot", true)), "bot_type") == "zbot",
        "choosing the preselected type counts as a choice");
}

} // namespace

int main() {
    TestTypeIsSentFirst();
    TestOtherSettingsKeepTheirOrder();
    TestMenuOnlySettingsAreNotSent();
    TestSkillLinesAreNotSent();
    TestWithoutBots();
    TestFilesWithoutTheEnabledKey();
    TestValuesThatAreNoNumbers();
    TestLiveSettings();
    TestShownType();
    TestSavedBbotWithoutModel();
    TestTypeIsSavedOnlyOnceChosen();
    std::puts("bot settings: all tests passed");
    return 0;
}
