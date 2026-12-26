#include "../game_app/import_platform.h"

#import <CommonCrypto/CommonDigest.h>
#import <Foundation/Foundation.h>

#include <cerrno>
#include <copyfile.h>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace cse::game_app::platform {
namespace {

constexpr std::int64_t NanosecondsPerSecond = 1000000000;
constexpr mode_t ImportedFileMode = 0644;
constexpr mode_t LockFileMode = 0600;

std::error_code LastProblem() {
    return {errno, std::generic_category()};
}

NSURL* DirectoryUrl(const std::filesystem::path& path) {
    return [NSURL fileURLWithFileSystemRepresentation:path.c_str() isDirectory:YES relativeToURL:nil];
}

} // namespace

bool ReadFileDetails(const std::filesystem::path& path, FileDetails& details) {
    struct stat information{};
    if (lstat(path.c_str(), &information) != 0 || !S_ISREG(information.st_mode)) {
        return false;
    }
    details.size = static_cast<std::uint64_t>(information.st_size);
    details.modifiedNanoseconds =
        information.st_mtimespec.tv_sec * NanosecondsPerSecond + information.st_mtimespec.tv_nsec;
    return true;
}

bool CanClone(const std::filesystem::path& source, const std::filesystem::path& destination) {
    @autoreleasepool {
        struct stat from{};
        struct stat to{};
        if (stat(source.c_str(), &from) != 0 || stat(destination.c_str(), &to) != 0 || from.st_dev != to.st_dev) {
            return false;
        }
        NSNumber* supported = nil;
        return [DirectoryUrl(destination) getResourceValue:&supported
                                                    forKey:NSURLVolumeSupportsFileCloningKey
                                                     error:nil]
            && supported.boolValue;
    }
}

std::error_code CopyFileWithTime(const std::filesystem::path& source, const std::filesystem::path& destination) {
    // COPYFILE_CLONE falls back to a full copy and preserves times.
    constexpr copyfile_flags_t Flags = COPYFILE_CLONE | COPYFILE_NOFOLLOW;
    if (copyfile(source.c_str(), destination.c_str(), nullptr, Flags) != 0) {
        return LastProblem();
    }
    chflags(destination.c_str(), 0);
    chmod(destination.c_str(), ImportedFileMode);
    return {};
}

std::string HashFile(const std::filesystem::path& path, std::vector<unsigned char>& buffer) {
    const int file = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (file < 0) {
        return {};
    }
    CC_SHA256_CTX context;
    CC_SHA256_Init(&context);
    ssize_t count = 0;
    while ((count = read(file, buffer.data(), buffer.size())) > 0) {
        CC_SHA256_Update(&context, buffer.data(), static_cast<CC_LONG>(count));
    }
    close(file);
    if (count < 0) {
        return {};
    }
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(digest, &context);
    return HexadecimalText(digest, sizeof(digest));
}

// Swaps the directories in one step where the volume allows it, so there is no
// moment without usable data.
std::error_code ReplaceDirectory(const std::filesystem::path& replacement, const std::filesystem::path& destination,
    const std::filesystem::path& previous) {
    struct stat information{};
    if (lstat(destination.c_str(), &information) != 0) {
        return rename(replacement.c_str(), destination.c_str()) == 0 ? std::error_code() : LastProblem();
    }
    if (renamex_np(replacement.c_str(), destination.c_str(), RENAME_SWAP) == 0) {
        // The previous data now has the replacement's name.
        rename(replacement.c_str(), previous.c_str());
        return {};
    }
    if (errno != ENOTSUP || rename(destination.c_str(), previous.c_str()) != 0) {
        return LastProblem();
    }
    if (rename(replacement.c_str(), destination.c_str()) != 0) {
        const std::error_code problem = LastProblem();
        rename(previous.c_str(), destination.c_str());
        return problem;
    }
    return {};
}

void ExcludeFromBackup(const std::filesystem::path& directory) {
    @autoreleasepool {
        [DirectoryUrl(directory) setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil];
    }
}

std::string Describe(const std::error_code& problem) {
    return problem.message();
}

std::string FormatSize(std::uint64_t bytes) {
    @autoreleasepool {
        return [NSByteCountFormatter stringFromByteCount:static_cast<long long>(bytes)
                                              countStyle:NSByteCountFormatterCountStyleFile].UTF8String;
    }
}

std::string CurrentTime() {
    @autoreleasepool {
        return [[[NSISO8601DateFormatter alloc] init] stringFromDate:NSDate.date].UTF8String;
    }
}

std::string UniqueName() {
    @autoreleasepool {
        return NSUUID.UUID.UUIDString.UTF8String;
    }
}

FileLock::FileLock(const std::filesystem::path& path)
    : file_(open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, LockFileMode)) {
    held_ = file_ >= 0 && flock(static_cast<int>(file_), LOCK_EX | LOCK_NB) == 0;
    if (!held_) {
        problem_ = LastProblem();
        busy_ = file_ >= 0 && problem_ == std::errc::operation_would_block;
    }
}

FileLock::~FileLock() {
    if (file_ >= 0) {
        close(static_cast<int>(file_));
    }
}

} // namespace cse::game_app::platform
