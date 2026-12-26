#include "file_list.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>

namespace cse::game_app {
namespace {

constexpr char Header[] = "cse-file-list 1";
constexpr char CountProperty[] = "files";
constexpr char Separator = '\t';
constexpr std::size_t HashCharacters = 64;
constexpr std::uintmax_t MaximumListBytes = 64 * 1024 * 1024;

// Takes the text up to a delimiter, which has to be there.
bool Take(std::string_view& text, char delimiter, std::string_view& part) {
    const std::size_t end = text.find(delimiter);
    if (end == std::string_view::npos) {
        return false;
    }
    part = text.substr(0, end);
    text.remove_prefix(end + 1);
    return true;
}

template <typename Number>
bool ParseNumber(std::string_view text, Number& number) {
    const char* end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, number);
    return parsed.ec == std::errc() && parsed.ptr == end;
}

// A colon starts a drive or an alternate stream.
bool IsContainedPath(std::string_view path) {
    if (path.empty() || path.find_first_of("\\:") != std::string_view::npos) {
        return false;
    }
    for (std::size_t start = 0; start <= path.size();) {
        const std::size_t end = std::min(path.find('/', start), path.size());
        const std::string_view name = path.substr(start, end - start);
        if (name.empty() || name == "." || name == "..") {
            return false;
        }
        start = end + 1;
    }
    return true;
}

bool ParseFile(std::string_view line, ReceiptFile& file) {
    std::string_view hash;
    std::string_view size;
    std::string_view modified;
    if (!Take(line, Separator, hash) || !Take(line, Separator, size) || !Take(line, Separator, modified)
        || hash.size() != HashCharacters || !ParseNumber(size, file.size)
        || !ParseNumber(modified, file.modifiedNanoseconds) || !IsContainedPath(line)) {
        return false;
    }
    file.sha256 = hash;
    file.path = line;
    return true;
}

} // namespace

std::string FileList::Property(const std::string& name) const {
    for (const auto& property : properties) {
        if (property.first == name) {
            return property.second;
        }
    }
    return {};
}

std::string FormatFileList(const FileList& list) {
    std::string text = std::string(Header) + '\n';
    for (const auto& property : list.properties) {
        text += property.first + Separator + property.second + '\n';
    }
    text += std::string(CountProperty) + Separator + std::to_string(list.files.size()) + '\n';
    for (const ReceiptFile& file : list.files) {
        text += file.sha256 + Separator + std::to_string(file.size) + Separator
            + std::to_string(file.modifiedNanoseconds) + Separator + file.path + '\n';
    }
    return text;
}

bool ParseFileList(const std::string& text, FileList& list) {
    std::string_view rest = text;
    std::string_view line;
    if (!Take(rest, '\n', line) || line != Header) {
        return false;
    }
    std::size_t count = 0;
    while (true) {
        std::string_view name;
        if (!Take(rest, '\n', line) || !Take(line, Separator, name)) {
            return false;
        }
        if (name == CountProperty) {
            if (!ParseNumber(line, count)) {
                return false;
            }
            break;
        }
        list.properties.emplace_back(name, line);
    }
    while (Take(rest, '\n', line)) {
        ReceiptFile file;
        if (!ParseFile(line, file)) {
            return false;
        }
        list.files.push_back(std::move(file));
    }
    return rest.empty() && count > 0 && list.files.size() == count;
}

bool ReadFileList(const std::filesystem::path& path, FileList& list) {
    std::error_code problem;
    const std::uintmax_t bytes = std::filesystem::file_size(path, problem);
    if (problem || bytes > MaximumListBytes) {
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    return ParseFileList(text, list);
}

} // namespace cse::game_app
