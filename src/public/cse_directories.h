#pragma once

#include "../common/user_data_directory.h"

#include <cstddef>
#include <cstdio>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace cse {
namespace platform {

inline bool CreateDirectoryPath(const char *path) {
#if defined(_WIN32)
    return CreateDirectoryA(path, nullptr) != FALSE;
#else
    constexpr mode_t DirectoryPermissions = S_IRWXU | S_IRWXG | S_IRWXO;
    return mkdir(path, DirectoryPermissions) == 0;
#endif
}

// Turns the game directory name from GET_GAME_DIR into the directory that
// receives files the game writes. With a user data directory that is the game
// directory inside it; otherwise the name stays relative to the working directory.
inline void WritableGameDirectory(char* gameDirectory, std::size_t capacity) {
    if (!cse::user_data::Directory()) {
        return;
    }
    const std::string path = cse::user_data::Path(gameDirectory);
    if (path.size() >= capacity) {
        // Never truncate into a different directory; keep the runtime name.
        return;
    }
    cse::user_data::EnsureDirectory(path);
    std::snprintf(gameDirectory, capacity, "%s", path.c_str());
}
} // namespace platform
} // namespace cse
