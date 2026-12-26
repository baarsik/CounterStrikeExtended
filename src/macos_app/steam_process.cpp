#include "../game_app/steam_status.h"

#include <cerrno>
#include <crt_externs.h>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace cse::game_app {

SteamStatus QuerySteamSeparately(const std::filesystem::path& entry, const std::vector<std::string>& arguments) {
    std::vector<std::string> copies{entry.string(), SteamStatusOption};
    copies.insert(copies.end(), arguments.begin(), arguments.end());
    std::vector<char*> values;
    for (std::string& argument : copies) {
        values.push_back(argument.data());
    }
    values.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    for (const int descriptor : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO}) {
        posix_spawn_file_actions_addopen(&actions, descriptor, "/dev/null", O_RDWR, 0);
    }
    pid_t process = 0;
    const int failure = posix_spawn(&process, entry.c_str(), &actions, nullptr, values.data(), *_NSGetEnviron());
    posix_spawn_file_actions_destroy(&actions);
    if (failure != 0) {
        return SteamStatus::Unavailable;
    }
    int exitState = 0;
    while (waitpid(process, &exitState, 0) < 0) {
        if (errno != EINTR) {
            return SteamStatus::NotReady;
        }
    }
    return WIFEXITED(exitState) ? StatusFromExitCode(WEXITSTATUS(exitState)) : SteamStatus::NotReady;
}

void LimitSteamCheck() {
    sigset_t alarmSignal;
    sigemptyset(&alarmSignal);
    sigaddset(&alarmSignal, SIGALRM);
    signal(SIGALRM, SIG_DFL);
    sigprocmask(SIG_UNBLOCK, &alarmSignal, nullptr);
    alarm(SteamCheckSeconds);
}

} // namespace cse::game_app
