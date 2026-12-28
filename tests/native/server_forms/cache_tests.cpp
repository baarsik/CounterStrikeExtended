#include "../../../src/cstrike/cl_dll/server_form_cache.h"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace cse::forms;
namespace fs = std::filesystem;

namespace {

constexpr unsigned kImagesPerEndpoint = 32;
constexpr unsigned kEndpoints = 128;
constexpr auto kKind = AssetKind::PersistentImage;

// A distinct valid 1x1 RGBA image for each index: a 16-bit little-endian width and height of one, then the
// index's two low bytes as red and green with fixed blue and opaque alpha.
std::string Pixel(unsigned index) {
    constexpr char kOnePixelHeader[] = {1, 0, 1, 0};
    constexpr unsigned kByteBits = 8;
    constexpr unsigned kByteMask = 0xff;
    constexpr char kBlue = '\x7f';
    constexpr char kOpaque = '\xff';
    std::string bytes(kOnePixelHeader, sizeof(kOnePixelHeader));
    bytes += static_cast<char>(index & kByteMask);
    bytes += static_cast<char>((index >> kByteBits) & kByteMask);
    bytes += kBlue;
    bytes += kOpaque;
    return bytes;
}

bool Cached(const AssetCache& cache, const std::string& bytes, const Nonce& nonce) {
    return cache.Load(kKind, Hash(bytes), MakeProof(nonce, bytes), nonce, bytes.size()).has_value();
}

fs::path Scope(const fs::path& root, std::string_view peer) {
    const auto digest = Hash(peer);
    return root / EncodeHex(digest.data(), digest.size());
}

fs::path ImagePath(const fs::path& scope, const std::string& bytes) {
    const auto digest = Hash(bytes);
    return scope / (EncodeHex(digest.data(), digest.size()) + ".rgba");
}

void Age(const fs::path& path, unsigned order) {
    // Older entries get earlier distinct times, independent of the filesystem's timestamp resolution.
    constexpr auto kAge = std::chrono::hours(24);
    fs::last_write_time(path, fs::file_time_type::clock::now() - kAge + std::chrono::seconds(order));
}

void ImageEviction(const fs::path& root) {
    Nonce nonce{};
    constexpr char peer[] = "127.0.0.1:27020";
    AssetCache cache(root, peer);
    const auto scope = Scope(root, peer);
    for (unsigned index = 0; index < kImagesPerEndpoint; ++index) {
        cache.Store(kKind, Hash(Pixel(index)), nonce, Pixel(index));
    }
    for (unsigned index = 0; index < kImagesPerEndpoint; ++index) {
        assert(fs::is_regular_file(ImagePath(scope, Pixel(index))));
        Age(ImagePath(scope, Pixel(index)), index);
    }
    // Loading the oldest image marks it as recently used.
    assert(Cached(cache, Pixel(0), nonce));
    // A symbolic link with a cache-shaped name occupies a slot but is never evicted.
    const auto target = root / "outside.rgba";
    {
        std::ofstream(target) << "keep";
    }
    const auto link = ImagePath(scope, Pixel(kImagesPerEndpoint + 1));
    fs::remove(ImagePath(scope, Pixel(kImagesPerEndpoint - 1)));
    std::error_code linkError;
    fs::create_symlink(target, link, linkError);
#if defined(_WIN32)
    if (linkError) {
        // Windows allows links only with an extra right. A folder is no image either, so it is not evicted.
        fs::create_directory(link);
    }
#else
    assert(!linkError);
#endif
    cache.Store(kKind, Hash(Pixel(kImagesPerEndpoint)), nonce, Pixel(kImagesPerEndpoint));
    assert(Cached(cache, Pixel(kImagesPerEndpoint), nonce));
    assert(Cached(cache, Pixel(0), nonce));
    assert(!Cached(cache, Pixel(1), nonce));
    assert(Cached(cache, Pixel(2), nonce));
    assert(linkError ? fs::is_directory(link) : fs::is_symlink(fs::symlink_status(link)));
    assert(fs::is_regular_file(target));
    std::size_t entries = 0;
    for (const auto& entry : fs::directory_iterator(scope)) {
        static_cast<void>(entry);
        ++entries;
    }
    assert(entries == kImagesPerEndpoint);
}

void EndpointEviction(const fs::path& root) {
    Nonce nonce{};
    const auto bytes = Pixel(0);
    constexpr char recent[] = "127.0.0.1:27021";
    constexpr char fresh[] = "127.0.0.1:27022";
    AssetCache recentCache(root, recent);
    recentCache.Store(kKind, Hash(bytes), nonce, bytes);
    // Unrelated folders count toward the limit but are not evicted, even when they are the oldest.
    const auto unrelated = root / "unrelated";
    fs::create_directory(unrelated);
    Age(unrelated, 0);
    std::vector<fs::path> stale;
    for (unsigned index = 2; index < kEndpoints; ++index) {
        const auto digest = Hash("stale-" + std::to_string(index));
        stale.push_back(root / EncodeHex(digest.data(), digest.size()));
        fs::create_directory(stale.back());
        Age(stale.back(), index);
    }
    Age(Scope(root, recent), 0);
    assert(Cached(recentCache, bytes, nonce));
    AssetCache freshCache(root, fresh);
    freshCache.Store(kKind, Hash(bytes), nonce, bytes);
    assert(Cached(freshCache, bytes, nonce));
    assert(Cached(recentCache, bytes, nonce));
    assert(fs::is_directory(unrelated));
    assert(!fs::exists(stale.front()));
    assert(fs::is_directory(stale[1]));
}

} // namespace

int main() {
    // Windows limits a path to 260 characters, and the names in the cache need 170 of them.
    const std::filesystem::path temporary = std::filesystem::temp_directory_path();
    const auto run = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root = temporary / ("cache-test-" + std::to_string(run));
    const std::string bytes("\1\0\1\0\xff\xff\0\xff", 8);
    const auto digest = Hash(bytes);
    Nonce nonce{};
    nonce[0] = 5;
    const auto proof = MakeProof(nonce, bytes);
    constexpr auto kind = AssetKind::PersistentImage;
    AssetCache original(root, "127.0.0.1:27015");
    assert(!original.Load(kind, digest, proof, nonce, bytes.size()));
    original.Store(kind, digest, nonce, bytes);

    AssetCache reconnect(root, "127.0.0.1:27015");
    auto cached = reconnect.Load(kind, digest, proof, nonce, bytes.size());
    assert(cached && cached->pixels.size() == 4 && cached->pixels[1] == 255);
    AssetCache otherServer(root, "127.0.0.1:27016");
    assert(!otherServer.Load(kind, digest, proof, nonce, bytes.size()));
    nonce[0] = 6;
    assert(!reconnect.Load(kind, digest, proof, nonce, bytes.size()));
    assert(!reconnect.Load(kind, digest, MakeProof(nonce, bytes), nonce, 9));
    assert(reconnect.Load(kind, digest, MakeProof(nonce, bytes), nonce, bytes.size()));
    std::filesystem::remove_all(root);

    const auto evictionRoot = temporary / ("cache-eviction-test-" + std::to_string(run));
    fs::create_directories(evictionRoot / "images");
    ImageEviction(evictionRoot / "images");
    fs::create_directories(evictionRoot / "endpoints");
    EndpointEviction(evictionRoot / "endpoints");
    fs::remove_all(evictionRoot);
}
