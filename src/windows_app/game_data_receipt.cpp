#include "../game_app/game_data_receipt.h"

#include "../game_app/import_platform.h"
#include "../game_app/translation.h"
#include "file_list.h"

#include <algorithm>
#include <fstream>

namespace cse::game_app {
namespace {

bool MatchesReceipt(const std::filesystem::path& gameData, const ReceiptFile& file) {
    platform::FileDetails details;
    return platform::ReadFileDetails(gameData / std::filesystem::u8path(file.path), details)
        && details.size == file.size && details.modifiedNanoseconds == file.modifiedNanoseconds;
}

} // namespace

bool WriteReceipt(const std::filesystem::path& gameData, const Receipt& receipt, std::string& error) {
    const FileList list{{
        {"source", receipt.sourcePath},
        {"sourceType", receipt.sourceType},
        {"steamBuildId", receipt.buildId},
        {"importedAt", receipt.importedAt},
        {"appVersion", receipt.appVersion},
    }, receipt.files};
    const std::string text = FormatFileList(list);
    std::ofstream output(gameData / ReceiptName, std::ios::binary);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    if (!output) {
        error = Translate(TextId::ReceiptNotWritten);
        return false;
    }
    return true;
}

GameDataState CheckGameData(const std::filesystem::path& gameData) {
    FileList list;
    if (!ReadFileList(gameData / ReceiptName, list)) {
        return GameDataState::Missing;
    }
    const bool valid = std::all_of(list.files.begin(), list.files.end(), [&gameData](const ReceiptFile& file) {
        return MatchesReceipt(gameData, file);
    });
    return valid ? GameDataState::Valid : GameDataState::Damaged;
}

} // namespace cse::game_app
