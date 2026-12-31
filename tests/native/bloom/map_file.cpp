#include "map_file.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace bloom_test {
namespace {

using cse::bloom::MapSurface;
using cse::bloom::Place;

using Bytes = std::vector<std::uint8_t>;

constexpr std::int32_t kVersion = 30;
constexpr std::size_t kTextureName = 16;
constexpr std::size_t kChannels = 3;
constexpr int kLuxelSize = 16; // Units of a texture between two places of a lightmap.

// Parts of a map file.
enum Lump { Entities = 0, Planes = 1, Textures = 2, Corners = 3, Sight = 4, Nodes = 5, TextureUses = 6, Faces = 7,
    Light = 8, Leaves = 10, LeafSurfaces = 11, Edges = 12, SurfaceEdges = 13, Models = 14 };

struct Range {
    std::int32_t offset;
    std::int32_t length;
};

struct Texture {
    char name[kTextureName];
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t offsets[4]; // Of each size of the picture. 0 if a texture file has it.
};

struct Plane {
    float normal[3];
    float distance;
    std::int32_t type;
};

struct TextureUse {
    float axes[2][4];
    std::int32_t texture;
    std::int32_t flags;
};

struct Face {
    std::uint16_t plane;
    std::uint16_t side;
    std::int32_t firstEdge;
    std::uint16_t edges;
    std::uint16_t textureUse;
    std::uint8_t styles[4];
    std::int32_t light;
};

struct Node {
    std::int32_t plane;
    std::int16_t children[2];
    std::int16_t box[6];
    std::uint16_t firstFace;
    std::uint16_t faces;
};

struct Leaf {
    std::int32_t contents;
    std::int32_t sight; // Where the list of the leaves begins that are seen from here, or -1.
    std::int16_t box[6];
    std::uint16_t firstSurface;
    std::uint16_t surfaces;
    std::uint8_t sounds[4];
};

struct Model {
    float box[6];
    float origin[3];
    std::int32_t nodes[4];
    std::int32_t leaves;
    std::int32_t firstFace;
    std::int32_t faces;
};

struct TextureFileHead {
    char mark[4];
    std::int32_t count;
    std::int32_t directory;
};

struct TextureFileEntry {
    std::int32_t offset;
    std::int32_t storedSize;
    std::int32_t size;
    std::uint8_t type;
    std::uint8_t compression;
    std::uint8_t unused[2];
    char name[kTextureName];
};

Bytes ReadFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("cannot read " + path.string());
    }
    return Bytes(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

template <typename T>
T Read(const Bytes& bytes, std::size_t offset) {
    if (offset > bytes.size() || bytes.size() - offset < sizeof(T)) {
        throw std::runtime_error("a part of the file is missing");
    }
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(T));
    return value;
}

template <typename T>
std::vector<T> ReadAll(const Bytes& bytes, const Range& range) {
    std::vector<T> values;
    for (std::size_t index = 0; index < static_cast<std::size_t>(range.length) / sizeof(T); ++index) {
        values.push_back(Read<T>(bytes, static_cast<std::size_t>(range.offset) + index * sizeof(T)));
    }
    return values;
}

std::string NameOf(const char (&name)[kTextureName]) {
    return std::string(name, std::find(std::begin(name), std::end(name), '\0'));
}

std::string LowerCase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](char character) {
        return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
    });
    return text;
}

cse::bloom::TextureLook LookAt(const Bytes& bytes, std::size_t offset) {
    const auto texture = Read<Texture>(bytes, offset);
    const std::size_t texels = static_cast<std::size_t>(texture.width) * texture.height;
    // The smallest size has a 64th of the texels. The number of colors comes before the palette.
    const std::size_t palette = offset + texture.offsets[3] + texels / 64 + sizeof(std::uint16_t);
    const std::size_t first = offset + texture.offsets[0];
    if (first + texels > bytes.size() || palette + cse::bloom::kPaletteColors * kChannels > bytes.size()) {
        throw std::runtime_error("a texture is incomplete");
    }
    return cse::bloom::LookOf(bytes.data() + first, texels, bytes.data() + palette, texture.name[0] == '{');
}

// Where the texture files have a texture, by its name in lower case.
class TextureFiles {
public:
    explicit TextureFiles(const std::vector<std::filesystem::path>& folders) {
        constexpr std::uint8_t kWorldTexture = 0x43;
        for (const std::filesystem::path& folder : folders) {
            std::error_code error;
            for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
                if (LowerCase(entry.path().extension().string()) != ".wad") {
                    continue;
                }
                files.push_back(ReadFile(entry.path()));
                const auto head = Read<TextureFileHead>(files.back(), 0);
                if (std::string_view(head.mark, sizeof(head.mark)) != "WAD3") {
                    continue;
                }
                for (std::int32_t index = 0; index < head.count; ++index) {
                    const auto stored = Read<TextureFileEntry>(files.back(), static_cast<std::size_t>(head.directory) +
                        static_cast<std::size_t>(index) * sizeof(TextureFileEntry));
                    if (stored.type == kWorldTexture) {
                        places.insert({LowerCase(NameOf(stored.name)),
                            {files.size() - 1, static_cast<std::size_t>(stored.offset)}});
                    }
                }
            }
        }
    }

    cse::bloom::TextureLook Find(const std::string& name) const {
        const auto found = places.find(LowerCase(name));
        return found == places.end() ? cse::bloom::TextureLook{} :
            LookAt(files[found->second.first], found->second.second);
    }

private:
    std::vector<Bytes> files;
    std::map<std::string, std::pair<std::size_t, std::size_t>> places;
};

class MapReader {
public:
    MapReader(const Bytes& file, MapFile& result) : bytes(file), map(result) {
        if (Read<std::int32_t>(bytes, 0) != kVersion) {
            throw std::runtime_error("the map has another version");
        }
        planes = ReadAll<Plane>(bytes, At(Planes));
        corners = ReadAll<std::array<float, 3>>(bytes, At(Corners));
        uses = ReadAll<TextureUse>(bytes, At(TextureUses));
        edges = ReadAll<std::array<std::uint16_t, 2>>(bytes, At(Edges));
        surfaceEdges = ReadAll<std::int32_t>(bytes, At(SurfaceEdges));
    }

    void ReadEntities() {
        const Range range = At(Entities);
        for (std::int32_t index = 0; index < range.length; ++index) {
            const auto character = Read<char>(bytes, static_cast<std::size_t>(range.offset + index));
            if (character == '\0') {
                break;
            }
            map.entities.push_back(character);
        }
        map.copy.entities = map.entities;
    }

    void ReadTextures(const TextureFiles& files) {
        const auto start = static_cast<std::size_t>(At(Textures).offset);
        const auto count = Read<std::int32_t>(bytes, start);
        for (std::int32_t index = 0; index < count; ++index) {
            const auto offset = Read<std::int32_t>(bytes,
                start + sizeof(std::int32_t) * (static_cast<std::size_t>(index) + 1));
            cse::bloom::MapTexture texture;
            if (offset >= 0) {
                const std::size_t place = start + static_cast<std::size_t>(offset);
                const auto stored = Read<Texture>(bytes, place);
                texture.name = NameOf(stored.name);
                texture.look = stored.offsets[0] != 0 ? LookAt(bytes, place) : files.Find(texture.name);
            }
            map.copy.textures.push_back(texture);
        }
    }

    void ReadSurfaces() {
        for (const Face& face : ReadAll<Face>(bytes, At(Faces))) {
            map.copy.surfaces.push_back(SurfaceOf(face));
        }
        int number = 0;
        for (const Model& model : ReadAll<Model>(bytes, At(Models))) {
            for (std::int32_t face = 0; face < model.faces; ++face) {
                map.copy.surfaces.at(static_cast<std::size_t>(model.firstFace + face)).model = number;
            }
            ++number;
        }
    }

    void ReadSpace() {
        constexpr std::int32_t kSolid = -2;
        const auto leafSurfaces = ReadAll<std::uint16_t>(bytes, At(LeafSurfaces));
        const auto leaves = ReadAll<Leaf>(bytes, At(Leaves));
        for (const Node& node : ReadAll<Node>(bytes, At(Nodes))) {
            const Plane& plane = planes.at(static_cast<std::size_t>(node.plane));
            map.space.nodes.push_back({{plane.normal[0], plane.normal[1], plane.normal[2]}, plane.distance,
                {node.children[0], node.children[1]}});
        }
        for (const Leaf& leaf : leaves) {
            MapSpace::Leaf copy;
            for (std::size_t axis = 0; axis < copy.middle.size(); ++axis) {
                copy.middle[axis] = static_cast<float>(leaf.box[axis] + leaf.box[axis + 3]) / 2.0f;
            }
            copy.isOpen = leaf.contents != kSolid && !map.space.leaves.empty();
            for (std::size_t index = 0; index < leaf.surfaces; ++index) {
                copy.surfaces.push_back(leafSurfaces.at(leaf.firstSurface + index));
            }
            map.space.leaves.push_back(copy);
        }
        const auto withSight = static_cast<std::size_t>(ReadAll<Model>(bytes, At(Models)).at(0).leaves);
        for (const Leaf& leaf : leaves) {
            map.space.seenLeaves.push_back(LeavesFrom(leaf, withSight));
        }
    }

private:
    // One bit for each leaf after the first, where a 0 comes with the number of bytes that are 0.
    std::vector<std::size_t> LeavesFrom(const Leaf& leaf, std::size_t withSight) const {
        constexpr std::size_t kBits = 8;
        std::vector<std::size_t> seen;
        auto place = static_cast<std::size_t>(At(Sight).offset) + static_cast<std::size_t>(std::max(leaf.sight, 0));
        for (std::size_t first = 0; first < withSight;) {
            const auto bits = leaf.sight < 0 ? std::uint8_t{0xFF} : Read<std::uint8_t>(bytes, place++);
            if (bits == 0) {
                first += kBits * Read<std::uint8_t>(bytes, place++);
                continue;
            }
            for (std::size_t bit = 0; bit < kBits && first + bit < withSight; ++bit) {
                if ((bits >> bit & 1) != 0) {
                    seen.push_back(first + bit + 1);
                }
            }
            first += kBits;
        }
        return seen;
    }

    Range At(Lump lump) const {
        return Read<Range>(bytes, sizeof(std::int32_t) + static_cast<std::size_t>(lump) * sizeof(Range));
    }

    MapSurface SurfaceOf(const Face& face) {
        MapSurface surface;
        const TextureUse& use = uses.at(face.textureUse);
        surface.texture = use.texture;
        surface.firstCorner = map.copy.corners.size();
        surface.corners = face.edges;
        for (std::size_t index = 0; index < face.edges; ++index) {
            const std::int32_t edge = surfaceEdges.at(static_cast<std::size_t>(face.firstEdge) + index);
            const std::uint16_t corner = edge >= 0 ? edges.at(static_cast<std::size_t>(edge))[0] :
                edges.at(static_cast<std::size_t>(-edge))[1];
            map.copy.corners.push_back(corners.at(corner));
        }
        const Plane& plane = planes.at(face.plane);
        for (std::size_t axis = 0; axis < surface.normal.size(); ++axis) {
            surface.normal[axis] = face.side != 0 ? -plane.normal[axis] : plane.normal[axis];
        }
        ReadLight(face, use, surface);
        return surface;
    }

    void ReadLight(const Face& face, const TextureUse& use, MapSurface& surface) const {
        constexpr std::int32_t kWithoutLightmap = 1;
        const auto styles = static_cast<std::size_t>(std::count_if(std::begin(face.styles), std::end(face.styles),
            [](std::uint8_t style) {
                constexpr std::uint8_t kNoStyle = 255;
                return style != kNoStyle;
            }));
        if (face.light < 0 || styles == 0 || (use.flags & kWithoutLightmap) != 0) {
            return;
        }
        std::size_t places = 1;
        for (const auto& axis : use.axes) {
            double lowest = 0.0;
            double highest = 0.0;
            for (std::size_t index = 0; index < surface.corners; ++index) {
                const Place& corner = map.copy.corners[surface.firstCorner + index];
                const double value = static_cast<double>(corner[0]) * axis[0] +
                    static_cast<double>(corner[1]) * axis[1] + static_cast<double>(corner[2]) * axis[2] + axis[3];
                lowest = index == 0 ? value : std::min(lowest, value);
                highest = index == 0 ? value : std::max(highest, value);
            }
            places *= static_cast<std::size_t>(std::ceil(highest / kLuxelSize) - std::floor(lowest / kLuxelSize)) + 1;
        }
        const std::size_t first = static_cast<std::size_t>(At(Light).offset) + static_cast<std::size_t>(face.light);
        if (first + places * styles * kChannels > bytes.size()) {
            return;
        }
        surface.light = cse::bloom::LightOf(bytes.data() + first, places, styles);
    }

    const Bytes& bytes;
    MapFile& map;
    std::vector<Plane> planes;
    std::vector<std::array<float, 3>> corners;
    std::vector<TextureUse> uses;
    std::vector<std::array<std::uint16_t, 2>> edges;
    std::vector<std::int32_t> surfaceEdges;
};

} // namespace

std::size_t MapSpace::LeafAt(const Place& place) const {
    std::int32_t index = 0;
    while (index >= 0) {
        const Node& node = nodes.at(static_cast<std::size_t>(index));
        const float side = node.normal[0] * place[0] + node.normal[1] * place[1] + node.normal[2] * place[2] -
            node.distance;
        index = node.children[side > 0.0f ? 0 : 1];
    }
    return static_cast<std::size_t>(-1 - index);
}

void ReadMap(const std::filesystem::path& path, const std::vector<std::filesystem::path>& textureFolders,
    MapFile& map) {
    static std::vector<std::filesystem::path> lastFolders;
    static std::unique_ptr<TextureFiles> files;
    if (!files || lastFolders != textureFolders) {
        files = std::make_unique<TextureFiles>(textureFolders);
        lastFolders = textureFolders;
    }
    const Bytes bytes = ReadFile(path);
    MapReader reader(bytes, map);
    reader.ReadEntities();
    reader.ReadTextures(*files);
    reader.ReadSurfaces();
    reader.ReadSpace();
}

} // namespace bloom_test
