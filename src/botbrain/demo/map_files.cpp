#include "map_files.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>

#include "map/bsp.h"
#include "world.h"

namespace cse::botbrain::demo {

namespace {

// Where a map's files may be, without their extension, in the order tried.
// Demos keep the map name as the server spelled it ("de_infernO"); map files are
// usually lower case, which matters on case-sensitive systems.
std::array<std::string, 2> MapFileBases(const std::string &mapsDirectory, const std::string &mapName) {
    std::string lowerName = mapName;
    std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
        [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return { mapsDirectory + "/" + mapName, mapsDirectory + "/" + lowerName };
}

} // namespace

bool ReadWholeFile(const std::string &path, std::vector<std::uint8_t> &bytes, std::string &error) {
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        error = "cannot open " + path;
        return false;
    }

    bytes.clear();
    std::uint8_t chunk[1 << 16];
    std::size_t count = 0;
    while ((count = std::fread(chunk, 1, sizeof(chunk), file)) > 0) {
        bytes.insert(bytes.end(), chunk, chunk + count);
    }

    const bool failed = std::ferror(file) != 0;
    std::fclose(file);
    if (failed) {
        error = "cannot read " + path;
        return false;
    }

    return true;
}

bool ReadMapFiles(const std::string &mapsDirectory, const std::string &mapName, bool needsNav, MapFiles &files,
    std::string &error) {
    for (const std::string &base : MapFileBases(mapsDirectory, mapName)) {
        files.base = base;
        if (!ReadWholeFile(files.base + ".bsp", files.bsp, error)) {
            continue;
        }

        files.hasNav = ReadWholeFile(files.base + ".nav", files.nav, error);
        if (files.hasNav || !needsNav) {
            error.clear();
            return true;
        }
    }

    return false;
}

std::vector<std::string> MapFilePaths(const std::string &mapsDirectory, const std::string &mapName, bool withThreats) {
    std::vector<std::string> paths;
    for (const std::string &base : MapFileBases(mapsDirectory, mapName)) {
        paths.push_back(base + ".bsp");
        paths.push_back(base + ".nav");
        if (withThreats) {
            paths.push_back(base + ".bbthreat");
            paths.push_back(base + ".bbplaces");
            paths.push_back(base + ".bbopen");
        }
    }

    return paths;
}

bool LoadWorld(const std::string &mapsDirectory, std::uint32_t recordedCrc, World &world, std::string &error,
    bool withThreats) {
    const std::string &mapName = world.MapName();
    MapFiles files;
    constexpr bool NeedsNav = true;
    if (!ReadMapFiles(mapsDirectory, mapName, NeedsNav, files, error)) {
        return false;
    }

    // Maps changed between releases under the same name; features traced
    // through another version's geometry would teach the wrong thing.
    std::uint32_t mapCrc = 0;
    if (!MapCrc(files.bsp.data(), files.bsp.size(), mapCrc, error)) {
        error = mapName + ": " + error;
        return false;
    }

    if (recordedCrc != 0 && recordedCrc != mapCrc) {
        char text[128];
        std::snprintf(text, sizeof(text), ": the demo was recorded on map CRC %08x, the map file has %08x",
            recordedCrc, mapCrc);
        error = mapName + text;
        return false;
    }

    if (!world.LoadMap(files.bsp.data(), files.bsp.size(), files.nav.data(), files.nav.size(), error)) {
        error = mapName + ": " + error;
        return false;
    }

    if (!withThreats) {
        return true;
    }

    std::vector<std::uint8_t> threats;
    std::string threatError;
    if (ReadWholeFile(files.base + ".bbthreat", threats, threatError)
        && !world.LoadThreats(threats.data(), threats.size(), threatError)) {
        error = files.base + ".bbthreat: " + threatError;
        return false;
    }

    return true;
}

} // namespace cse::botbrain::demo
