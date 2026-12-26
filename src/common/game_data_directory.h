#pragma once

// Optional read-only root for the original game data.
//
// The macOS and Windows apps ship without maps, models, sounds and textures, and
// set CSE_GAME_DATA_DIR to the copy they imported from the player's Steam
// installation. Every runtime directory then gets a read-only counterpart
// searched after it. When the variable is unset, which is the default
// everywhere else, game data is expected in the runtime directory as before.

#include "user_data_directory.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>

namespace cse {
namespace game_data {

constexpr char EnvironmentVariable[] = "CSE_GAME_DATA_DIR";

// The active game data directory, or nullptr. Relative paths are ignored
// because the launcher changes the working directory.
inline const char* Directory() {
    const char* directory = std::getenv(EnvironmentVariable);
    return user_data::IsAbsolute(directory) ? directory : nullptr;
}

// Reports whether an absolute path lies inside the game data directory.
inline bool Contains(const char* path) {
    return user_data::IsInside(Directory(), path);
}

inline bool IsDirectory(const std::string& path) {
    struct stat information{};
    return stat(path.c_str(), &information) == 0 && (information.st_mode & S_IFMT) == S_IFDIR;
}

inline bool HasParentReference(const std::string& path) {
    for (std::size_t start = 0; start <= path.size();) {
        std::size_t end = start;
        while (end < path.size() && !user_data::IsSeparator(path[end])) {
            ++end;
        }
        if (path.compare(start, end - start, "..") == 0) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

// The game data directory matching a runtime directory, or an empty string when
// there is none. The runtime path may be relative to the base directory.
inline std::string Counterpart(const char* runtimePath, const char* baseDirectory) {
    const char* directory = Directory();
    if (!directory || !runtimePath || !baseDirectory) {
        return {};
    }
    const char* relative = runtimePath;
    if (user_data::IsAbsolute(runtimePath)) {
        if (!user_data::IsInside(baseDirectory, runtimePath)) {
            return {};
        }
        std::size_t length = std::strlen(baseDirectory);
        while (length > 0 && user_data::IsSeparator(baseDirectory[length - 1])) {
            --length;
        }
        relative = runtimePath + length;
        while (user_data::IsSeparator(*relative)) {
            ++relative;
        }
    }
    if (HasParentReference(relative)) {
        return {};
    }
    std::string path(directory);
    while (path.size() > 1 && user_data::IsSeparator(path.back())) {
        path.pop_back();
    }
    if (relative[0]) {
        path += '/';
        path += relative;
    }
    return IsDirectory(path) ? path : std::string();
}

} // namespace game_data
} // namespace cse
