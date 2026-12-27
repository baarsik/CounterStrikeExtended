// Uses any bytes as custom.hpk: looks up, extracts, checks, adds and removes lumps the way the client and server do.
// The files in memory and the checks for leaked memory and open files come from the archive tests.
#define main RunArchiveTests
#include "archive_tests.cpp"
#undef main

namespace {
constexpr int CheckedEntries = 8;
constexpr int AddedBytes = 1024;
constexpr byte AddedValue = 0x6b;
constexpr float SmallArchiveMegabytes = 0.001f;

struct Lump {
    resource_t resource;
    std::vector<byte> bytes;
};

void CheckNothingLeft() {
    CHECK(!files.count("fixture.hp2"));
    CHECK(handles.empty() && allocations.empty());
}

bool ReadLump(resource_t resource, std::vector<byte>& bytes) {
    byte* buffer = nullptr;
    int size = 0;
    if (!HPAK_GetDataPointer("fixture", &resource, &buffer, &size)) {
        CHECK(buffer == nullptr && size == 0);
        return false;
    }
    CHECK((buffer != nullptr) == (size > 0));
    bytes.clear();
    if (buffer != nullptr) {
        bytes.assign(buffer, buffer + size);
    }
    Mem_Free(buffer);
    return true;
}

std::vector<Lump> ReadLumps() {
    std::vector<Lump> lumps;
    for (int index = 1; index <= CheckedEntries; ++index) {
        Lump lump{};
        if (!HPAK_ResourceForIndex("fixture", index, &lump.resource)) {
            break;
        }
        resource_t sameHash{};
        CHECK(HPAK_ResourceForHash("fixture", lump.resource.rgucMD5_hash, &sameHash));
        CHECK(ReadLump(lump.resource, lump.bytes));
        lumps.push_back(lump);
    }
    return lumps;
}

bool SameHash(const resource_t& first, const resource_t& second) {
    return std::memcmp(first.rgucMD5_hash, second.rgucMD5_hash, MD5_DIGEST_BYTES) == 0;
}

void CheckKept(const std::vector<Lump>& lumps, const resource_t* removed) {
    for (const Lump& lump : lumps) {
        if (removed != nullptr && SameHash(lump.resource, *removed)) {
            continue;
        }
        std::vector<byte> bytes;
        CHECK(ReadLump(lump.resource, bytes));
        CHECK(bytes == lump.bytes);
    }
}

void RunCommands(const std::vector<byte>& archive) {
    command = {"hpklist", "fixture"};
    HPAK_List_f();
    command = {"hpkval", "fixture"};
    HPAK_Validate_f();
    command = {"hpkextract", "fixture", "all"};
    HPAK_Extract_f();
    command = {"hpkextract", "fixture", "1"};
    HPAK_Extract_f();
    CHECK(files["fixture.hpk"] == archive);
    command = {"hpkremove", "fixture", "2"};
    HPAK_Remove_f();
    files["custom.hpk"] = archive;
    for (const int item : {0, CheckedEntries}) {
        CHECK(std::strlen(HPAK_GetItem(item)) <= std::strlen("!MD5") + MD5_DIGEST_BYTES * 2);
    }
    CheckNothingLeft();
}

resource_t AddedResource(std::vector<byte>& payload) {
    resource_t added{};
    std::strcpy(added.szFileName, "tempdecal.wad");
    added.type = t_decal;
    added.nDownloadSize = AddedBytes;
    added.ucFlags = RES_CUSTOM;
    MD5Context_t digest{};
    MD5Init(&digest);
    MD5Update(&digest, payload.data(), AddedBytes);
    MD5Final(added.rgucMD5_hash, &digest);
    return added;
}

// A spray that arrives from another player.
void AddReceivedLump(resource_t& added, std::vector<byte>& payload) {
    HPAK_AddLump(TRUE, "fixture", &added, payload.data(), nullptr);
    std::vector<byte> waiting;
    CHECK(ReadLump(added, waiting) && waiting == payload);
    HPAK_FlushHostQueue();
}

// The player's own spray, which the client reads from its file.
void AddOwnLump(resource_t& added, const std::vector<byte>& payload) {
    files["tempdecal.wad"] = payload;
    FileHandle_t source = FS_Open("tempdecal.wad", "rb");
    HPAK_AddLump(FALSE, "fixture", &added, nullptr, source);
    FS_Close(source);
}

void AddLumps(const std::vector<byte>& archive, const std::vector<Lump>& lumps) {
    std::vector<byte> payload(AddedBytes, AddedValue);
    resource_t added = AddedResource(payload);
    std::vector<byte> stored;
    for (const bool received : {false, true}) {
        files["fixture.hpk"] = archive;
        const bool known = HPAK_ResourceForHash("fixture", added.rgucMD5_hash, nullptr);
        if (received) {
            AddReceivedLump(added, payload);
        } else {
            AddOwnLump(added, payload);
        }
        CheckNothingLeft();
        CheckKept(lumps, nullptr);
        if (!lumps.empty() && !known) {
            CHECK(ReadLump(added, stored) && stored == payload);
            HPAK_RemoveLump("fixture", &added);
            CheckKept(lumps, nullptr);
        }
        CheckNothingLeft();
    }
}

void RemoveLumps(const std::vector<byte>& archive, const std::vector<Lump>& lumps) {
    for (const Lump& lump : lumps) {
        files["fixture.hpk"] = archive;
        resource_t resource = lump.resource;
        HPAK_RemoveLump("fixture", &resource);
        CheckNothingLeft();
        // An archive that names the lump twice is refused and stays as it was.
        if (files.count("fixture.hpk") && files["fixture.hpk"] != archive) {
            CHECK(!HPAK_ResourceForHash("fixture", resource.rgucMD5_hash, nullptr));
            CheckKept(lumps, &resource);
        }
    }
}

void CheckArchive(const std::vector<byte>& archive) {
    files["fixture.hpk"] = archive;
    HPAK_CheckIntegrity("fixture");
    CHECK(!files.count("fixture.hpk") || files["fixture.hpk"] == archive);
    files["fixture.hpk"] = archive;
    hpk_maxsize.value = SmallArchiveMegabytes;
    HPAK_CheckSize("fixture");
    hpk_maxsize.value = 0.0f;
    // The next spray starts a new archive when the old one was deleted.
    std::vector<byte> payload(AddedBytes, AddedValue);
    resource_t added = AddedResource(payload);
    files.erase("fixture.hpk");
    AddOwnLump(added, payload);
    std::vector<byte> stored;
    CHECK(ReadLump(added, stored) && stored == payload);
    CheckNothingLeft();
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::vector<byte> archive(data, data + size);
    HPAK_Init();
    Reset(archive);
    const std::vector<Lump> lumps = ReadLumps();
    RunCommands(archive);
    AddLumps(archive, lumps);
    RemoveLumps(archive, lumps);
    CheckArchive(archive);
    return 0;
}
