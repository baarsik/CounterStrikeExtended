#pragma once

#include "../game_app/game_data_receipt.h"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace cse::game_app {

// A list of files with their sizes and hashes, as UTF-8 text:
//
//     cse-file-list 1
//     version<TAB>202612.2
//     files<TAB>2
//     <SHA-256><TAB><size><TAB><modification time><TAB><path with slashes>
//
// tools/package_windows.py writes one for the app's own files. The import writes
// one as the receipt of the game data.
struct FileList {
    std::vector<std::pair<std::string, std::string>> properties;
    std::vector<ReceiptFile> files;

    std::string Property(const std::string& name) const;
};

std::string FormatFileList(const FileList& list);

// Refuses anything but a complete list whose paths stay inside its folder.
bool ParseFileList(const std::string& text, FileList& list);

bool ReadFileList(const std::filesystem::path& path, FileList& list);

} // namespace cse::game_app
