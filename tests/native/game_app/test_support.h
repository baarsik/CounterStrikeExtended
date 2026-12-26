#pragma once

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

inline void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

inline void WriteFile(const std::filesystem::path& path, const std::string& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    Require(output.good(), "write fixture file");
}

inline std::string ReadFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// A folder with the files an import requires.
inline void WriteGameFolder(const std::filesystem::path& root) {
    for (const char* name : {"valve/liblist.gam", "valve/gfx.wad", "valve/halflife.wad", "cstrike/liblist.gam",
             "cstrike/cstrike.wad", "cstrike/maps/de_dust2.bsp"}) {
        WriteFile(root / name, std::string("contents of ") + name);
    }
}

// Paths with spaces and non-ASCII characters are ordinary.
inline std::filesystem::path PrepareRoot(const char* argument) {
    const auto root = std::filesystem::path(argument) / std::filesystem::u8path("Gra ż 1");
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    return root;
}
