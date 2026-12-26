// Stands in for hl.exe. Reports how the entry program started it, through the ANSI functions the game uses.
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <windows.h>

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    char directory[MAX_PATH];
    GetCurrentDirectoryA(MAX_PATH, directory);
    std::FILE* output = std::fopen(std::getenv("CSE_STUB_OUTPUT"), "wb");
    if (!output) {
        return EXIT_FAILURE;
    }
    std::fprintf(output, "%s\n%s\n", GetCommandLineA(), directory);
    for (const char* name : {"CSE_GAME_DATA_DIR", "CSE_USER_DATA_DIR", "SteamAppId", "SteamGameId"}) {
        const char* value = std::getenv(name);
        std::fprintf(output, "%s\n", value ? value : "");
    }
    std::fclose(output);
    return EXIT_SUCCESS;
}
