#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace cse::macos_app {

constexpr char GameDataFolder[] = "GameData";

struct ImportProgress {
    std::uint64_t doneBytes = 0;
    std::uint64_t totalBytes = 0;
};

enum class ImportResult {
    Done,
    Cancelled,
    Busy,
    NoSpace,
    SourceInvalid,
    Failed,
};

struct ImportRequest {
    std::filesystem::path source;
    std::filesystem::path userData;
    std::string sourceType;
    std::string buildId;
    std::string appVersion;
};

// Total size of the files an import would copy, or 0 when the source is unreadable.
std::uint64_t ImportSize(const std::filesystem::path& source);

// Copies the game data into <userData>/GameData. The source is only read, and
// earlier game data stays in place unless the whole import succeeds. keepGoing
// is called on the calling thread; returning false cancels.
ImportResult ImportGameData(const ImportRequest& request,
    const std::function<bool(const ImportProgress&)>& keepGoing, std::string& error);

} // namespace cse::macos_app
