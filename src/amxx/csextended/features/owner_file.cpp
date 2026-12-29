#include "owner_file.h"

#include <cerrno>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#include <filesystem>
#include <system_error>
#else
#include <sys/stat.h>
#endif

namespace {

constexpr char kTemporarySuffix[] = ".tmp";

// Includes links whose target is gone.
bool NameExists(const std::string& path) {
#ifdef _WIN32
    std::error_code error;
    return std::filesystem::exists(std::filesystem::symlink_status(path, error));
#else
    // The static libstdc++ of the Linux module would bring in streams, locales and a newer glibc for std::filesystem.
    // A 32-bit lstat reports EOVERFLOW for a file whose inode number needs 64 bits.
    struct stat status;
    return lstat(path.c_str(), &status) == 0 || errno == EOVERFLOW;
#endif
}

} // namespace

FileRead ReadOwnerFile(const std::string& path, std::size_t limit, std::string& text, std::string& error) {
    text.clear();
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        const int reason = errno;
        if (reason == ENOENT && !NameExists(path)) {
            return FileRead::Missing;
        }
        error = std::strerror(reason);
        return FileRead::Failed;
    }

    text.resize(limit + 1);
    const std::size_t count = std::fread(&text[0], 1, text.size(), file);
    const int reason = errno;
    const bool failed = std::ferror(file) != 0;
    std::fclose(file);
    text.resize(failed ? 0 : count);
    if (failed) {
        error = std::strerror(reason);
        return FileRead::Failed;
    }
    return FileRead::Ok;
}

bool CreateOwnerFile(const std::string& path, const std::string& text, std::string& error) {
    const std::string temporary = path + kTemporarySuffix;
    std::FILE* file = std::fopen(temporary.c_str(), "wb");
    if (!file) {
        error = std::strerror(errno);
        return false;
    }

    bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    int reason = errno;
    if (std::fclose(file) != 0 && written) {
        written = false;
        reason = errno;
    }
    // Outside Windows a rename would replace a file that has appeared in the meantime.
    if (written && NameExists(path)) {
        written = false;
        reason = EEXIST;
    }
    if (written && std::rename(temporary.c_str(), path.c_str()) != 0) {
        written = false;
        reason = errno;
    }
    if (!written) {
        std::remove(temporary.c_str());
        error = std::strerror(reason);
    }
    return written;
}
