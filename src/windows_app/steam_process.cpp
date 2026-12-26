#include "../game_app/steam_status.h"

#include "windows_text.h"

#include <thread>
#include <windows.h>

namespace cse::game_app {
namespace {

constexpr DWORD MillisecondsPerSecond = 1000;
// Room for the check to start and to end itself.
constexpr DWORD ParentWaitMilliseconds = (SteamCheckSeconds + 5) * MillisecondsPerSecond;

} // namespace

SteamStatus QuerySteamSeparately(const std::filesystem::path& entry, const std::vector<std::string>& arguments) {
    std::wstring command = QuoteArgument(entry.wstring()) + L" " + Wide(SteamStatusOption);
    for (const std::string& argument : arguments) {
        command += L" " + QuoteArgument(Wide(argument));
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    // No busy cursor for this hidden program.
    startup.dwFlags = STARTF_FORCEOFFFEEDBACK;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(entry.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
            &startup, &process)) {
        return SteamStatus::Unavailable;
    }
    CloseHandle(process.hThread);
    SteamStatus status = SteamStatus::NotReady;
    DWORD code = 0;
    if (WaitForSingleObject(process.hProcess, ParentWaitMilliseconds) != WAIT_OBJECT_0) {
        TerminateProcess(process.hProcess, static_cast<UINT>(SteamStatus::NotReady));
    } else if (GetExitCodeProcess(process.hProcess, &code)) {
        status = StatusFromExitCode(code);
    }
    CloseHandle(process.hProcess);
    return status;
}

void LimitSteamCheck() {
    // A crash of Steam's library is an answer, not something to report to the player.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    std::thread([] {
        Sleep(SteamCheckSeconds * MillisecondsPerSecond);
        TerminateProcess(GetCurrentProcess(), static_cast<UINT>(SteamStatus::NotReady));
    }).detach();
}

} // namespace cse::game_app
