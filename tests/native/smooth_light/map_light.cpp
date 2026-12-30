#include "gl_model.h"
#include "glquake.h"
#include "bspfile.h"

#include "map_light.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

namespace light_test {
namespace {

constexpr int LuxelSpacing = 16; // Units between two luxels.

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

    template <class T> int Count(int lump) const {
        return header.lumps[lump].filelen / static_cast<int>(sizeof(T));
    }

    std::vector<std::uint8_t> Bytes(int lump) const {
        const std::size_t size = static_cast<std::size_t>(header.lumps[lump].filelen);
        CheckRange(lump, 0, size);
        const char* start = bytes.data() + header.lumps[lump].fileofs;
        return {start, start + size};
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

// As in Mod_LoadFaces.
int FlagsOf(const std::string& textureName, int textureFlags) {
    const auto startsWith = [&](const char* start) { return textureName.rfind(start, 0) == 0; };
    if (startsWith("sky")) {
        return SURF_DRAWSKY | SURF_DRAWTILED;
    }
    if (startsWith("scroll")) {
        return SURF_DRAWTILED;
    }
    if (startsWith("!") || startsWith("laser") || startsWith("water")) {
        return SURF_DRAWTURB;
    }
    return textureFlags & TEX_SPECIAL ? SURF_DRAWTILED : 0;
}

StoredSurface ReadSurface(const MapFile& map, int number) {
    const dface_t face = map.Read<dface_t>(LUMP_FACES, number);
    const texinfo_t projection = map.Read<texinfo_t>(LUMP_TEXINFO, face.texinfo);
    StoredSurface surface;
    surface.plane = face.planenum;
    surface.back = face.side != 0;
    surface.flags = FlagsOf(TextureName(map, projection.miptex), projection.flags);
    surface.textureFlags = projection.flags;
    std::memcpy(surface.projection, projection.vecs, sizeof(surface.projection));
    for (int side = 0; side < face.numedges; ++side) {
        const int edge = map.Read<int>(LUMP_SURFEDGES, face.firstedge + side);
        surface.corners.push_back(map.Read<dedge_t>(LUMP_EDGES, std::abs(edge)).v[edge < 0 ? 1 : 0]);
    }
    std::copy(std::begin(face.styles), std::end(face.styles), surface.styles.begin());
    surface.firstLight = face.lightofs;
    return surface;
}

} // namespace

StoredMap ReadMap(const std::filesystem::path& path) {
    const MapFile file(path);
    StoredMap map;
    for (int number = 0; number < file.Count<dplane_t>(LUMP_PLANES); ++number) {
        const dplane_t plane = file.Read<dplane_t>(LUMP_PLANES, number);
        map.planes.push_back({{plane.normal[0], plane.normal[1], plane.normal[2]}, plane.dist});
    }
    for (int number = 0; number < file.Count<dvertex_t>(LUMP_VERTEXES); ++number) {
        const dvertex_t corner = file.Read<dvertex_t>(LUMP_VERTEXES, number);
        map.corners.push_back({corner.point[0], corner.point[1], corner.point[2]});
    }
    for (int number = 0; number < file.Count<dface_t>(LUMP_FACES); ++number) {
        map.surfaces.push_back(ReadSurface(file, number));
    }
    for (int number = 0; number < file.Count<dmodel_t>(LUMP_MODELS); ++number) {
        const dmodel_t model = file.Read<dmodel_t>(LUMP_MODELS, number);
        map.models.push_back({model.firstface, model.numfaces});
    }
    map.light = file.Bytes(LUMP_LIGHTING);
    return map;
}

LuxelGrid GridOf(const StoredMap& map, const StoredSurface& surface) {
    LuxelGrid grid;
    for (int axis = 0; axis < Axes; ++axis) {
        const float* row = surface.projection[axis];
        float least = std::numeric_limits<float>::max();
        float most = std::numeric_limits<float>::lowest();
        for (const int corner : surface.corners) {
            const Point& point = map.corners.at(static_cast<std::size_t>(corner));
            // As in CalcSurfaceExtents.
            const float place = static_cast<float>(point[0] * static_cast<double>(row[0])
                + point[1] * static_cast<double>(row[1]) + point[2] * static_cast<double>(row[2])
                + static_cast<double>(row[3]));
            least = std::min(least, place);
            most = std::max(most, place);
        }
        grid.first[axis] = static_cast<int>(std::floor(static_cast<double>(least) / LuxelSpacing));
        grid.size[axis] = static_cast<int>(std::ceil(static_cast<double>(most) / LuxelSpacing)) - grid.first[axis] + 1;
    }
    return grid;
}

Place PlaceOf(const StoredSurface& surface, const LuxelGrid& grid, const std::array<double, 3>& point) {
    double places[Axes];
    for (int axis = 0; axis < Axes; ++axis) {
        const float* row = surface.projection[axis];
        const double units = point[0] * row[0] + point[1] * row[1] + point[2] * row[2] + row[3];
        places[axis] = units / LuxelSpacing - grid.first[axis];
    }
    return {places[0], places[1]};
}

} // namespace light_test
