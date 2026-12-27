// Sprays: the small WAD file a player uploads, which the server checks and every other player downloads and draws.
// Reads it with the real code of com_custom.cpp and decals.cpp, on the engine services of tests/native/custom_decal.
#include "spray_services.inc"

namespace {
constexpr int PlayerNumber = 5;

// The first byte chooses how the file is used. The other bytes are the file.
constexpr unsigned WipeData = 1 << 0;
constexpr unsigned IgnoreInit = 1 << 1;
constexpr unsigned FromDisk = 1 << 2;
constexpr unsigned LongerThanAnnounced = 1 << 3;
constexpr unsigned ShorterThanAnnounced = 1 << 4;
constexpr unsigned FailureShift = 5;

void Draw(customization_t* spray) {
    auto* wad = static_cast<cachewad_t*>(spray->pInfo);
    if (wad == nullptr) {
        return;
    }
    const int announced = spray->resource.nDownloadSize;
    // The cache drops the picture when it needs the room, and the next drawing builds it again.
    for (int build = 0; build < 2; ++build) {
        const auto* texture = static_cast<const texture_t*>(Draw_CustomCacheGet(wad, spray->pBuffer, announced, 0));
        if (texture == nullptr) {
            continue;
        }
        unsigned sum = 0;
        unsigned pixels = texture->width * texture->height;
        for (const unsigned offset : texture->offsets) {
            const byte* level = reinterpret_cast<const byte*>(texture) + offset;
            for (unsigned pixel = 0; pixel < pixels; ++pixel) {
                sum += level[pixel];
            }
            pixels /= 4;
        }
        static volatile unsigned used = 0;
        used = sum;
        Check(Draw_CustomCacheGet(wad, spray->pBuffer, announced, 0) == texture, "a cached spray is reused");
        Cache_Free(&wad->cache[0].cache);
    }
    Check(Draw_CustomCacheGet(wad, spray->pBuffer, announced, 1) == nullptr, "a spray has one picture");
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const unsigned options = data[0];
    const std::vector<byte> file(data + 1, data + size);
    g_engdstAddrs.COM_LoadFile = FileHook;
    cls.state = ca_active;
    ResetPipeline(file);
    gfCustomBuild = FALSE;
    // The last three bits let one of the first allocations fail. Reading from disk ends the engine in that case.
    failAllocation = (options & FromDisk) ? 0 : options >> FailureShift;

    // A server announces the size of a spray apart from the file itself.
    resource_t resource = MakeResource(file.size());
    if (options & LongerThanAnnounced) {
        --resource.nDownloadSize;
    } else if (options & ShorterThanAnnounced) {
        ++resource.nDownloadSize;
    }
    int flags = 0;
    if (options & WipeData) {
        flags |= FCUST_WIPEDATA;
    }
    if (options & IgnoreInit) {
        flags |= FCUST_IGNOREINIT;
    }
    if (!(options & FromDisk)) {
        flags |= FCUST_FROMHPAK;
    }
    customization_t head{};
    customization_t* created = nullptr;
    int lumps = 0;
    if (COM_CreateCustomization(&head, &resource, PlayerNumber, flags, &created, &lumps)) {
        Check(created != nullptr && head.pNext == created, "an accepted spray is in the list");
        failAllocation = 0;
        Draw(created);
        COM_ClearCustomizationList(&head, TRUE);
    } else {
        Check(created == nullptr, "a refused spray is not handed out");
    }
    Check(head.pNext == nullptr && live.empty() && cacheUsers.empty() && !sourceOpen, "a spray leaves nothing behind");
    return 0;
}
