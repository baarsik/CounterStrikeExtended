#include "glquake.h"
#include "bspfile.h"

#include "map_light.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace light_test {
namespace {

// What a surface without light has as offset of its light and as first light style.
constexpr int NoLight = -1;
constexpr int NoStyle = 255;
constexpr int Axes = 2;

class MapFile {
public:
    explicit MapFile(const std::filesystem::path& path) {
        std::ifstream file(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        if (bytes.size() >= sizeof(header)) {
            std::memcpy(&header, bytes.data(), sizeof(header));
        }
        if (header.version != BSPVERSION) {
            throw std::runtime_error("not a Half-Life map: " + path.string());
        }
    }

    template <class T> T Read(int lump, int index) const {
        return At<T>(lump, static_cast<std::size_t>(index) * sizeof(T));
    }

    template <class T> T At(int lump, std::size_t offset) const {
        CheckRange(lump, offset, sizeof(T));
        T value;
        std::memcpy(&value, bytes.data() + header.lumps[lump].fileofs + offset, sizeof(T));
        return value;
    }

    std::vector<Color> Colors(int lump, std::size_t offset, int count) const {
        CheckRange(lump, offset, count * sizeof(Color));
        const char* start = bytes.data() + header.lumps[lump].fileofs + offset;
        std::vector<Color> colors(count);
        std::memcpy(colors.data(), start, count * sizeof(Color));
        return colors;
    }

private:
    void CheckRange(int lump, std::size_t offset, std::size_t size) const {
        const std::size_t start = static_cast<std::size_t>(header.lumps[lump].fileofs) + offset;
        if (offset + size > static_cast<std::size_t>(header.lumps[lump].filelen) || start + size > bytes.size()) {
            throw std::runtime_error("damaged map");
        }
    }

    std::vector<char> bytes;
    dheader_t header = {};
};

std::string TextureName(const MapFile& map, int index) {
    const int offset = map.Read<int>(LUMP_TEXTURES, 1 + index); // The first number is the count.
    if (offset < 0) {
        return {};
    }
    const miptex_t texture = map.At<miptex_t>(LUMP_TEXTURES, offset);
    std::string name(texture.name, strnlen(texture.name, sizeof(texture.name)));
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char letter) { return std::tolower(letter); });
    return name;
}

// Sky and water have no light page. Moving belts and special surfaces repeat a small one.
bool HasOwnLight(const texinfo_t& projection, const std::string& name) {
    for (const char* start : {"sky", "scroll", "!", "laser", "water"}) {
        if (name.rfind(start, 0) == 0) {
            return false;
        }
    }
    return !(projection.flags & TEX_SPECIAL);
}

} // namespace

std::vector<LitSurface> ReadLitSurfaces(const std::filesystem::path& path) {
    const MapFile map(path);
    const dmodel_t world = map.Read<dmodel_t>(LUMP_MODELS, 0);
    std::vector<LitSurface> surfaces;
    for (int number = 0; number < world.numfaces; ++number) {
        const dface_t face = map.Read<dface_t>(LUMP_FACES, world.firstface + number);
        const texinfo_t projection = map.Read<texinfo_t>(LUMP_TEXINFO, face.texinfo);
        if (face.lightofs == NoLight || face.styles[0] == NoStyle
            || !HasOwnLight(projection, TextureName(map, projection.miptex))) {
            continue;
        }
        LitSurface surface;
        std::vector<float> places[Axes]; // Of the corners, in units along the texture.
        for (int side = 0; side < face.numedges; ++side) {
            const int edge = map.Read<int>(LUMP_SURFEDGES, face.firstedge + side);
            const dedge_t ends = map.Read<dedge_t>(LUMP_EDGES, std::abs(edge));
            const dvertex_t corner = map.Read<dvertex_t>(LUMP_VERTEXES, ends.v[edge < 0 ? 1 : 0]);
            for (int axis = 0; axis < Axes; ++axis) {
                const float* row = projection.vecs[axis];
                places[axis].push_back(static_cast<float>(corner.point[0] * static_cast<double>(row[0])
                    + corner.point[1] * static_cast<double>(row[1]) + corner.point[2] * static_cast<double>(row[2])
                    + row[3]));
            }
        }
        int first[Axes]; // Luxel.
        int size[Axes];
        for (int axis = 0; axis < Axes; ++axis) {
            const auto [least, most] = std::minmax_element(places[axis].begin(), places[axis].end());
            first[axis] = static_cast<int>(std::floor(*least / LuxelSpacing));
            size[axis] = static_cast<int>(std::ceil(*most / LuxelSpacing)) - first[axis] + 1;
        }
        for (int corner = 0; corner < face.numedges; ++corner) {
            surface.corners.push_back({places[0][corner] / static_cast<double>(LuxelSpacing) - first[0],
                places[1][corner] / static_cast<double>(LuxelSpacing) - first[1]});
        }
        surface.width = size[0];
        surface.height = size[1];
        surface.light = map.Colors(LUMP_LIGHTING, face.lightofs, surface.width * surface.height);
        surfaces.push_back(std::move(surface));
    }
    return surfaces;
}

} // namespace light_test
