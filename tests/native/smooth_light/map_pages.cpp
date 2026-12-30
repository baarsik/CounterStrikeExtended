#include "map_pages.h"

#include "engine_view.h"

#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <system_error>

namespace light_test {
namespace {

constexpr const char* StockMaps[] = {"as_oilrig", "cs_747", "cs_assault", "cs_backalley", "cs_estate", "cs_havana",
    "cs_italy", "cs_militia", "cs_office", "cs_siege", "de_airstrip", "de_aztec", "de_cbble", "de_chateau", "de_dust",
    "de_dust2", "de_inferno", "de_nuke", "de_piranesi", "de_prodigy", "de_storm", "de_survivor", "de_torn",
    "de_train", "de_vertigo"};

std::filesystem::path MapFolder() {
    if (const char* folder = std::getenv("CSE_LIGHT_MAPS")) {
        return folder;
    }
#if defined(_WIN32)
    return "C:/Program Files (x86)/Steam/steamapps/common/Half-Life/cstrike/maps";
#else
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home ? home : "")
        / "Library/Application Support/Steam/steamapps/common/Half-Life/cstrike/maps";
#endif
}

} // namespace

std::array<ColorPages, cse::smoothlight::ColorChannels> PagesOf(const SurfaceLight& surface) {
    using cse::smoothlight::PageFormat;
    using cse::smoothlight::TexelsPerLuxel;
    const int width = surface.grid.size[0];
    const int height = surface.grid.size[1];
    std::array<ColorPages, cse::smoothlight::ColorChannels> pages;
    for (int channel = 0; channel < cse::smoothlight::ColorChannels; ++channel) {
        pages[channel].lightmap = ReadPage(surface.lightmap.data(), width, width, height, PageFormat::RGBA8, channel);
        const int pageWidth = width * TexelsPerLuxel;
        pages[channel].page = ReadPage(surface.page.data(), pageWidth, pageWidth, height * TexelsPerLuxel,
            PageFormat::RGB10A2, channel);
    }
    return pages;
}

InstalledMaps FindStockMaps() {
    InstalledMaps maps = {MapFolder(), {}};
    for (const char* name : StockMaps) {
        std::error_code error;
        if (std::filesystem::is_regular_file(maps.folder / (std::string(name) + ".bsp"), error)) {
            maps.names.push_back(name);
        }
    }
    if (maps.names.empty()) {
        std::printf("Skipped: no stock maps in %s. Set CSE_LIGHT_MAPS to the folder that has them.\n",
            maps.folder.string().c_str());
    } else {
        std::printf("%zu of %zu stock maps in %s\n", maps.names.size(), std::size(StockMaps),
            maps.folder.string().c_str());
    }
    return maps;
}

MapLight LightMap(const InstalledMaps& maps, const std::string& name) {
    MapLight light;
    light.name = name;
    light.map = ReadMap(maps.folder / (name + ".bsp"));
    light.surfaces.resize(light.map.surfaces.size());
    const auto forEachLit = [&](auto action) {
        for (std::size_t number = 0; number < light.surfaces.size(); ++number) {
            const StoredSurface& stored = light.map.surfaces[number];
            // Sky and water are drawn in other ways, and moving belts repeat a small page.
            if (stored.firstLight >= 0 && stored.styles[0] != NoStyle && stored.flags == 0) {
                action(static_cast<int>(number), stored, light.surfaces[number]);
            }
        }
    };
    view_test::Settings settings;
    settings.smoothLight = 0.0f;
    view_test::Start(true, true, settings, light.map);
    forEachLit([&](int number, const StoredSurface& stored, SurfaceLight& surface) {
        surface.grid = GridOf(light.map, stored);
        for (const int corner : stored.corners) {
            const Point& point = light.map.corners[corner];
            surface.corners.push_back(PlaceOf(stored, surface.grid, {point[0], point[1], point[2]}));
        }
        surface.lightmap = view_test::LightOf(number);
    });
    settings.smoothLight = 1.0f;
    view_test::Start(true, true, settings, light.map);
    forEachLit([&](int number, const StoredSurface&, SurfaceLight& surface) {
        surface.page = view_test::LightOf(number);
        surface.around = view_test::LightAround(number);
    });
    return light;
}

} // namespace light_test
