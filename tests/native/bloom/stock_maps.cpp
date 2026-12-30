#include "stock_maps.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

namespace bloom_test {
namespace {

// The textures at the end are walls, floors, crates and posters that a bright light makes as white as a lamp.
const std::vector<StockMap>& StockMaps() {
    static const std::vector<StockMap> maps = {
        {"as_oilrig", 180, 220}, {"cs_747", 120, 150}, {"cs_assault", 28, 40}, {"cs_backalley", 180, 225},
        {"cs_estate", 35, 50, {"planewhite", "museumwall2"}}, {"cs_havana", 235, 280}, {"cs_italy", 180, 220},
        {"cs_militia", 25, 40}, {"cs_office", 110, 135}, {"cs_siege", 320, 380}, {"de_airstrip", 70, 90},
        {"de_aztec", 15, 25}, {"de_cbble", 55, 70}, {"de_chateau", 190, 230, {"i_trim3"}},
        {"de_dust", 30, 40, {"SandTrim", "cxgroundf"}}, {"de_dust2", 40, 50, {"SandTrim", "sphinx_snowrock"}},
        {"de_inferno", 290, 345}, {"de_nuke", 285, 340}, {"de_piranesi", 280, 335}, {"de_prodigy", 125, 150},
        {"de_storm", 25, 35}, {"de_survivor", 1, 5, {"3dmglet02"}}, {"de_torn", 55, 70}, {"de_train", 190, 225},
        {"de_vertigo", 45, 55},
    };
    return maps;
}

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

std::size_t ForEachStockMap(const std::function<void(const StockMap& stock, const MapFile& file)>& use) {
    const std::filesystem::path folder = MapFolder();
    // The textures of the game that the maps belong to and those of the game below it.
    const std::vector<std::filesystem::path> textures = {folder / "..", folder / ".." / ".." / "valve"};
    std::size_t found = 0;
    for (const StockMap& stock : StockMaps()) {
        const std::filesystem::path path = folder / (std::string(stock.name) + ".bsp");
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error)) {
            continue;
        }
        ++found;
        MapFile file;
        ReadMap(path, textures, file);
        use(stock, file);
    }
    if (found == 0) {
        std::printf("Skipped: no stock maps in %s. Set CSE_LIGHT_MAPS to the folder that has them.\n",
            folder.string().c_str());
    }
    return found;
}

} // namespace bloom_test
