#pragma once

// The light of the installed stock maps, from the engine's own functions with smooth light off and on.

#include "map_light.h"
#include "reference.h"
#include "smooth_light_page.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace light_test {

constexpr double Levels = 255.0; // Of light.

enum Quality { Low, High, Qualities };
constexpr const char* QualityNames[] = {"Low", "High"};

struct SurfaceLight {
    LuxelGrid grid;
    std::vector<Place> corners;
    std::vector<std::uint32_t> lightmap; // With the setting off.
    std::vector<std::uint32_t> page;     // With the setting on, with 10 bits for each color.
    std::vector<cse::smoothlight::Luxel> around; // What the page is made of, with the luxels just outside.
};

struct MapLight {
    std::string name;
    StoredMap map;
    std::vector<SurfaceLight> surfaces; // Empty ones for surfaces without light.
};

// One color of a surface, as pictures read it.
struct ColorPages {
    Image lightmap;
    Image page;

    double Off(double s, double t) const {
        return Levels * ReadStraight(lightmap, s, t);
    }

    double On(int quality, double s, double t) const {
        return Levels * (quality == High ? ReadHigh(page, s, t) : ReadLow(page, s, t));
    }
};
std::array<ColorPages, cse::smoothlight::ColorChannels> PagesOf(const SurfaceLight& surface);

// The stock maps that are there. Prints which and where.
struct InstalledMaps {
    std::filesystem::path folder;
    std::vector<std::string> names;
};
InstalledMaps FindStockMaps();
constexpr int Skipped = 77; // CTest reports this exit code as a skipped test.

// Uses the only engine, so not on several threads. Fails with an exception.
MapLight LightMap(const InstalledMaps& maps, const std::string& name);

} // namespace light_test
