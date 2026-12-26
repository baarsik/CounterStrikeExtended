#include "../game_app/import_platform.h"

#include "windows_text.h"

#include <cstdio>
#include <windows.h>

#include <bcrypt.h>
#include <shlwapi.h>

namespace cse::game_app::platform {
namespace {

// Windows counts 100 ns steps since 1601.
constexpr std::int64_t NanosecondsPerFileTimeStep = 100;
constexpr std::int64_t FileTimeStepsBefore1970 = 116444736000000000;
constexpr std::size_t Sha256Bytes = 32;

std::error_code LastProblem() {
    return {static_cast<int>(GetLastError()), std::system_category()};
}

// Virus scanners open new files for a moment, which blocks a rename of their directory.
std::error_code MoveDirectory(const std::filesystem::path& from, const std::filesystem::path& to) {
    constexpr int Attempts = 20;
    constexpr DWORD RetryMilliseconds = 250;
    for (int attempt = 1;; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), 0)) {
            return {};
        }
        const DWORD code = GetLastError();
        if (attempt == Attempts || (code != ERROR_ACCESS_DENIED && code != ERROR_SHARING_VIOLATION)) {
            return {static_cast<int>(code), std::system_category()};
        }
        Sleep(RetryMilliseconds);
    }
}

class Sha256 {
public:
    Sha256() {
        ready_ = BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash_, nullptr, 0, nullptr, 0, 0));
    }

    ~Sha256() {
        if (hash_) {
            BCryptDestroyHash(hash_);
        }
    }

    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    void Add(unsigned char* bytes, DWORD count) {
        ready_ = ready_ && BCRYPT_SUCCESS(BCryptHashData(hash_, bytes, count, 0));
    }

    std::string Finish() {
        unsigned char digest[Sha256Bytes];
        if (!ready_ || !BCRYPT_SUCCESS(BCryptFinishHash(hash_, digest, sizeof(digest), 0))) {
            return {};
        }
        return HexadecimalText(digest, sizeof(digest));
    }

private:
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    bool ready_ = false;
};

} // namespace

bool ReadFileDetails(const std::filesystem::path& path, FileDetails& details) {
    WIN32_FILE_ATTRIBUTE_DATA information{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &information)
        || (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
        return false;
    }
    ULARGE_INTEGER size{};
    size.LowPart = information.nFileSizeLow;
    size.HighPart = information.nFileSizeHigh;
    ULARGE_INTEGER modified{};
    modified.LowPart = information.ftLastWriteTime.dwLowDateTime;
    modified.HighPart = information.ftLastWriteTime.dwHighDateTime;
    details.size = size.QuadPart;
    details.modifiedNanoseconds =
        (static_cast<std::int64_t>(modified.QuadPart) - FileTimeStepsBefore1970) * NanosecondsPerFileTimeStep;
    return true;
}

// NTFS always copies the contents.
bool CanClone(const std::filesystem::path&, const std::filesystem::path&) {
    return false;
}

std::error_code CopyFileWithTime(const std::filesystem::path& source, const std::filesystem::path& destination) {
    if (!CopyFileExW(source.c_str(), destination.c_str(), nullptr, nullptr, nullptr, 0)
        || !SetFileAttributesW(destination.c_str(), FILE_ATTRIBUTE_NORMAL)) {
        return LastProblem();
    }
    return {};
}

std::string HashFile(const std::filesystem::path& path, std::vector<unsigned char>& buffer) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return {};
    }
    Sha256 hash;
    DWORD count = 0;
    BOOL read = FALSE;
    while ((read = ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr)) && count > 0) {
        hash.Add(buffer.data(), count);
    }
    CloseHandle(file);
    return read ? hash.Finish() : std::string();
}

std::error_code ReplaceDirectory(const std::filesystem::path& replacement, const std::filesystem::path& destination,
    const std::filesystem::path& previous) {
    const bool replacing = GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (replacing) {
        if (const std::error_code problem = MoveDirectory(destination, previous)) {
            return problem;
        }
    }
    const std::error_code problem = MoveDirectory(replacement, destination);
    if (problem && replacing) {
        MoveDirectory(previous, destination);
    }
    return problem;
}

// Windows backups leave the folders of installed programs out by default.
void ExcludeFromBackup(const std::filesystem::path&) {}

std::string Describe(const std::error_code& problem) {
    return SystemMessage(static_cast<unsigned long>(problem.value()));
}

std::string FormatSize(std::uint64_t bytes) {
    constexpr UINT Capacity = 32;
    wchar_t text[Capacity];
    return StrFormatByteSizeW(static_cast<LONGLONG>(bytes), text, Capacity) ? Utf8(text) : std::string();
}

std::string CurrentTime() {
    SYSTEMTIME now{};
    GetSystemTime(&now);
    constexpr std::size_t Capacity = 32;
    char text[Capacity];
    std::snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02uZ", now.wYear, now.wMonth, now.wDay, now.wHour,
        now.wMinute, now.wSecond);
    return text;
}

// Short, because many programs still limit paths to 260 characters.
std::string UniqueName() {
    unsigned char bytes[4];
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        return std::to_string(GetCurrentProcessId());
    }
    return HexadecimalText(bytes, sizeof(bytes));
}

FileLock::FileLock(const std::filesystem::path& path)
    : file_(reinterpret_cast<std::intptr_t>(
          CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr))) {
    held_ = reinterpret_cast<HANDLE>(file_) != INVALID_HANDLE_VALUE;
    if (!held_) {
        problem_ = LastProblem();
        busy_ = problem_.value() == ERROR_SHARING_VIOLATION;
    }
}

FileLock::~FileLock() {
    if (held_) {
        CloseHandle(reinterpret_cast<HANDLE>(file_));
    }
}

} // namespace cse::game_app::platform
