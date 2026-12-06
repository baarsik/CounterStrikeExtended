#pragma once

#if defined(__APPLE__)
#include <cerrno>
#include <string>
#include <unistd.h>

namespace cse::filesystem {

inline bool ParentUsesCaseInsensitiveLookup(const char* path) {
    const int savedError = errno;
    const std::string original(path);
    const auto separator = original.find_last_of('/');
    // Preserve dot components, symlinks and mount traversal: each prefix below is the text the kernel walks.
    std::string directory = separator == std::string::npos ? "." :
        separator == 0 ? "/" : original.substr(0, separator);
    constexpr long CaseInsensitive = 0;
    constexpr long UnknownCapability = -1;
    // pathconf may fail without setting errno, so a stale ENOENT must not read as a missing directory.
    errno = 0;
    long capability = pathconf(directory.c_str(), _PC_CASE_SENSITIVE);
    // A missing parent fails the kernel lookup inside its nearest existing ancestor. When that directory looks
    // names up case-insensitively, no other spelling of the missing component exists for the resolver to find,
    // so the scan of every ancestor directory it would make cannot succeed.
    while (capability == UnknownCapability && errno == ENOENT && directory != "." && directory != "/") {
        const auto ancestor = directory.find_last_of('/');
        directory = ancestor == std::string::npos ? "." : ancestor == 0 ? "/" : directory.substr(0, ancestor);
        errno = 0;
        capability = pathconf(directory.c_str(), _PC_CASE_SENSITIVE);
    }
    errno = savedError;
    // -1 (unsupported, inaccessible or otherwise unknown) retains the existing case resolver. Never cache this
    // decision across filesystem changes.
    return capability == CaseInsensitive;
}

}
#endif
