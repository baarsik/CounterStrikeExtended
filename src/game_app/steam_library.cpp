#include "steam_library.h"

#include "../common/ascii_text.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>
#include <vector>

namespace cse::game_app {
namespace {

constexpr std::uintmax_t MaximumFileBytes = 4 * 1024 * 1024;
constexpr int MaximumDepth = 16;
// Steam's fully installed bit in an application manifest's StateFlags.
constexpr std::uint32_t FullyInstalledFlag = 4;

struct Node {
    std::string key;
    std::string value;
    std::vector<Node> children;
};

// Parses Valve's KeyValues text: quoted keys followed by a quoted value or a block.
class Parser {
public:
    explicit Parser(std::string text) : text_(std::move(text)) {}

    bool Parse(std::vector<Node>& nodes) {
        return ParseBlock(nodes, 0) && position_ == text_.size();
    }

private:
    void SkipSpace() {
        while (position_ < text_.size()) {
            const char character = text_[position_];
            if (character == ' ' || character == '\t' || character == '\r' || character == '\n') {
                ++position_;
            } else if (text_.compare(position_, 2, "//") == 0) {
                position_ = std::min(text_.find('\n', position_), text_.size());
            } else {
                break;
            }
        }
    }

    bool ParseString(std::string& value) {
        if (position_ >= text_.size() || text_[position_] != '"') {
            return false;
        }
        ++position_;
        while (position_ < text_.size() && text_[position_] != '"') {
            if (text_[position_] == '\\' && position_ + 1 < text_.size()) {
                ++position_;
            }
            value += text_[position_];
            ++position_;
        }
        if (position_ >= text_.size()) {
            return false;
        }
        ++position_;
        return true;
    }

    bool ParseBlock(std::vector<Node>& nodes, int depth) {
        if (depth > MaximumDepth) {
            return false;
        }
        while (true) {
            SkipSpace();
            if (position_ >= text_.size()) {
                return depth == 0;
            }
            if (text_[position_] == '}') {
                if (depth == 0) {
                    return false;
                }
                ++position_;
                return true;
            }
            Node node;
            if (!ParseString(node.key)) {
                return false;
            }
            SkipSpace();
            if (position_ < text_.size() && text_[position_] == '{') {
                ++position_;
                if (!ParseBlock(node.children, depth + 1)) {
                    return false;
                }
            } else if (!ParseString(node.value)) {
                return false;
            }
            nodes.push_back(std::move(node));
        }
    }

    std::string text_;
    std::size_t position_ = 0;
};

const Node* Find(const std::vector<Node>& nodes, const char* key) {
    for (const Node& node : nodes) {
        if (ascii_text::Lowercase(node.key) == ascii_text::Lowercase(key)) {
            return &node;
        }
    }
    return nullptr;
}

std::optional<Node> ReadRoot(const std::filesystem::path& path, const char* key) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error) || std::filesystem::file_size(path, error) > MaximumFileBytes
        || error) {
        return std::nullopt;
    }
    std::ifstream input(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    std::vector<Node> nodes;
    if (!Parser(std::move(text)).Parse(nodes)) {
        return std::nullopt;
    }
    const Node* root = Find(nodes, key);
    return root ? std::optional<Node>(*root) : std::nullopt;
}

std::vector<std::filesystem::path> Libraries(const std::filesystem::path& steamRoot) {
    std::vector<std::filesystem::path> libraries{steamRoot};
    const auto folders = ReadRoot(steamRoot / "steamapps/libraryfolders.vdf", "libraryfolders");
    if (!folders) {
        return libraries;
    }
    for (const Node& entry : folders->children) {
        const Node* path = Find(entry.children, "path");
        // Older clients store the library path as the entry's own value.
        const auto library = std::filesystem::u8path(path ? path->value : entry.value).make_preferred();
        if (library.is_absolute() && std::find(libraries.begin(), libraries.end(), library) == libraries.end()) {
            libraries.push_back(library);
        }
    }
    return libraries;
}

// A colon starts a drive or an alternate stream on Windows, which also ignores dots and spaces at the end.
bool IsPlainName(const std::string& name) {
    return !name.empty() && name.find_first_of("/\\:") == std::string::npos && name.back() != '.' && name.back() != ' ';
}

SteamCopy ReadCopy(const std::filesystem::path& library) {
    SteamCopy copy;
    copy.state = CopyState::NotInstalled;
    const auto manifest = ReadRoot(library / "steamapps/appmanifest_10.acf", "AppState");
    if (!manifest) {
        return copy;
    }
    const Node* flags = Find(manifest->children, "StateFlags");
    const Node* directory = Find(manifest->children, "installdir");
    if (!flags || !directory || !IsPlainName(directory->value)) {
        return copy;
    }
    std::uint32_t state = 0;
    const char* end = flags->value.data() + flags->value.size();
    const auto parsed = std::from_chars(flags->value.data(), end, state);
    if (parsed.ec != std::errc() || parsed.ptr != end) {
        return copy;
    }
    if ((state & FullyInstalledFlag) == 0) {
        copy.state = CopyState::Downloading;
        return copy;
    }
    const auto root = library / "steamapps" / "common" / std::filesystem::u8path(directory->value);
    if (IsGameFolder(root)) {
        copy.state = CopyState::Installed;
        copy.root = root;
        if (const Node* build = Find(manifest->children, "buildid")) {
            copy.buildId = build->value;
        }
    }
    return copy;
}

} // namespace

bool IsGameFolder(const std::filesystem::path& root) {
    constexpr const char* RequiredFiles[] = {
        "valve/liblist.gam", "valve/gfx.wad", "valve/halflife.wad",
        "cstrike/liblist.gam", "cstrike/cstrike.wad", "cstrike/maps/de_dust2.bsp",
    };
    return std::all_of(std::begin(RequiredFiles), std::end(RequiredFiles), [&root](const char* name) {
        std::error_code error;
        const auto path = root / name;
        return std::filesystem::is_regular_file(path, error) && std::filesystem::file_size(path, error) > 0 && !error;
    });
}

SteamCopy FindSteamCopy(const std::filesystem::path& steamRoot) {
    SteamCopy best;
    std::error_code error;
    if (!std::filesystem::is_directory(steamRoot, error)) {
        return best;
    }
    for (const auto& library : Libraries(steamRoot)) {
        SteamCopy copy = ReadCopy(library);
        if (copy.state > best.state) {
            best = std::move(copy);
        }
    }
    return best;
}

} // namespace cse::game_app
