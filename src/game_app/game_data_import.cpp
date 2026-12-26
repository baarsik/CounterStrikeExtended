#include "game_data_import.h"

#include "../common/ascii_text.h"
#include "../common/interface_language_catalogue.h"
#include "game_data_receipt.h"
#include "import_platform.h"
#include "steam_library.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iterator>
#include <thread>
#include <vector>

namespace cse::game_app {
namespace {

constexpr char TemporaryPrefix[] = "GameData.importing-";
constexpr char PreviousPrefix[] = "GameData.previous-";
constexpr char LockName[] = "GameData.lock";
constexpr std::uint64_t FreeSpaceReserveBytes = 200ull * 1024 * 1024;
constexpr std::size_t HashBufferBytes = 1024 * 1024;

struct SourceFile {
    std::string path;
    std::uint64_t size;
};

template <std::size_t Count>
bool Matches(const char* const (&names)[Count], const std::string& name) {
    return std::any_of(std::begin(names), std::end(names), [&name](const char* entry) { return name == entry; });
}

bool IsSkippedDirectory(const std::string& name) {
    constexpr const char* Names[] = {"save", "logs", "addons"};
    return Matches(Names, ascii_text::Lowercase(name));
}

bool IsSkippedFile(const std::filesystem::path& path) {
    constexpr const char* Extensions[] = {".dll", ".dylib", ".so", ".exe", ".sav", ".dem", ".log"};
    constexpr const char* Names[] = {"custom.hpk", "tempdecal.wad"};
    return Matches(Extensions, ascii_text::Lowercase(path.extension().u8string()))
        || Matches(Names, ascii_text::Lowercase(path.filename().u8string()));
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
                if (iterator.depth() == 0 && IsSkippedDirectory(path.filename().u8string())) {
                    iterator.disable_recursion_pending();
                }
            } else if (fs::is_regular_file(entry) && !IsSkippedFile(path)) {
                files.push_back({path.lexically_relative(source).generic_u8string(), iterator->file_size(problem)});
            }
            if (!problem) {
                iterator.increment(problem);
            }
        }
        if (problem) {
            error = "Unable to read " + (source / directory).u8string() + ": " + platform::Describe(problem);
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

// Removes a directory this importer created.
void RemoveTree(const std::filesystem::path& path) {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
}

// An import replaces only what an earlier import created.
bool IsReplaceable(const std::filesystem::path& gameData) {
    std::error_code problem;
    return !std::filesystem::exists(gameData, problem) || std::filesystem::exists(gameData / ReceiptName, problem)
        || std::filesystem::is_empty(gameData, problem);
}

void RemoveLeftovers(const std::filesystem::path& storage) {
    std::error_code problem;
    std::vector<std::filesystem::path> leftovers;
    for (const auto& entry : std::filesystem::directory_iterator(storage, problem)) {
        const std::string name = entry.path().filename().u8string();
        if (name.rfind(TemporaryPrefix, 0) == 0 || name.rfind(PreviousPrefix, 0) == 0) {
            leftovers.push_back(entry.path());
        }
    }
    for (const auto& path : leftovers) {
        RemoveTree(path);
    }
}

class Importer {
public:
    Importer(const ImportRequest& request, const std::function<bool(const ImportProgress&)>& keepGoing,
        std::string& error)
        : request_(request), keepGoing_(keepGoing), error_(error) {}

    ImportResult Run() {
        std::error_code problem;
        const auto source = std::filesystem::weakly_canonical(request_.source, problem);
        const auto storage = std::filesystem::weakly_canonical(request_.storage, problem);
        if (problem || !IsGameFolder(source)) {
            error_ = "The folder does not contain Counter-Strike's game files.";
            return ImportResult::SourceInvalid;
        }
        const auto relative = source.lexically_relative(storage);
        if (!relative.empty() && *relative.begin() != "..") {
            error_ = "The folder belongs to Counter-Strike Extended. Choose the original game folder.";
            return ImportResult::SourceInvalid;
        }
        std::filesystem::create_directories(storage, problem);
        const platform::FileLock lock(storage / LockName);
        if (!lock.Held()) {
            error_ = lock.Busy() ? "Another import is already running."
                                 : "Unable to write to " + storage.u8string() + ": " + platform::Describe(lock.Problem());
            return lock.Busy() ? ImportResult::Busy : ImportResult::Failed;
        }
        const auto destination = storage / GameDataFolder;
        if (!IsReplaceable(destination)) {
            error_ = "The folder " + destination.u8string() + " has files that Counter-Strike Extended did not import. "
                "Move them to another place.";
            return ImportResult::Failed;
        }
        RemoveLeftovers(storage);
        if (!ListFiles(source, files_, error_)) {
            return ImportResult::Failed;
        }
        progress_.totalBytes = TotalSize(files_) * 2; // Copied once and verified once.
        if (!HasSpace(source, storage)) {
            return ImportResult::NoSpace;
        }
        const std::string identifier = platform::UniqueName();
        const auto temporary = storage / (TemporaryPrefix + identifier);
        ImportResult result = Fill(source, temporary);
        if (result == ImportResult::Done) {
            result = Publish(temporary, destination, storage / (PreviousPrefix + identifier));
        }
        RemoveTree(temporary);
        return result;
    }

private:
    bool HasSpace(const std::filesystem::path& source, const std::filesystem::path& storage) {
        if (platform::CanClone(source, storage)) {
            return true;
        }
        std::error_code problem;
        const auto space = std::filesystem::space(storage, problem);
        const std::uint64_t needed = TotalSize(files_) + FreeSpaceReserveBytes;
        if (problem || space.available >= needed) {
            return true;
        }
        error_ = "The import needs " + platform::FormatSize(needed) + " of free disk space.";
        return false;
    }

    ImportResult Fill(const std::filesystem::path& source, const std::filesystem::path& temporary) {
        std::error_code problem;
        for (const SourceFile& file : files_) {
            if (!keepGoing_(progress_)) {
                return ImportResult::Cancelled;
            }
            const auto path = std::filesystem::u8path(file.path);
            const auto destination = temporary / path;
            std::filesystem::create_directories(destination.parent_path(), problem);
            if (!problem) {
                problem = platform::CopyFileWithTime(source / path, destination);
            }
            if (problem) {
                error_ = "Unable to copy " + file.path + ": " + platform::Describe(problem);
                return problem == std::errc::no_space_on_device ? ImportResult::NoSpace : ImportResult::Failed;
            }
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
        receipt.sourcePath = source.u8string();
        receipt.sourceType = request_.sourceType;
        receipt.buildId = request_.buildId;
        receipt.appVersion = request_.appVersion;
        receipt.importedAt = platform::CurrentTime();
        platform::ExcludeFromBackup(temporary);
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
                    const auto path = std::filesystem::u8path(file.path);
                    platform::FileDetails details;
                    const std::string hash = platform::HashFile(temporary / path, buffer);
                    if (hash.empty() || hash != platform::HashFile(source / path, buffer)
                        || !platform::ReadFileDetails(temporary / path, details)) {
                        failed = index;
                        stop = true;
                        break;
                    }
                    receipts[index] = {file.path, details.size, details.modifiedNanoseconds, hash};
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

    ImportResult Publish(const std::filesystem::path& temporary, const std::filesystem::path& destination,
        const std::filesystem::path& previous) {
        const std::error_code problem = platform::ReplaceDirectory(temporary, destination, previous);
        if (problem) {
            error_ = "Unable to save the imported game files: " + platform::Describe(problem);
            return ImportResult::Failed;
        }
        RemoveTree(previous);
        return ImportResult::Done;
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
    return Importer(request, keepGoing, error).Run();
}

} // namespace cse::game_app
