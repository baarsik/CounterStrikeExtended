#pragma once

// Optional writable root for configuration, downloads, saves and logs.
//
// The macOS client launcher sets CSE_USER_DATA_DIR to
// ~/Library/Application Support/CounterStrikeExtended (or the Debug variant), and
// the Windows app to %LOCALAPPDATA%\CounterStrikeExtended, so the installed app
// stays read-only. Every module reads the same variable. When it is unset, which
// is the default for hl.exe without the app and for dedicated servers, all writes
// stay next to the runtime exactly as before.

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>

#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

namespace cse {
namespace user_data {

constexpr char EnvironmentVariable[] = "CSE_USER_DATA_DIR";

// The active user data directory without a trailing separator, or nullptr.
inline const char* Directory() {
    const char* directory = std::getenv(EnvironmentVariable);
    return directory && directory[0] ? directory : nullptr;
}

inline bool IsSeparator(char character) {
    return character == '/' || character == '\\';
}

inline bool IsAbsolute(const char* path) {
    if (!path || !path[0]) {
        return false;
    }
#if defined(_WIN32)
    if (std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':') {
        return true;
    }
#endif
    return IsSeparator(path[0]);
}

// Joins a relative path to the user data directory. Without a user data
// directory, or for an absolute path, the path is returned unchanged, so
// callers keep their working-directory-relative behavior.
inline std::string Path(const char* relative) {
    const char* directory = Directory();
    if (!directory || IsAbsolute(relative)) {
        return relative ? relative : "";
    }
    std::string path(directory);
    if (relative && relative[0]) {
        if (!IsSeparator(path.back())) {
            path += '/';
        }
        path += relative;
    }
    return path;
}

inline char ComparablePathCharacter(char character) {
    if (IsSeparator(character)) {
        return '/';
    }
#if defined(_WIN32)
    // Windows paths are case-insensitive.
    return static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
#else
    return character;
#endif
}

// Reports whether an absolute path is a directory or lies inside it.
inline bool IsInside(const char* directory, const char* path) {
    if (!directory || !path) {
        return false;
    }
    std::size_t length = std::strlen(directory);
    while (length > 0 && IsSeparator(directory[length - 1])) {
        --length;
    }
    for (std::size_t index = 0; index < length; ++index) {
        if (path[index] == '\0'
            || ComparablePathCharacter(path[index]) != ComparablePathCharacter(directory[index])) {
            return false;
        }
    }
    return path[length] == '\0' || IsSeparator(path[length]);
}

// Reports whether an absolute path lies inside the user data directory.
inline bool Contains(const char* path) {
    return IsInside(Directory(), path);
}

inline bool MakeDirectory(const std::string& path) {
#if defined(_WIN32)
    const int result = _mkdir(path.c_str());
#else
    constexpr mode_t DirectoryMode = 0755;
    const int result = mkdir(path.c_str(), DirectoryMode);
#endif
    return result == 0 || errno == EEXIST;
}

// Creates a directory and its missing parents.
inline bool EnsureDirectory(const std::string& path) {
    if (path.empty()) {
        return false;
    }
    for (std::size_t index = 1; index < path.size(); ++index) {
        if (IsSeparator(path[index]) && !IsSeparator(path[index - 1])) {
            const std::string parent = path.substr(0, index);
            if (parent.size() == 2 && parent[1] == ':') {
                continue;
            }
            if (!MakeDirectory(parent)) {
                return false;
            }
        }
    }
    return IsSeparator(path.back()) || MakeDirectory(path);
}

// Creates the directory that will contain a file path.
inline bool EnsureParentDirectory(const std::string& filePath) {
    const std::size_t separator = filePath.find_last_of("/\\");
    return separator == std::string::npos || separator == 0 || EnsureDirectory(filePath.substr(0, separator));
}

} // namespace user_data
} // namespace cse
