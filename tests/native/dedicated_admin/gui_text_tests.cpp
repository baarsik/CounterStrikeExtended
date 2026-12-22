#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            std::fprintf(stdout, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                                       \
            std::exit(1);                                                                                              \
        }                                                                                                              \
    } while (false)

struct Remote {
    std::vector<std::string> commands;
    void SendCommand(const char* command) {
        commands.emplace_back(command);
    }
};

static Remote remote;

static Remote& RemoteServer() {
    return remote;
}

struct CPlayerPanel {
    int resets = 0;
    void OnResetData() {
        ++resets;
    }
    void AddBanByID(const char* id, const char* newtime);
};

struct CVGui {
    void DPrintf(const char* format, ...);
    void DPrintf2(const char* format, ...);
};

#include "gui_text_actual.inc"

// Each ban is saved by the command that writes its own list.
static void TestBanCommands() {
    CPlayerPanel panel;
    panel.AddBanByID("STEAM_0:1:1234", "30");
    CHECK(remote.commands == (std::vector<std::string>{"banid 30 STEAM_0:1:1234\n", "writeid"}));
    remote.commands.clear();
    panel.AddBanByID("192.0.2.10", "");
    CHECK(remote.commands == (std::vector<std::string>{"addip 0 192.0.2.10\n", "writeip"}));
    CHECK(panel.resets == 2);
    remote.commands.clear();
    panel.AddBanByID("", "30");
    CHECK(remote.commands.empty());
}

// The player list of a full server is longer than the debug text buffer, and players choose the names in it.
static void TestFullPlayerList() {
    constexpr int MaximumPlayers = 32;
    constexpr int LongestName = 31;
    std::string list;
    for (int player = 0; player < MaximumPlayers; ++player) {
        list += "\"" + std::string(LongestName, 'n') + "\" STEAM_0:1:1234567890 255.255.255.255:65535 999 100 -100 99999\n";
    }
    CHECK(list.size() > MAX_DEBUG_MESSAGE);
    CVGui vgui;
    vgui.DPrintf("orig:  %s\n", list.c_str());
    vgui.DPrintf2("orig:  %s\n", list.c_str());
    vgui.DPrintf("%s\n", "short");
}

int main() {
    TestBanCommands();
    TestFullPlayerList();
    std::puts("Dedicated GUI text checks passed");
    return 0;
}
