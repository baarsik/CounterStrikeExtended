#pragma once

// Locates the macOS player data directory. The launcher and the app's entry
// program must agree on it, so both use this function.

#include "user_data_directory.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>

#include <pwd.h>
#include <sys/param.h>
#include <sysdir.h>
#include <unistd.h>

namespace cse {
namespace user_data {

// The current user's Application Support directory.
inline bool ResolveMacApplicationSupport(std::string& directory, std::string& error) {
    char searchPath[MAXPATHLEN];
    const sysdir_search_path_enumeration_state state = sysdir_start_search_path_enumeration(
        SYSDIR_DIRECTORY_APPLICATION_SUPPORT, SYSDIR_DOMAIN_MASK_USER);
    if (sysdir_get_next_search_path_enumeration(state, searchPath) == 0) {
        error = "Unable to locate the user's Application Support directory.";
        return false;
    }
    directory = searchPath;
    if (!directory.empty() && directory[0] == '~') {
        const char* home = std::getenv("HOME");
        if (!home || !home[0]) {
            const passwd* account = getpwuid(getuid());
            home = account ? account->pw_dir : nullptr;
        }
        if (!home || !home[0]) {
            error = "Unable to locate the user's home directory.";
            return false;
        }
        directory.replace(0, 1, home);
    }
    return true;
}

// An inherited CSE_USER_DATA_DIR wins and is made absolute. Otherwise this is
// the app's folder in the user's Application Support directory.
inline bool ResolveMacDirectory(std::string& directory, std::string& error) {
#if defined(_DEBUG)
    constexpr char UserDataFolder[] = "CounterStrikeExtended Debug";
#else
    constexpr char UserDataFolder[] = "CounterStrikeExtended";
#endif
    if (const char* inherited = Directory()) {
        directory = inherited;
        if (directory[0] != '/') {
            // The launcher changes into the runtime directory next, so anchor
            // a caller-relative path to the caller's working directory.
            char workingDirectory[MAXPATHLEN];
            if (!getcwd(workingDirectory, sizeof(workingDirectory))) {
                error = std::string("Unable to resolve the user data directory: ") + std::strerror(errno);
                return false;
            }
            directory = std::string(workingDirectory) + "/" + directory;
        }
        return true;
    }
    if (!ResolveMacApplicationSupport(directory, error)) {
        return false;
    }
    directory += '/';
    directory += UserDataFolder;
    return true;
}

} // namespace user_data
} // namespace cse
