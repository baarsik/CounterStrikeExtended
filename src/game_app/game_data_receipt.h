#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cse::game_app {

constexpr int ReceiptSchema = 1;
#if defined(_WIN32)
constexpr char ReceiptName[] = "receipt.txt";
#else
constexpr char ReceiptName[] = "receipt.json";
#endif

struct ReceiptFile {
    std::string path;
    std::uint64_t size = 0;
    std::int64_t modifiedNanoseconds = 0;
    std::string sha256;
};

struct Receipt {
    std::string sourcePath;
    std::string sourceType;
    std::string buildId;
    std::string importedAt;
    std::string appVersion;
    std::vector<ReceiptFile> files;
};

enum class GameDataState {
    Missing,
    Damaged,
    Valid,
};

bool WriteReceipt(const std::filesystem::path& gameData, const Receipt& receipt, std::string& error);

// Missing: no usable receipt, so nothing was imported. Damaged: a listed file
// is gone or its size or modification time differs from the import.
GameDataState CheckGameData(const std::filesystem::path& gameData);

} // namespace cse::game_app
