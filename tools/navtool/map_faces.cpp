#include "map_faces.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iterator>

namespace cse::botbrain::navtool {

namespace {

constexpr std::int32_t BspVersion = 30;
constexpr int LumpCount = 15;
constexpr std::size_t LumpEntryBytes = 2 * sizeof(std::int32_t);
constexpr std::size_t HeaderBytes = sizeof(std::int32_t) + LumpCount * LumpEntryBytes;

enum Lump : int {
    LumpTextures = 2,
    LumpVertices = 3,
    LumpTextureInfo = 6,
    LumpFaces = 7,
    LumpEdges = 12,
    LumpSurfaceEdges = 13,
    LumpModels = 14,
};

constexpr const char *LumpNames[LumpCount] = {
    "entities", "planes", "textures", "vertices", "visibility", "nodes", "texture info", "faces", "lighting",
    "clip nodes", "leaves", "marked surfaces", "edges", "surface edges", "models",
};

// Record sizes of the file's dvertex_t, texinfo_t, dface_t, dedge_t and
// dmodel_t, and where the members read here lie in them.
constexpr std::size_t VertexBytes = 12;
constexpr std::size_t TextureInfoBytes = 40;
constexpr std::size_t TextureInfoTexture = 32;
constexpr std::size_t FaceBytes = 20;
constexpr std::size_t FaceFirstEdge = 4;
constexpr std::size_t FaceEdgeCount = 8;
constexpr std::size_t FaceTextureInfo = 10;
constexpr std::size_t EdgeBytes = 4;
constexpr std::size_t SurfaceEdgeBytes = 4;
constexpr std::size_t ModelBytes = 64;
constexpr std::size_t ModelFirstFace = 56;
constexpr std::size_t ModelFaceCount = 60;
// A texture record begins with its name.
constexpr std::size_t TextureNameBytes = 16;
// The offset of a texture the compiler did not find.
constexpr std::int32_t MissingTexture = -1;

// A face has at least 3 corners; the most seen in a map is 19.
constexpr std::size_t MinCorners = 3;
constexpr std::size_t MaxCorners = 64;
constexpr std::size_t MaxVertices = 65535;
// Of the file, and of all groups together: entities may share a model.
constexpr std::size_t MaxFaces = 65535;
constexpr std::size_t MaxGroups = 4096;
constexpr float MaxCoordinate = 32768.0f;

struct LumpView {
    const std::uint8_t *data = nullptr;
    std::size_t size = 0;
};

std::uint16_t ReadU16(const std::uint8_t *bytes) {
    return static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
}

std::int32_t ReadS32(const std::uint8_t *bytes) {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8)
        | (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24));
}

float ReadF32(const std::uint8_t *bytes) {
    const std::int32_t bits = ReadS32(bytes);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool Fail(std::string &error, Lump lump, const char *what) {
    error = std::string("map lump ") + std::to_string(static_cast<int>(lump)) + " (" + LumpNames[lump] + ") " + what;
    return false;
}

std::string LowerCase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
        [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

bool BeginsWith(const std::string &text, const char *start) {
    return text.compare(0, std::strlen(start), start) == 0;
}

// Whether faces with this texture, in lower case, are never drawn.
bool Undrawn(const std::string &texture) {
    static constexpr const char *Names[] = { "sky", "clip", "null", "origin", "hint", "skip" };
    return BeginsWith(texture, "aaatrigger")
        || std::any_of(std::begin(Names), std::end(Names), [&](const char *name) { return texture == name; });
}

// Whether a brush entity's undrawn faces are read as well, to show where
// it is.
bool ShowsUndrawn(const std::string &className) {
    return BeginsWith(className, "trigger_") || className == "func_ladder";
}

class FaceReader {
public:
    bool Load(const std::uint8_t *data, std::size_t size, std::string &error);
    // Appends the faces of group's model to it.
    bool Add(MapGroup &group, std::string &error);

    std::vector<Vec3> vertices;

private:
    std::size_t Count(Lump lump, std::size_t recordBytes) const {
        return m_lumps[lump].size / recordBytes;
    }

    bool LoadTextures(std::string &error);
    bool LoadVertices(std::string &error);
    bool ReadFace(std::size_t face, bool all, std::vector<std::uint32_t> &triangles, std::string &error) const;

    LumpView m_lumps[LumpCount];
    std::vector<std::string> m_textures;
    std::size_t m_facesRead = 0;
};

bool FaceReader::Load(const std::uint8_t *data, std::size_t size, std::string &error) {
    if (data == nullptr || size < HeaderBytes || ReadS32(data) != BspVersion) {
        error = "not a version 30 BSP map";
        return false;
    }

    constexpr struct {
        Lump lump;
        std::size_t recordBytes;
    } Lumps[] = {
        { LumpTextures, 1 },
        { LumpVertices, VertexBytes },
        { LumpTextureInfo, TextureInfoBytes },
        { LumpFaces, FaceBytes },
        { LumpEdges, EdgeBytes },
        { LumpSurfaceEdges, SurfaceEdgeBytes },
        { LumpModels, ModelBytes },
    };
    for (const auto &[lump, recordBytes] : Lumps) {
        const std::uint8_t *entry = data + sizeof(std::int32_t) + lump * LumpEntryBytes;
        const std::int32_t offset = ReadS32(entry);
        const std::int32_t length = ReadS32(entry + sizeof(std::int32_t));
        if (offset < 0 || length < 0 || static_cast<std::size_t>(offset) > size
            || static_cast<std::size_t>(length) > size - static_cast<std::size_t>(offset)) {
            return Fail(error, lump, "lies outside the file");
        }

        if (static_cast<std::size_t>(length) % recordBytes != 0) {
            return Fail(error, lump, "is not a whole number of records");
        }

        m_lumps[lump] = { data + offset, static_cast<std::size_t>(length) };
    }

    if (Count(LumpFaces, FaceBytes) > MaxFaces) {
        return Fail(error, LumpFaces, "has too many faces");
    }

    return LoadTextures(error) && LoadVertices(error);
}

bool FaceReader::LoadTextures(std::string &error) {
    const LumpView &lump = m_lumps[LumpTextures];
    if (lump.size == 0) {
        return true;
    }

    if (lump.size < sizeof(std::int32_t)) {
        return Fail(error, LumpTextures, "is too small");
    }

    const std::int32_t count = ReadS32(lump.data);
    if (count < 0 || static_cast<std::size_t>(count) > lump.size / sizeof(std::int32_t) - 1) {
        return Fail(error, LumpTextures, "has an invalid number of textures");
    }

    for (std::size_t index = 0; index < static_cast<std::size_t>(count); index++) {
        const std::int32_t offset = ReadS32(lump.data + (index + 1) * sizeof(std::int32_t));
        if (offset == MissingTexture) {
            m_textures.emplace_back();
            continue;
        }

        if (offset < 0 || static_cast<std::size_t>(offset) > lump.size
            || lump.size - static_cast<std::size_t>(offset) < TextureNameBytes) {
            return Fail(error, LumpTextures, "has a texture outside it");
        }

        const std::uint8_t *name = lump.data + offset;
        m_textures.push_back(LowerCase(std::string(name, std::find(name, name + TextureNameBytes, 0))));
    }

    return true;
}

bool FaceReader::LoadVertices(std::string &error) {
    const std::size_t count = Count(LumpVertices, VertexBytes);
    if (count > MaxVertices) {
        return Fail(error, LumpVertices, "has too many vertices");
    }

    constexpr int Axes = 3;
    for (std::size_t index = 0; index < count; index++) {
        float place[Axes] = {};
        for (int axis = 0; axis < Axes; axis++) {
            place[axis] = ReadF32(m_lumps[LumpVertices].data + index * VertexBytes + axis * sizeof(float));
            if (!(std::fabs(place[axis]) <= MaxCoordinate)) {
                return Fail(error, LumpVertices, "has a vertex outside the world");
            }
        }

        vertices.emplace_back(place[0], place[1], place[2]);
    }

    return true;
}

// Appends a face as triangles, unless its texture is one that is not drawn
// and all is not set.
bool FaceReader::ReadFace(std::size_t face, bool all, std::vector<std::uint32_t> &triangles,
    std::string &error) const {
    const std::uint8_t *record = m_lumps[LumpFaces].data + face * FaceBytes;
    const std::size_t textureInfo = ReadU16(record + FaceTextureInfo);
    if (textureInfo >= Count(LumpTextureInfo, TextureInfoBytes)) {
        return Fail(error, LumpFaces, "has a face with an invalid texture info");
    }

    const std::int32_t texture =
        ReadS32(m_lumps[LumpTextureInfo].data + textureInfo * TextureInfoBytes + TextureInfoTexture);
    if (texture < 0 || static_cast<std::size_t>(texture) >= m_textures.size()) {
        return Fail(error, LumpTextureInfo, "has an invalid texture");
    }

    const std::int32_t firstEdge = ReadS32(record + FaceFirstEdge);
    const std::size_t corners = ReadU16(record + FaceEdgeCount);
    const std::size_t surfaceEdges = Count(LumpSurfaceEdges, SurfaceEdgeBytes);
    if (corners < MinCorners || corners > MaxCorners) {
        return Fail(error, LumpFaces, "has a face with an invalid number of corners");
    }

    if (firstEdge < 0 || static_cast<std::size_t>(firstEdge) > surfaceEdges
        || corners > surfaceEdges - static_cast<std::size_t>(firstEdge)) {
        return Fail(error, LumpFaces, "has a face with invalid edges");
    }

    std::uint32_t polygon[MaxCorners] = {};
    for (std::size_t corner = 0; corner < corners; corner++) {
        const std::size_t place = static_cast<std::size_t>(firstEdge) + corner;
        const std::int64_t signedEdge = ReadS32(m_lumps[LumpSurfaceEdges].data + place * SurfaceEdgeBytes);
        const std::size_t edge = static_cast<std::size_t>(signedEdge < 0 ? -signedEdge : signedEdge);
        if (edge >= Count(LumpEdges, EdgeBytes)) {
            return Fail(error, LumpSurfaceEdges, "has an invalid edge");
        }

        const std::uint8_t *ends = m_lumps[LumpEdges].data + edge * EdgeBytes;
        const std::uint16_t vertex = ReadU16(signedEdge < 0 ? ends + sizeof(std::uint16_t) : ends);
        if (vertex >= vertices.size()) {
            return Fail(error, LumpEdges, "has an invalid vertex");
        }

        polygon[corner] = vertex;
    }

    if (!all && Undrawn(m_textures[static_cast<std::size_t>(texture)])) {
        return true;
    }

    for (std::size_t corner = 2; corner < corners; corner++) {
        triangles.insert(triangles.end(), { polygon[0], polygon[corner - 1], polygon[corner] });
    }

    return true;
}

bool FaceReader::Add(MapGroup &group, std::string &error) {
    if (group.model < 0 || static_cast<std::size_t>(group.model) >= Count(LumpModels, ModelBytes)) {
        return Fail(error, LumpModels, "has no model an entity names");
    }

    const std::uint8_t *record = m_lumps[LumpModels].data + static_cast<std::size_t>(group.model) * ModelBytes;
    const std::int32_t first = ReadS32(record + ModelFirstFace);
    const std::int32_t count = ReadS32(record + ModelFaceCount);
    const std::size_t faces = Count(LumpFaces, FaceBytes);
    if (first < 0 || count < 0 || static_cast<std::size_t>(first) > faces
        || static_cast<std::size_t>(count) > faces - static_cast<std::size_t>(first)) {
        return Fail(error, LumpModels, "has a model with invalid faces");
    }

    m_facesRead += static_cast<std::size_t>(count);
    if (m_facesRead > MaxFaces) {
        return Fail(error, LumpModels, "has too many faces in the models of all entities");
    }

    const bool all = ShowsUndrawn(group.className);
    for (std::size_t face = 0; face < static_cast<std::size_t>(count); face++) {
        if (!ReadFace(static_cast<std::size_t>(first) + face, all, group.triangles, error)) {
            return false;
        }
    }

    return true;
}

} // namespace

bool ReadMapFaces(const std::uint8_t *data, std::size_t size, const Bsp &map, std::vector<Vec3> &vertices,
    std::vector<MapGroup> &groups, std::string &error) {
    vertices.clear();
    groups.clear();
    FaceReader reader;
    if (!reader.Load(data, size, error)) {
        return false;
    }

    std::vector<MapGroup> read(1);
    read[0].className = "worldspawn";
    for (const BspEntity &entity : map.Entities()) {
        const int model = entity.BrushModel();
        if (model <= 0) {
            continue;
        }

        if (read.size() == MaxGroups) {
            error = "the map has too many brush entities";
            return false;
        }

        read.push_back({ model, entity.ClassName(), entity.Origin(), {} });
    }

    for (MapGroup &group : read) {
        if (!reader.Add(group, error)) {
            return false;
        }
    }

    vertices = std::move(reader.vertices);
    groups = std::move(read);
    return true;
}

} // namespace cse::botbrain::navtool
