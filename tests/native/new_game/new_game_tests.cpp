#include "model_fixture.inc"
#include "controls.h"
#include "../server_browser_ui/check.h"
#include "../server_browser_ui/geometry_fixture.h"
#include "../server_browser_ui/system_fixture.h"
#include "../../../src/GameUI/CreateMultiplayerGameDialog.h"
#include "../../../src/GameUI/CreateMultiplayerGameGameplayPage.h"
#include "../../../src/GameUI/CreateMultiplayerGameServerPage.h"
#include "../../../src/GameUI/Taskbar.h"
#include "wrect.h"
#include "cl_dll.h"
#include "cvardef.h"
#include "CheckButton.h"
#include "ComboBox.h"
#include "RadioButton.h"
#include "TextEntry.h"
#include "vgui/IVGui.h"
#include "vgui/ILocalize.h"
#include "vgui/IScheme.h"
#include "vgui/KeyValues.h"
#include "filesystem.h"
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

extern "C" void CseSteamModuleInitialize() {}

cl_enginefuncs_s gEngfuncs{};
cl_enginefuncs_s* engine = &gEngfuncs;

// Doubles for what the dialog needs but this test is not about: the task bar, the game options page and chance.
CTaskbar::CTaskbar(vgui2::Panel* parent, const char* panelName) : BaseClass(parent, panelName) {}
CTaskbar::~CTaskbar() {}
void CTaskbar::AddTask(vgui2::VPANEL) {}
void CTaskbar::SetTitle(vgui2::VPANEL, const wchar_t*) {}
void CTaskbar::OnCommand(const char*) {}
void CTaskbar::PerformLayout() {}
void CTaskbar::ApplySchemeSettings(vgui2::IScheme*) {}
void CTaskbar::OnActivateModule(int) {}
void CTaskbar::ActivateGameUI() {}
CTaskbar* g_pTaskbar = nullptr;

CCreateMultiplayerGameGameplayPage::CCreateMultiplayerGameGameplayPage(vgui2::Panel* parent, const char* name)
    : PropertyPage(parent, name, true) {}
CCreateMultiplayerGameGameplayPage::~CCreateMultiplayerGameGameplayPage() {}
int CCreateMultiplayerGameGameplayPage::GetMaxPlayers() {
    constexpr int MaxPlayers = 16;
    return MaxPlayers;
}
const char* CCreateMultiplayerGameGameplayPage::GetPassword() {
    return "";
}
const char* CCreateMultiplayerGameGameplayPage::GetHostName() {
    return "Fixture";
}
void CCreateMultiplayerGameGameplayPage::OnApplyChanges() {}
void CCreateMultiplayerGameGameplayPage::PerformLayout() {}

int RandomLong(int low, int) {
    return low;
}

namespace {

constexpr int ScreenWidth = 1280;
constexpr int ScreenHeight = 960;
constexpr int SettleFrames = 8;
constexpr int ArgumentCount = 9;
constexpr int NotSent = -1;
constexpr int ZBotRow = 0;
constexpr int BbotRow = 1;
constexpr std::size_t EntryBytes = 256;
constexpr const char* SettingsFile = "CSBotConfig.vdf";
constexpr const char* TypeCombo = "BotTypeCombo";
constexpr const char* QuotaEntry = "BotQuotaCombo";
constexpr const char* PrefixEntry = "BotPrefixEntry";
constexpr const char* EnableBots = "EnableBotsCheck";
constexpr const char* Easy = "SkillLevelEasy";
constexpr const char* Hard = "SkillLevelHard";

constexpr const char* ZBotOnlyOptions[] = {
    "BotAllowRogueCheck", "BotChatterCombo", "BotAllowShotgunsCheck", "BotAllowSubmachineGunsCheck",
    "BotAllowMachineGunsCheck", "BotAllowShieldCheck"
};
constexpr const char* CommonOptions[] = {
    "BotPrefixEntry", "BotJoinTeamCombo", "BotJoinAfterPlayerCheck", "BotDeferToHumanCheck",
    "BotAllowPistolsCheck", "BotAllowRiflesCheck", "BotAllowSnipersCheck", "BotAllowGrenadesCheck"
};

const char* gameDirectory = "cstrike";
std::map<std::string, std::string> liveCvars;
std::vector<std::string> commands;

const char* GetGameDirectory() {
    return gameDirectory;
}

int GetMaxClients() {
    return 0;
}

cvar_s* GetCvarPointer(const char* name) {
    static cvar_s registered{};
    return liveCvars.count(name) ? &registered : nullptr;
}

float GetCvarFloat(char* name) {
    const auto found = liveCvars.find(name);
    return found == liveCvars.end() ? 0.0f : std::strtof(found->second.c_str(), nullptr);
}

char* GetCvarString(char* name) {
    static std::string value;
    const auto found = liveCvars.find(name);
    value = found == liveCvars.end() ? "" : found->second;
    return value.data();
}

int ClientCommand(char* command) {
    commands.emplace_back(command);
    return 1;
}

// No liblist.gam pairs: the name and map filter of the game keep their defaults.
char* ParseFile(char*, char* token) {
    token[0] = '\0';
    return nullptr;
}

// The place of the first command that starts with this text, or NotSent.
int Sent(const std::string& start) {
    const auto found = std::find_if(commands.begin(), commands.end(),
        [&](const std::string& command) { return command.rfind(start, 0) == 0; });
    return found == commands.end() ? NotSent : static_cast<int>(found - commands.begin());
}

void RequireSentBeforeQuota(const std::string& typeCommand, const char* message) {
    const int type = Sent(typeCommand);
    const int quota = Sent("bot_quota ");
    Require(type != NotSent && quota != NotSent && type < quota && Sent("bot_type ") == type, message);
}

class TestDialog : public CCreateMultiplayerGameDialog {
public:
    using CCreateMultiplayerGameDialog::CCreateMultiplayerGameDialog;
    using CCreateMultiplayerGameDialog::OnCommand;
};

// The player at the New Game dialog. Every file lies in the test's own folder.
class NewGame {
public:
    NewGame(vgui2::Panel& root, const std::filesystem::path& folder)
        : m_root(root), m_settings(folder / "config" / SettingsFile),
          m_model(folder / "game" / "botbrain" / "policy.bbmodel") {}

    // A fresh start of the game with this settings file, or none.
    void Prepare(const std::optional<std::string>& file, bool model = true) {
        gameDirectory = "cstrike";
        liveCvars.clear();
        commands.clear();
        std::filesystem::remove(m_settings);
        if (file) {
            std::ofstream(m_settings, std::ios::binary) << *file;
        }
        SetModel(model);
    }

    void SetModel(bool present) {
        if (present) {
            std::ofstream(m_model) << "fixture";
        } else {
            std::filesystem::remove(m_model);
        }
    }

    void Settle() {
        for (int frame = 0; frame < SettleFrames; ++frame) {
            vgui2::ivgui()->RunFrame();
            vgui2::surface()->SolveTraverse(m_root.GetVPanel(), true);
        }
    }

    void Open() {
        m_dialog = new TestDialog(&m_root);
        Settle();
    }

    // Sends the button's command at once, before any message still under way arrives.
    void Press(const char* command) {
        commands.clear();
        m_dialog->OnCommand(command);
        m_dialog = nullptr;
        Settle();
    }

    void Start() {
        Press("OK");
    }

    vgui2::Panel* Find(const char* name) {
        return m_dialog->FindChildByName(name, true);
    }

    template <class Control> Control& Get(const char* name) {
        auto* control = dynamic_cast<Control*>(Find(name));
        Require(control != nullptr, name);
        return *control;
    }

    void ChooseTypeNow(int row) {
        Get<vgui2::ComboBox>(TypeCombo).ActivateItemByRow(row);
    }

    void ChooseType(int row) {
        ChooseTypeNow(row);
        Settle();
    }

    std::string Text(const char* name) {
        char text[EntryBytes]{};
        Get<vgui2::TextEntry>(name).GetText(text, sizeof(text));
        return text;
    }

    std::string SavedFile() const {
        std::ifstream file(m_settings, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    bool HasSaved(const std::string& name) const {
        return SavedFile().find("\"" + name + "\"") != std::string::npos;
    }

    bool HasSaved(const std::string& name, const std::string& value) const {
        return SavedFile().find("\"" + name + "\"\t\t\"" + value + "\"\n") != std::string::npos;
    }

    void RequireShown(const char* type, const char* quota, const char* level, bool enabled, const char* message) {
        Require(Text(TypeCombo) == type && Text(QuotaEntry) == quota && Get<vgui2::RadioButton>(level).IsSelected() &&
            Get<vgui2::CheckButton>(EnableBots).IsSelected() == enabled, message);
    }

    void RequireZBotOptions(bool enabled, const char* message) {
        for (const char* name : ZBotOnlyOptions) {
            Require(Get<vgui2::Panel>(name).IsEnabled() == enabled, message);
        }
        for (const char* name : CommonOptions) {
            Require(Get<vgui2::Panel>(name).IsEnabled(), message);
        }
    }

private:
    vgui2::Panel& m_root;
    std::filesystem::path m_settings;
    std::filesystem::path m_model;
    TestDialog* m_dialog = nullptr;
};

std::string SettingsText(const std::string& pairs) {
    return "\"CSBotConfig\"\n{\n" + pairs + "}\n";
}

void TestStartWithoutAChoice(NewGame& game) {
    game.Prepare(std::nullopt);
    game.Open();
    game.RequireShown("ZBot", "9", Easy, true, "without a file: ZBot, 9 bots, Easy");
    Require(game.Get<vgui2::ComboBox>(TypeCombo).GetItemCount() == 2, "ZBot and bbot are offered");
    Require(!game.Get<CCreateMultiplayerGameServerPage>("ServerPage").IsBotTypeChosen(), "opening is not a choice");
    game.RequireZBotOptions(true, "ZBot has all options");
    game.Start();
    Require(game.HasSaved("bots_enabled", "1") && !game.HasSaved("bot_type"), "Start alone saves no type");
    RequireSentBeforeQuota("bot_type \"zbot\"\n", "the shown type is sent, before the number");
    Require(Sent("bots_enabled") == NotSent && Sent("map \"") == NotSent, "the menu's own settings are not sent");
}

void TestTypeFromTheEndOfTheFile(NewGame& game) {
    game.Prepare(SettingsText("\"bot_quota\" \"5\"\n\"bot_difficulty\" \"2\"\n\"bbot_skill_hard\" \"vary 0\"\n"
        "\"bot_type\" \"bbot\"\n"));
    game.Open();
    game.RequireShown("bbot", "5", Hard, true, "the saved type, number and level are shown");
    game.RequireZBotOptions(false, "a saved bbot greys ZBot's options from the start");
    game.Start();
    RequireSentBeforeQuota("bot_type \"bbot\"\n", "a type at the end of the file is sent before the number");
    Require(Sent("bbot_skill_hard") == NotSent, "a skill line is not sent");
}

void TestChoosingBbot(NewGame& game) {
    game.Prepare(std::nullopt);
    game.Open();
    game.ChooseType(BbotRow);
    game.RequireZBotOptions(false, "choosing bbot greys ZBot's options at once");
    Require(game.Get<vgui2::CheckButton>("BotAllowShotgunsCheck").IsSelected(), "a greyed option keeps its value");
    game.ChooseType(ZBotRow);
    game.RequireZBotOptions(true, "choosing ZBot frees them");
    game.ChooseType(BbotRow);
    game.Get<vgui2::RadioButton>(Hard).SetSelected(true);
    game.Settle();
    game.Start();
    Require(game.HasSaved("bot_type", "bbot") && game.HasSaved("bot_difficulty", "2") &&
        game.HasSaved("bot_allow_shotguns", "1") && game.HasSaved("bot_chatter", "normal"),
        "the choice, the level and the greyed values are saved");
    RequireSentBeforeQuota("bot_type \"bbot\"\n", "the chosen type is sent before the number");
    game.Open();
    game.RequireShown("bbot", "9", Hard, true, "the dialog opens with the same choice");
}

void TestStartBeforeTheChangeArrives(NewGame& game) {
    game.Prepare(std::nullopt);
    game.Open();
    game.ChooseTypeNow(BbotRow);
    game.Start();
    Require(game.HasSaved("bot_type", "bbot"), "a choice counts before its message arrives");
    RequireSentBeforeQuota("bot_type \"bbot\"\n", "and is sent");
}

void TestCloseRightAfterTheChange(NewGame& game) {
    game.Prepare(std::nullopt);
    game.Open();
    game.ChooseTypeNow(BbotRow);
    game.Press("Close");
    Require(game.SavedFile().empty() && commands.empty(), "closing saves and sends nothing");
    game.Open();
    game.RequireShown("ZBot", "9", Easy, true, "the choice of a closed dialog is gone");
    game.Press("Close");
}

void TestWithoutTheModel(NewGame& game) {
    game.Prepare(SettingsText("\"bot_quota\" \"9\"\n\"bot_type\" \"bbot\"\n"), false);
    game.Open();
    Require(game.Get<vgui2::ComboBox>(TypeCombo).GetItemCount() == 1, "bbot is not offered without its model");
    game.RequireShown("ZBot", "9", Easy, true, "ZBot is shown instead");
    game.RequireZBotOptions(true, "with ZBot's options");
    game.Start();
    RequireSentBeforeQuota("bot_type \"zbot\"\n", "ZBot is sent");
    Require(game.HasSaved("bot_type", "bbot"), "the file keeps bbot");
}

void TestUnknownType(NewGame& game) {
    game.Prepare(SettingsText("\"bot_quota\" \"9\"\n\"bot_type\" \"other\"\n"));
    game.Open();
    game.RequireShown("ZBot", "9", Easy, true, "an unknown type is shown as ZBot");
    game.Start();
    RequireSentBeforeQuota("bot_type \"zbot\"\n", "and sent as ZBot");
    Require(game.HasSaved("bot_type", "other"), "the file keeps it");
}

void TestWithoutBots(NewGame& game) {
    game.Prepare(SettingsText("\"bot_quota\" \"7\"\n\"bot_difficulty\" \"2\"\n\"bot_type\" \"bbot\"\n"));
    game.Open();
    game.Get<vgui2::CheckButton>(EnableBots).SetSelected(false);
    game.Settle();
    const auto requireGreyed = [&] {
        for (const char* name : {TypeCombo, "BotTypeLabel", QuotaEntry, Hard}) {
            Require(!game.Get<vgui2::Panel>(name).IsEnabled(), "without bots their controls are greyed");
        }
    };
    requireGreyed();
    game.Start();
    Require(Sent("bot_quota \"0\"\n") != NotSent && Sent("bot_difficulty \"-1\"\n") != NotSent, "no bots are sent");
    Require(game.HasSaved("bots_enabled", "0") && game.HasSaved("bot_quota", "7") &&
        game.HasSaved("bot_difficulty", "2"), "the number and level are saved");

    // The same session: the running game itself has no bots.
    liveCvars = {{"bot_quota", "0"}, {"bot_difficulty", "-1"}, {"bot_join_team", "any"}, {"bot_chatter", "normal"}};
    game.Open();
    game.RequireShown("bbot", "7", Hard, false, "the type, number and level come back, with bots off");
    requireGreyed();
    game.Press("Close");
}

void TestLiveValues(NewGame& game) {
    game.Prepare(SettingsText("\"bots_enabled\" \"1\"\n\"bot_quota\" \"7\"\n\"bot_difficulty\" \"0\"\n"));
    liveCvars = {{"bot_type", "bbot"}, {"bot_quota", "3"}, {"bot_difficulty", "2"}, {"bot_join_team", "any"},
        {"bot_chatter", "normal"}};
    game.Open();
    game.RequireShown("ZBot", "3", Hard, true, "number and level of the running game, but not its type");
    game.Press("Close");
}

void TestDamagedFiles(NewGame& game) {
    const std::string damaged[] = {
        "",
        "\n",
        "\"CSBotConfig\"",
        "\"CSBotConfig\"\n{\n",
        "}}}{{{\"\"\"",
        std::string("\0\0\0\0\0\0\0\0", 8),
        "\"CSBotConfig\"\n{\n\t\"bot_type\"",
        "\"CSBotConfig\"\n{\n\t\"bot_quota\"",
        "\"CSBotConfig\"\n{\n\t\"bot_quota\"\t\t\"",
        "\"CSBotConfig\"\n{\n\t\"bot_quota\"\n}\n",
        "\"CSBotConfig\"\n{\n\t\"bot_difficulty\"\t\t\"\"\n\t\"bot_quota\"\t\t\"many\"\n}\n",
    };
    for (const std::string& file : damaged) {
        game.Prepare(file);
        game.Open();
        const std::string message = "a damaged file opens with ZBot, 9 bots and Easy: <" + file + ">, number shown: " +
            game.Text(QuotaEntry);
        game.RequireShown("ZBot", "9", Easy, true, message.c_str());
        game.Start();
        RequireSentBeforeQuota("bot_type \"zbot\"\n", "and starts with ZBot");
        Require(Sent("bot_quota \"9\"\n") != NotSent && Sent("bot_difficulty \"0\"\n") != NotSent,
            "and with these bots");
    }
}

// The command must be the name and one quoted argument, without a quote or line break that would end it early.
void RequireOneArgument(const std::string& name, const std::string& value) {
    const int place = Sent(name + " ");
    Require(place != NotSent, name.c_str());
    Require(commands[static_cast<std::size_t>(place)] == name + " \"" + value + "\"\n",
        "a value is sent as one quoted argument");
}

void TestValuesThatLookLikeCommands(NewGame& game) {
    game.Prepare(SettingsText("\"bot_prefix\" \"a\\\"; quit; \\\"\\nquit\\nb\"\n"
        "\"bot_other\" \"c\\\"\\nkill;d\"\n\"bot_x;quit\" \"1\"\n"));
    game.Open();
    game.Start();
    RequireOneArgument("bot_prefix", "a; quit; quitb");
    RequireOneArgument("bot_other", "ckill;d");
    Require(Sent("bot_x") == NotSent, "a name that holds a command is not sent");

    game.Open();
    game.Get<vgui2::TextEntry>(PrefixEntry).SetText("e\";quit\nf");
    game.Settle();
    game.Start();
    RequireOneArgument("bot_prefix", "e;quitf");
}

void TestHalfLife(NewGame& game) {
    game.Prepare(std::nullopt);
    gameDirectory = "valve";
    game.Open();
    for (const char* name : {TypeCombo, QuotaEntry, EnableBots}) {
        Require(!game.Get<vgui2::Panel>(name).IsVisible(), "Half-Life shows no bot controls");
    }
    Require(game.Find("BotTypeLabel") == nullptr && game.Find("BotPage") == nullptr, "nor a label or page for them");
    game.Start();
    Require(!commands.empty() && Sent("bot") == NotSent && game.SavedFile().empty(),
        "Half-Life starts without sending or saving anything about bots");
}

} // namespace

int main(int argc, char** argv) {
    Require(argc == ArgumentCount,
        "usage: new_game_tests vgui fs translations zbot-cstrike platform valve output language");
    return RunCase([&] {
        // Only these two folders are ever written, and only they are emptied.
        const std::filesystem::path output = std::filesystem::absolute(argv[7]);
        for (const char* folder : {"config", "game"}) {
            std::filesystem::remove_all(output / folder);
            std::filesystem::create_directories(output / folder);
        }
        for (const char* folder : {"maps", "botbrain"}) {
            std::filesystem::create_directories(output / "game" / folder);
        }
        std::ofstream(output / "game/maps/fixture.bsp") << "fixture";
        // The layouts alone: the bundled folder also holds the model, which the cases add and remove themselves.
        std::filesystem::copy(std::filesystem::path(argv[4]) / "resource", output / "game/resource");

        // The providers must not find the player's own preferences or game data.
        const std::string privateFolder = (output / "config").string();
        for (const char* name : {"CSE_PREFERENCES_DIR", "CSE_USER_DATA_DIR"}) {
            Require(setenv(name, privateFolder.c_str(), 1) == 0, "private preferences folder");
        }

        void* guiImage = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
        void* fsImage = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
        Require(guiImage && fsImage, "load actual UI and filesystem providers");
        auto guiFactory = reinterpret_cast<CreateInterfaceFn>(dlsym(guiImage, "CreateInterface"));
        auto fsFactory = reinterpret_cast<CreateInterfaceFn>(dlsym(fsImage, "CreateInterface"));
        auto* fs = static_cast<IFileSystem*>(fsFactory("VFileSystem009", nullptr));
        system_fixture::BorrowedSystem privateSystem(guiImage,
            static_cast<vgui2::ISystem*>(guiFactory("VGUI_System009", nullptr)));
        fs->Mount();
        fs->AddSearchPath((output / "config").c_str(), "CONFIG");
        for (const std::string& path : {(output / "game").string(), std::string(argv[6])}) {
            fs->AddSearchPathNoWrite(path.c_str(), "GAME");
        }
        fs->AddSearchPathNoWrite(argv[5], "PLATFORM");
        for (const char* folder : {"platform", "valve", "cstrike"}) {
            fs->AddSearchPathNoWrite((std::string(argv[3]) + "/" + folder).c_str(), "GAME");
        }
        geometry_fixture::BaseUISurface geometry(
            static_cast<vgui2::ISurface*>(guiFactory("VGUI_Surface026", nullptr)));
        geometry_fixture::surface = &geometry;
        geometry.Resize(ScreenWidth, ScreenHeight);
        CreateInterfaceFn factories[] = {system_fixture::Factory, geometry_fixture::Factory, guiFactory, fsFactory};
        Require(vgui2::VGuiControls_Init("NEW_GAME", factories, static_cast<int>(std::size(factories))),
            "initialize actual controls");
        vgui2::surface()->SetLanguage(argv[8]);
        for (const char* path : {"resource/valve_%language%.txt", "resource/gameui_%language%.txt",
                 "resource/cstrike_%language%.txt", "resource/cse_%language%.txt"}) {
            Require(vgui2::localize()->AddFile(fs, path), "load actual localized labels");
        }
        const auto scheme = vgui2::scheme()->LoadSchemeFromFile("resource/TrackerScheme.res", "Tracker");
        Require(scheme != 0, "actual game UI scheme");
        vgui2::ivgui()->Start();
        vgui2::ivgui()->SetSleep(false);
        auto* root = new vgui2::Panel(nullptr, "NewGameRoot");
        root->SetBounds(0, 0, ScreenWidth, ScreenHeight);
        root->SetScheme(scheme);
        geometry.Root(root->GetVPanel());
        g_pTaskbar = new CTaskbar(root, "FixtureTaskbar");

        gEngfuncs.pfnGetGameDirectory = GetGameDirectory;
        gEngfuncs.GetMaxClients = GetMaxClients;
        gEngfuncs.pfnGetCvarPointer = GetCvarPointer;
        gEngfuncs.pfnGetCvarFloat = GetCvarFloat;
        gEngfuncs.pfnGetCvarString = GetCvarString;
        gEngfuncs.pfnClientCmd = ClientCommand;
        gEngfuncs.COM_ParseFile = ParseFile;

        NewGame game(*root, output);
        TestStartWithoutAChoice(game);
        TestTypeFromTheEndOfTheFile(game);
        TestChoosingBbot(game);
        TestStartBeforeTheChangeArrives(game);
        TestCloseRightAfterTheChange(game);
        TestWithoutTheModel(game);
        TestUnknownType(game);
        TestWithoutBots(game);
        TestLiveValues(game);
        TestDamagedFiles(game);
        TestValuesThatLookLikeCommands(game);
        TestHalfLife(game);

        vgui2::surface()->SetEmbeddedPanel(0);
        delete root;
        vgui2::ivgui()->Shutdown();
        vgui2::scheme()->Shutdown(true);
        vgui2::surface()->Shutdown();
        vgui2::VGuiControls_Shutdown();
        fs->Unmount();
        privateSystem.Restore();
        std::puts("PASS: New Game dialog shows, saves and sends the bot type, number and level");
    });
}
