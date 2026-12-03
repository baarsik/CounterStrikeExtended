#include "server_form_cache.h"

#include <algorithm>
#include <fstream>
#include <utility>
#include <vector>

namespace cse::forms {
namespace {

namespace fs = std::filesystem;
constexpr unsigned kMaxCachedPeers = 128;
constexpr unsigned kMaxCachedImagesPerPeer = 32;

bool IsDirectory(const fs::path& path) {
    std::error_code error;
    return fs::is_directory(fs::symlink_status(path, error));
}

bool IsPlainFile(const fs::path& path) {
    std::error_code error;
    return fs::is_regular_file(fs::symlink_status(path, error));
}

bool Missing(const fs::path& path) {
    std::error_code error;
    return fs::symlink_status(path, error).type() == fs::file_type::not_found;
}

constexpr std::size_t kDigestHexDigits = 2 * sizeof(Digest);
constexpr std::string_view kWebPExtension = ".webp";
constexpr std::string_view kRgbaExtension = ".rgba";

// Inspects native names so that unrelated entries with unconvertible names cannot throw.
bool IsDigestHex(const fs::path& name) {
    const auto& text = name.native();
    return text.size() == kDigestHexDigits && std::all_of(text.begin(), text.end(), [](auto character) {
        return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
    });
}

// Eviction only removes names this cache creates: endpoint folders and published images, never temporary
// files of a concurrent store, symbolic links or unrelated entries.
bool IsEndpointFolder(const fs::path& path) {
    return IsDigestHex(path.filename()) && IsDirectory(path);
}

bool IsCachedImage(const fs::path& path) {
    const auto extension = path.extension();
    const bool image = extension == fs::path(kWebPExtension) || extension == fs::path(kRgbaExtension);
    return image && IsDigestHex(path.stem()) && IsPlainFile(path);
}

// Records a use so that least-recently-used eviction keeps entries that reconnecting clients still load.
void Touch(const fs::path& path) {
    std::error_code error;
    fs::last_write_time(path, fs::file_time_type::clock::now(), error);
}

// Ensures room for one new entry, removing the least recently used evictable entries when the directory is full.
bool MakeRoom(const fs::path& directory, unsigned limit, bool (*evictable)(const fs::path&)) {
    std::vector<std::pair<fs::file_time_type, fs::path>> candidates;
    std::size_t count = 0;
    std::error_code error;
    fs::directory_iterator entry(directory, error);
    for (; !error && entry != fs::directory_iterator(); entry.increment(error)) {
        ++count;
        const auto& path = entry->path();
        std::error_code timeError;
        const auto time = fs::last_write_time(path, timeError);
        if (!timeError && evictable(path)) {
            candidates.emplace_back(time, path);
        }
    }
    if (error) {
        return false;
    }
    if (count < limit) {
        return true;
    }
    const std::size_t excess = count - limit + 1;
    if (candidates.size() < excess) {
        return false;
    }
    std::partial_sort(candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(excess), candidates.end());
    for (std::size_t index = 0; index < excess; ++index) {
        const auto& path = candidates[index].second;
        // Recheck immediately before removal; remove_all deletes links inside a folder without following them.
        if (!evictable(path)) {
            return false;
        }
        fs::remove_all(path, error);
        if (error) {
            return false;
        }
    }
    return true;
}

bool Directory(const fs::path& path) {
    if (Missing(path)) {
        std::error_code error;
        fs::create_directory(path, error);
    }
    return IsDirectory(path);
}

std::string CacheName(AssetKind kind, const Digest& digest) {
    return EncodeHex(digest.data(), digest.size()) + std::string(IsWebPImage(kind) ? kWebPExtension : kRgbaExtension);
}

bool SameProof(const Digest& expected, const Digest& received) {
    unsigned differences = 0;
    for (unsigned i = 0; i < expected.size(); ++i) {
        differences |= expected[i] ^ received[i];
    }
    return differences == 0;
}

} // namespace

AssetCache::AssetCache(fs::path root, std::string_view peer) : root_(std::move(root)) {
    const auto digest = Hash(peer);
    scope_ = root_ / EncodeHex(digest.data(), digest.size());
}

std::optional<Image> AssetCache::Load(
    AssetKind kind, const Digest& digest, const Digest& proof, const Nonce& nonce, std::size_t length) const {
    if (!IsPersistentImage(kind) || length > kMaxImageBytes || !root_.is_absolute() || !IsDirectory(root_) ||
        !IsDirectory(scope_)) {
        return std::nullopt;
    }
    const auto path = scope_ / CacheName(kind, digest);
    std::error_code error;
    if (!IsPlainFile(path) || fs::file_size(path, error) != length || error) {
        return std::nullopt;
    }
    std::ifstream file(path, std::ios::binary);
    std::string bytes(length, '\0');
    if (!file.read(bytes.data(), static_cast<std::streamsize>(length)) ||
        file.peek() != std::char_traits<char>::eof() || Hash(bytes) != digest ||
        !SameProof(MakeProof(nonce, bytes), proof)) {
        return std::nullopt;
    }
    Image image;
    if (!ParseImage(kind, bytes, image)) {
        return std::nullopt;
    }
    Touch(path);
    Touch(scope_);
    return image;
}

void AssetCache::Store(AssetKind kind, const Digest& digest, const Nonce& nonce, std::string_view bytes) const {
    Image image;
    if (!IsPersistentImage(kind) || !ParseImage(kind, bytes, image) || Hash(bytes) != digest ||
        !root_.is_absolute() || !Directory(root_) ||
        (!IsDirectory(scope_) && (!MakeRoom(root_, kMaxCachedPeers, IsEndpointFolder) || !Directory(scope_)))) {
        return;
    }
    const auto filename = CacheName(kind, digest);
    const auto path = scope_ / filename;
    if (!Missing(path) && !IsPlainFile(path)) {
        return;
    }
    if (Missing(path) && !MakeRoom(scope_, kMaxCachedImagesPerPeer, IsCachedImage)) {
        return;
    }
    const auto partial = scope_ / (filename + "." + EncodeHex(nonce.data(), nonce.size()) + ".tmp");
    if (!Missing(partial)) {
        return;
    }
    std::ofstream file(partial, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
    std::error_code error;
    if (file) {
        // A same-name entry always represents the same content. Concurrent connections can publish either copy.
        fs::rename(partial, path, error);
    }
    fs::remove(partial, error);
    Touch(scope_);
}

} // namespace cse::forms
