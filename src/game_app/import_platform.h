#pragma once

// What the game data import needs from the operating system. Each app implements it.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace cse::game_app::platform {

struct FileDetails {
    std::uint64_t size = 0;
    // Since 1970, as exact as the volume stores it.
    std::int64_t modifiedNanoseconds = 0;
};

// False unless the path is a regular file. Links are not followed.
bool ReadFileDetails(const std::filesystem::path& path, FileDetails& details);

// Reports whether copies between two existing directories share their contents and need no space.
bool CanClone(const std::filesystem::path& source, const std::filesystem::path& destination);

// Copies one file with its modification time. The copy is always writable.
std::error_code CopyFileWithTime(const std::filesystem::path& source, const std::filesystem::path& destination);

// The SHA-256 in lowercase hexadecimal, or an empty string when the file cannot be read.
std::string HashFile(const std::filesystem::path& path, std::vector<unsigned char>& buffer);

inline std::string HexadecimalText(const unsigned char* bytes, std::size_t count) {
    constexpr char Digits[] = "0123456789abcdef";
    constexpr int BitsPerDigit = 4;
    constexpr unsigned char DigitMask = 0x0f;
    std::string text;
    for (std::size_t index = 0; index < count; ++index) {
        text += Digits[bytes[index] >> BitsPerDigit];
        text += Digits[bytes[index] & DigitMask];
    }
    return text;
}

// Moves a directory to its final name. An existing one ends up at previous, or stays in
// place if that fails.
std::error_code ReplaceDirectory(const std::filesystem::path& replacement, const std::filesystem::path& destination,
    const std::filesystem::path& previous);

void ExcludeFromBackup(const std::filesystem::path& directory);

// Texts for the player and the receipt, in UTF-8.
std::string Describe(const std::error_code& problem);
std::string FormatSize(std::uint64_t bytes);
std::string CurrentTime();
std::string UniqueName();

// Held by at most one process at a time and released when that process ends.
class FileLock {
public:
    explicit FileLock(const std::filesystem::path& path);
    ~FileLock();

    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

    bool Held() const {
        return held_;
    }

    bool Busy() const {
        return busy_;
    }

    const std::error_code& Problem() const {
        return problem_;
    }

private:
    std::intptr_t file_;
    bool held_ = false;
    bool busy_ = false;
    std::error_code problem_;
};

} // namespace cse::game_app::platform
