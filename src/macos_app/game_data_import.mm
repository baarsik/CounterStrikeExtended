#include "game_data_import.h"

#include "../common/interface_language_catalogue.h"
#include "game_data_receipt.h"
#include "steam_library.h"

#import <CommonCrypto/CommonDigest.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <copyfile.h>
#include <cstring>
#include <fcntl.h>
#include <iterator>
#include <optional>
#include <sys/file.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace cse::macos_app {
namespace {

constexpr char TemporaryPrefix[] = "GameData.importing-";
constexpr char PreviousPrefix[] = "GameData.previous-";
constexpr char LockName[] = "GameData.lock";
constexpr std::uint64_t FreeSpaceReserveBytes = 200ull * 1024 * 1024;
constexpr std::size_t HashBufferBytes = 1024 * 1024;
constexpr std::int64_t NanosecondsPerSecond = 1000000000;
constexpr mode_t ImportedFileMode = 0644;
constexpr mode_t LockFileMode = 0600;

struct SourceFile {
    std::string path;
    std::uint64_t size;
};

std::string Lowercase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](char character) {
        return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
    });
    return text;
}

template <std::size_t Count>
bool Matches(const char* const (&names)[Count], const std::string& name) {
    return std::any_of(std::begin(names), std::end(names), [&name](const char* entry) { return name == entry; });
}

bool IsSkippedDirectory(const std::string& name) {
    constexpr const char* Names[] = {"save", "logs", "addons"};
    return Matches(Names, Lowercase(name));
}

bool IsSkippedFile(const std::filesystem::path& path) {
    constexpr const char* Extensions[] = {".dll", ".dylib", ".so", ".exe", ".sav", ".dem", ".log"};
    constexpr const char* Names[] = {"custom.hpk", "tempdecal.wad"};
    return Matches(Extensions, Lowercase(path.extension().string()))
        || Matches(Names, Lowercase(path.filename().string()));
}

std::vector<std::string> ImportedDirectories() {
    std::vector<std::string> directories{"platform"};
    for (const char* game : {"valve", "cstrike"}) {
        directories.push_back(game);
        directories.push_back(std::string(game) + "_hd");
        for (const auto& language : interface_language::BundledLanguages) {
            directories.push_back(std::string(game) + "_" + language.id);
        }
    }
    return directories;
}

// Lists the regular files to copy. Symbolic links are never followed.
bool ListFiles(const std::filesystem::path& source, std::vector<SourceFile>& files, std::string& error) {
    namespace fs = std::filesystem;
    for (const std::string& directory : ImportedDirectories()) {
        std::error_code problem;
        const auto status = fs::symlink_status(source / directory, problem);
        if (!fs::is_directory(status)) {
            continue;
        }
        fs::recursive_directory_iterator iterator(source / directory, problem);
        const fs::recursive_directory_iterator end;
        while (!problem && iterator != end) {
            const fs::file_status entry = iterator->symlink_status(problem);
            if (problem) {
                break;
            }
            const fs::path& path = iterator->path();
            if (fs::is_directory(entry)) {
                if (iterator.depth() == 0 && IsSkippedDirectory(path.filename().string())) {
                    iterator.disable_recursion_pending();
                }
            } else if (fs::is_regular_file(entry) && !IsSkippedFile(path)) {
                files.push_back({path.lexically_relative(source).string(), iterator->file_size(problem)});
            }
            if (!problem) {
                iterator.increment(problem);
            }
        }
        if (problem) {
            error = "Unable to read " + (source / directory).string() + ": " + problem.message();
            return false;
        }
    }
    return true;
}

std::uint64_t TotalSize(const std::vector<SourceFile>& files) {
    std::uint64_t total = 0;
    for (const SourceFile& file : files) {
        total += file.size;
    }
    return total;
}

NSURL* DirectoryUrl(const std::filesystem::path& path) {
    return [NSURL fileURLWithFileSystemRepresentation:path.c_str() isDirectory:YES relativeToURL:nil];
}

bool CanClone(const std::filesystem::path& source, const std::filesystem::path& destination) {
    struct stat from{};
    struct stat to{};
    if (stat(source.c_str(), &from) != 0 || stat(destination.c_str(), &to) != 0 || from.st_dev != to.st_dev) {
        return false;
    }
    NSNumber* supported = nil;
    return [DirectoryUrl(destination) getResourceValue:&supported forKey:NSURLVolumeSupportsFileCloningKey error:nil]
        && supported.boolValue;
}

std::string Hash(const std::filesystem::path& path, std::vector<unsigned char>& buffer) {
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
    constexpr char Digits[] = "0123456789abcdef";
    constexpr int BitsPerDigit = 4;
    constexpr unsigned char DigitMask = 0x0f;
    std::string text;
    for (const unsigned char byte : digest) {
        text += Digits[byte >> BitsPerDigit];
        text += Digits[byte & DigitMask];
    }
    return text;
}

// Removes a directory this importer created.
void RemoveTree(const std::filesystem::path& path) {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
}

void RemoveLeftovers(const std::filesystem::path& userData) {
    std::error_code problem;
    std::vector<std::filesystem::path> leftovers;
    for (const auto& entry : std::filesystem::directory_iterator(userData, problem)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind(TemporaryPrefix, 0) == 0 || name.rfind(PreviousPrefix, 0) == 0) {
            leftovers.push_back(entry.path());
        }
    }
    for (const auto& path : leftovers) {
        RemoveTree(path);
    }
}

class ImportLock {
public:
    explicit ImportLock(const std::filesystem::path& userData)
        : file_(open((userData / LockName).c_str(), O_CREAT | O_RDWR | O_CLOEXEC, LockFileMode)) {
        held_ = file_ >= 0 && flock(file_, LOCK_EX | LOCK_NB) == 0;
        busy_ = file_ >= 0 && !held_ && errno == EWOULDBLOCK;
    }

    ~ImportLock() {
        if (file_ >= 0) {
            close(file_);
        }
    }

    ImportLock(const ImportLock&) = delete;
    ImportLock& operator=(const ImportLock&) = delete;

    bool Held() const {
        return held_;
    }

    bool Busy() const {
        return busy_;
    }

private:
    int file_;
    bool held_ = false;
    bool busy_ = false;
};

class Importer {
public:
    Importer(const ImportRequest& request, const std::function<bool(const ImportProgress&)>& keepGoing,
        std::string& error)
        : request_(request), keepGoing_(keepGoing), error_(error) {}

    ImportResult Run() {
        std::error_code problem;
        const auto source = std::filesystem::weakly_canonical(request_.source, problem);
        const auto userData = std::filesystem::weakly_canonical(request_.userData, problem);
        if (problem || !IsGameFolder(source)) {
            error_ = "The folder does not contain Counter-Strike's game files.";
            return ImportResult::SourceInvalid;
        }
        const auto relative = source.lexically_relative(userData);
        if (!relative.empty() && *relative.begin() != "..") {
            error_ = "The folder belongs to Counter-Strike Extended. Choose the original game folder.";
            return ImportResult::SourceInvalid;
        }
        std::filesystem::create_directories(userData, problem);
        const ImportLock lock(userData);
        if (!lock.Held()) {
            error_ = lock.Busy() ? "Another import is already running."
                                 : "Unable to write to " + userData.string() + ": " + std::strerror(errno);
            return lock.Busy() ? ImportResult::Busy : ImportResult::Failed;
        }
        RemoveLeftovers(userData);
        if (!ListFiles(source, files_, error_)) {
            return ImportResult::Failed;
        }
        progress_.totalBytes = TotalSize(files_) * 2; // Copied once and verified once.
        if (!HasSpace(source, userData)) {
            return ImportResult::NoSpace;
        }
        const std::string identifier = NSUUID.UUID.UUIDString.UTF8String;
        const auto temporary = userData / (TemporaryPrefix + identifier);
        ImportResult result = Fill(source, temporary);
        if (result == ImportResult::Done) {
            result = Publish(temporary, userData / GameDataFolder, userData / (PreviousPrefix + identifier));
        }
        RemoveTree(temporary);
        return result;
    }

private:
    bool HasSpace(const std::filesystem::path& source, const std::filesystem::path& userData) {
        if (CanClone(source, userData)) {
            return true;
        }
        std::error_code problem;
        const auto space = std::filesystem::space(userData, problem);
        const std::uint64_t needed = TotalSize(files_) + FreeSpaceReserveBytes;
        if (problem || space.available >= needed) {
            return true;
        }
        NSString* amount = [NSByteCountFormatter stringFromByteCount:static_cast<long long>(needed)
                                                          countStyle:NSByteCountFormatterCountStyleFile];
        error_ = "The import needs " + std::string(amount.UTF8String) + " of free disk space.";
        return false;
    }

    ImportResult Fill(const std::filesystem::path& source, const std::filesystem::path& temporary) {
        std::error_code problem;
        for (const SourceFile& file : files_) {
            if (!keepGoing_(progress_)) {
                return ImportResult::Cancelled;
            }
            const auto destination = temporary / file.path;
            std::filesystem::create_directories(destination.parent_path(), problem);
            // COPYFILE_CLONE falls back to a full copy and preserves times.
            constexpr copyfile_flags_t Flags = COPYFILE_CLONE | COPYFILE_NOFOLLOW;
            if (problem || copyfile((source / file.path).c_str(), destination.c_str(), nullptr, Flags) != 0) {
                const int code = problem ? problem.value() : errno;
                error_ = "Unable to copy " + file.path + ": " + std::strerror(code);
                return code == ENOSPC ? ImportResult::NoSpace : ImportResult::Failed;
            }
            chflags(destination.c_str(), 0);
            chmod(destination.c_str(), ImportedFileMode);
            progress_.doneBytes += file.size;
        }
        Receipt receipt;
        const ImportResult verified = Verify(source, temporary, receipt.files);
        if (verified != ImportResult::Done) {
            return verified;
        }
        if (!IsGameFolder(temporary)) {
            error_ = "The copied game files are incomplete.";
            return ImportResult::Failed;
        }
        receipt.sourcePath = source.string();
        receipt.sourceType = request_.sourceType;
        receipt.buildId = request_.buildId;
        receipt.appVersion = request_.appVersion;
        receipt.importedAt = [[[NSISO8601DateFormatter alloc] init] stringFromDate:NSDate.date].UTF8String;
        [DirectoryUrl(temporary) setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil];
        return WriteReceipt(temporary, receipt, error_) ? ImportResult::Done : ImportResult::Failed;
    }

    // Hashes every source and copied file on all cores and records the copies.
    ImportResult Verify(const std::filesystem::path& source, const std::filesystem::path& temporary,
        std::vector<ReceiptFile>& receipts) {
        receipts.resize(files_.size());
        std::atomic<std::size_t> next{0};
        std::atomic<std::uint64_t> verifiedBytes{0};
        std::atomic<std::size_t> failed{files_.size()};
        std::atomic<bool> stop{false};
        std::atomic<unsigned int> running{std::max(1u, std::thread::hardware_concurrency())};
        std::vector<std::thread> workers;
        const unsigned int workerCount = running;
        for (unsigned int worker = 0; worker < workerCount; ++worker) {
            workers.emplace_back([&] {
                std::vector<unsigned char> buffer(HashBufferBytes);
                for (std::size_t index = next++; index < files_.size() && !stop; index = next++) {
                    const SourceFile& file = files_[index];
                    const auto copy = temporary / file.path;
                    struct stat information{};
                    const std::string hash = Hash(copy, buffer);
                    if (hash.empty() || hash != Hash(source / file.path, buffer)
                        || lstat(copy.c_str(), &information) != 0) {
                        failed = index;
                        stop = true;
                        break;
                    }
                    receipts[index] = {file.path, static_cast<std::uint64_t>(information.st_size),
                        information.st_mtimespec.tv_sec * NanosecondsPerSecond + information.st_mtimespec.tv_nsec,
                        hash};
                    verifiedBytes += file.size;
                }
                --running;
            });
        }
        const std::uint64_t copiedBytes = progress_.doneBytes;
        bool cancelled = false;
        while (running > 0) {
            progress_.doneBytes = copiedBytes + verifiedBytes;
            if (!cancelled && !keepGoing_(progress_)) {
                cancelled = true;
                stop = true;
            }
            constexpr auto ProgressInterval = std::chrono::milliseconds(20);
            std::this_thread::sleep_for(ProgressInterval);
        }
        for (std::thread& worker : workers) {
            worker.join();
        }
        if (failed < files_.size()) {
            error_ = "The copy of " + files_[failed].path + " does not match the original.";
            return ImportResult::Failed;
        }
        progress_.doneBytes = progress_.totalBytes;
        return cancelled || !keepGoing_(progress_) ? ImportResult::Cancelled : ImportResult::Done;
    }

    // Replaces the game data in one step where the volume allows it, so there
    // is no moment without usable data.
    ImportResult Publish(const std::filesystem::path& temporary, const std::filesystem::path& destination,
        const std::filesystem::path& previous) {
        struct stat information{};
        const bool replacing = lstat(destination.c_str(), &information) == 0;
        if (!replacing) {
            if (rename(temporary.c_str(), destination.c_str()) == 0) {
                return ImportResult::Done;
            }
        } else if (renamex_np(temporary.c_str(), destination.c_str(), RENAME_SWAP) == 0) {
            return ImportResult::Done; // The previous data now has the temporary name and is removed with it.
        } else if (errno == ENOTSUP && rename(destination.c_str(), previous.c_str()) == 0) {
            if (rename(temporary.c_str(), destination.c_str()) == 0) {
                RemoveTree(previous);
                return ImportResult::Done;
            }
            const int code = errno;
            rename(previous.c_str(), destination.c_str());
            errno = code;
        }
        error_ = "Unable to save the imported game files: " + std::string(std::strerror(errno));
        return ImportResult::Failed;
    }

    const ImportRequest& request_;
    const std::function<bool(const ImportProgress&)>& keepGoing_;
    std::string& error_;
    std::vector<SourceFile> files_;
    ImportProgress progress_;
};

} // namespace

std::uint64_t ImportSize(const std::filesystem::path& source) {
    std::vector<SourceFile> files;
    std::string ignored;
    return ListFiles(source, files, ignored) ? TotalSize(files) : 0;
}

ImportResult ImportGameData(const ImportRequest& request,
    const std::function<bool(const ImportProgress&)>& keepGoing, std::string& error) {
    @autoreleasepool {
        return Importer(request, keepGoing, error).Run();
    }
}

} // namespace cse::macos_app
