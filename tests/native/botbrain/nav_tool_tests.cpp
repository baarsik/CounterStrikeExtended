// Checks of the navigation tool: the faces it reads from a map, the JSON
// document and the page it writes, and the server logs and audit reports it
// reads.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <map>
#include <queue>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "demo/map_files.h"
#include "map/bsp.h"
#include "map/navgraph.h"
#include "map_fixture.h"
#include "navtool/export.h"
#include "navtool/map_faces.h"
#include "navtool/nav_log.h"
#include "navtool/navtool.h"
#include "navtool/summary.h"

namespace {

using namespace cse::botbrain;
using namespace cse::botbrain::navtool;
using namespace botbrain_fixture;

int g_failures = 0;
std::string g_scratch;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "nav_tool_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

bool Contains(const std::string &text, const std::string &part) {
    return text.find(part) != std::string::npos;
}

bool SamePlace(const Vec3 &left, const Vec3 &right) {
    return left.x == right.x && left.y == right.y && left.z == right.z;
}

std::string ScratchFile(const std::string &name, const std::string &text) {
    const std::string path = g_scratch + "/" + name;
    std::FILE *file = std::fopen(path.c_str(), "wb");
    CHECK(file != nullptr);
    if (file != nullptr) {
        CHECK(std::fwrite(text.data(), 1, text.size(), file) == text.size());
        std::fclose(file);
    }

    return path;
}

bool Exists(const std::string &path) {
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file != nullptr) {
        std::fclose(file);
    }

    return file != nullptr;
}

std::string TextOf(const std::string &path) {
    std::vector<std::uint8_t> bytes;
    std::string error;
    CHECK(demo::ReadWholeFile(path, bytes, error));
    return std::string(bytes.begin(), bytes.end());
}

// ---------------------------------------------------------------- faces

constexpr int LumpTextures = 2;
constexpr int LumpVertices = 3;
constexpr int LumpTextureInfo = 6;
constexpr int LumpFaces = 7;
constexpr int LumpEdges = 12;
constexpr int LumpSurfaceEdges = 13;
constexpr std::size_t HeaderBytes = sizeof(std::int32_t) + LumpCount * 2 * sizeof(std::int32_t);

using Lumps = std::vector<std::vector<std::uint8_t>>;

std::int32_t GetS32(const std::vector<std::uint8_t> &bytes, std::size_t place) {
    std::uint32_t value = 0;
    for (std::size_t index = 0; index < sizeof(value); index++) {
        value |= static_cast<std::uint32_t>(bytes[place + index]) << (8 * index);
    }

    return static_cast<std::int32_t>(value);
}

void SetS32(std::vector<std::uint8_t> &bytes, std::size_t place, std::int32_t value) {
    std::vector<std::uint8_t> written;
    PutS32(written, value);
    std::copy(written.begin(), written.end(), bytes.begin() + static_cast<std::ptrdiff_t>(place));
}

void SetS16(std::vector<std::uint8_t> &bytes, std::size_t place, int value) {
    std::vector<std::uint8_t> written;
    PutS16(written, static_cast<std::int16_t>(value));
    std::copy(written.begin(), written.end(), bytes.begin() + static_cast<std::ptrdiff_t>(place));
}

void SetF32(std::vector<std::uint8_t> &bytes, std::size_t place, float value) {
    std::vector<std::uint8_t> written;
    PutF32(written, value);
    std::copy(written.begin(), written.end(), bytes.begin() + static_cast<std::ptrdiff_t>(place));
}

Lumps Split(const std::vector<std::uint8_t> &file) {
    Lumps lumps;
    for (std::size_t lump = 0; lump < LumpCount; lump++) {
        const std::size_t entry = sizeof(std::int32_t) + lump * 2 * sizeof(std::int32_t);
        const auto begin = file.begin() + GetS32(file, entry);
        lumps.emplace_back(begin, begin + GetS32(file, entry + sizeof(std::int32_t)));
    }

    return lumps;
}

std::vector<std::uint8_t> Join(const Lumps &lumps) {
    std::vector<std::uint8_t> file;
    PutS32(file, BspVersion);
    std::size_t offset = HeaderBytes;
    for (const auto &lump : lumps) {
        PutS32(file, static_cast<std::int32_t>(offset));
        PutS32(file, static_cast<std::int32_t>(lump.size()));
        offset += lump.size();
    }

    for (const auto &lump : lumps) {
        file.insert(file.end(), lump.begin(), lump.end());
    }

    return file;
}

void PutTexture(std::vector<std::uint8_t> &out, const std::string &name) {
    constexpr std::size_t NameBytes = 16;
    constexpr std::size_t TailBytes = 24;   // width, height and four mip offsets
    out.insert(out.end(), name.begin(), name.end());
    out.insert(out.end(), NameBytes - name.size() + TailBytes, 0);
}

// Where the numbers the tests change lie in the lumps of FaceLumps.
constexpr std::size_t FaceBytes = 20;
constexpr std::size_t TextureInfoTexture = 32;
constexpr std::size_t FirstEdge = 4;
constexpr std::size_t EdgeCount = 8;
constexpr std::size_t FaceTextureInfo = 10;
constexpr std::size_t FirstFace = 56;
constexpr std::size_t FaceCount = 60;
constexpr std::size_t ModelBytes = 64;

// The room with one brush entity, of class className, and two square faces: one
// of the world with worldTexture, and one of the brush with brushTexture.
Lumps FaceLumps(const std::string &worldTexture, const std::string &brushTexture, const std::string &className) {
    const TestBrush brush { { 200.0f, 0.0f, 0.0f }, { 264.0f, 64.0f, 64.0f }, className, "\"origin\" \"8 16 24\"\n" };
    Lumps lumps = Split(BoxesMap({}, { brush }));
    constexpr int TextureHeader = 12;   // the count and two offsets
    constexpr int TextureBytes = 40;
    for (const int number : { 2, TextureHeader, TextureHeader + TextureBytes }) {
        PutS32(lumps[LumpTextures], number);
    }

    PutTexture(lumps[LumpTextures], worldTexture);
    PutTexture(lumps[LumpTextures], brushTexture);
    for (int square = 0; square < 2; square++) {
        const float z = 32.0f * static_cast<float>(square);
        for (const auto &[x, y] : { std::pair(0.0f, 0.0f), std::pair(0.0f, 64.0f), std::pair(64.0f, 64.0f),
                 std::pair(64.0f, 0.0f) }) {
            PutF32(lumps[LumpVertices], x);
            PutF32(lumps[LumpVertices], y);
            PutF32(lumps[LumpVertices], z);
        }

        lumps[LumpTextureInfo].insert(lumps[LumpTextureInfo].end(), TextureInfoTexture, 0);
        PutS32(lumps[LumpTextureInfo], square);
        PutS32(lumps[LumpTextureInfo], 0);
    }

    // Edge 0 is never used. Every other edge runs against its square.
    PutS32(lumps[LumpEdges], 0);
    for (const int first : { 0, 4 }) {
        for (const auto &[a, b] : { std::pair(0, 1), std::pair(2, 1), std::pair(2, 3), std::pair(0, 3) }) {
            PutS16(lumps[LumpEdges], static_cast<std::int16_t>(first + a));
            PutS16(lumps[LumpEdges], static_cast<std::int16_t>(first + b));
        }
    }

    for (const int edge : { 1, -2, 3, -4, 5, -6, 7, -8 }) {
        PutS32(lumps[LumpSurfaceEdges], edge);
    }

    for (int face = 0; face < 2; face++) {
        constexpr int Corners = 4;
        constexpr std::size_t LightBytes = 8;
        PutS32(lumps[LumpFaces], 0);
        PutS32(lumps[LumpFaces], face * Corners);
        PutS16(lumps[LumpFaces], Corners);
        PutS16(lumps[LumpFaces], static_cast<std::int16_t>(face));
        lumps[LumpFaces].insert(lumps[LumpFaces].end(), LightBytes, 0);
        SetS32(lumps[LumpModels], static_cast<std::size_t>(face) * ModelBytes + FirstFace, face);
        SetS32(lumps[LumpModels], static_cast<std::size_t>(face) * ModelBytes + FaceCount, 1);
    }

    return lumps;
}

struct Faces {
    bool read = false;
    std::vector<Vec3> vertices;
    std::vector<MapGroup> groups;
    std::string error;
};

Faces ReadFaces(const std::vector<std::uint8_t> &file) {
    Faces faces;
    Bsp map;
    CHECK(map.Load(file.data(), file.size(), faces.error));
    faces.read = ReadMapFaces(file.data(), file.size(), map, faces.vertices, faces.groups, faces.error);
    return faces;
}

void TestFaces() {
    const Faces faces = ReadFaces(Join(FaceLumps("FLOOR", "crate", "func_wall")));
    CHECK(faces.read && faces.error.empty());
    CHECK(faces.vertices.size() == 8);
    CHECK(faces.groups.size() == 2);
    if (faces.groups.size() == 2) {
        CHECK(faces.groups[0].model == 0 && faces.groups[0].className == "worldspawn");
        CHECK(SamePlace(faces.groups[0].origin, Vec3()));
        CHECK(faces.groups[0].triangles == std::vector<std::uint32_t>({ 0, 1, 2, 0, 2, 3 }));
        CHECK(faces.groups[1].model == 1 && faces.groups[1].className == "func_wall");
        CHECK(SamePlace(faces.groups[1].origin, Vec3(8.0f, 16.0f, 24.0f)));
        CHECK(faces.groups[1].triangles == std::vector<std::uint32_t>({ 4, 5, 6, 4, 6, 7 }));
        CHECK(SamePlace(faces.vertices[6], Vec3(64.0f, 64.0f, 32.0f)));
    }

    // How many triangles the world and the brush keep.
    const auto kept = [](const char *world, const char *brush, const char *className) {
        const Faces read = ReadFaces(Join(FaceLumps(world, brush, className)));
        CHECK(read.read && read.groups.size() == 2);
        return read.groups.size() == 2
            ? std::pair(read.groups[0].triangles.size() / 3, read.groups[1].triangles.size() / 3)
            : std::pair<std::size_t, std::size_t>(0, 0);
    };
    const std::pair<std::size_t, std::size_t> neither(0, 0);
    const std::pair<std::size_t, std::size_t> brushOnly(0, 2);
    CHECK(kept("SKY", "AAATRIGGER", "func_buyzone") == neither);
    CHECK(kept("clip", "origin", "func_door") == neither);
    CHECK(kept("Null", "hint", "func_wall") == neither);
    CHECK(kept("skip", "skyline", "func_wall") == brushOnly);
    CHECK(kept("aaatrigger", "aaatrigger", "trigger_hurt") == brushOnly);
    CHECK(kept("sky", "aaatrigger", "func_ladder") == brushOnly);

    // A texture the compiler did not find has no name.
    Lumps lumps = FaceLumps("floor", "crate", "func_wall");
    SetS32(lumps[LumpTextures], sizeof(std::int32_t), -1);
    CHECK(ReadFaces(Join(lumps)).read);
}

void TestRefusedFaces() {
    constexpr float NotANumber = std::numeric_limits<float>::quiet_NaN();
    constexpr int MostCorners = 64;
    const auto refuses = [](const char *lumpName, const std::function<void(Lumps &)> &change, int line) {
        Lumps lumps = FaceLumps("floor", "crate", "func_wall");
        change(lumps);
        const Faces faces = ReadFaces(Join(lumps));
        const bool refused = !faces.read && faces.vertices.empty() && faces.groups.empty()
            && Contains(faces.error, std::string("(") + lumpName + ")");
        if (!refused) {
            std::fprintf(stderr, "  read %d, error \"%s\"\n", faces.read ? 1 : 0, faces.error.c_str());
        }

        Check(refused, lumpName, line);
    };
#define REFUSES(lumpName, ...) refuses(lumpName, [&](Lumps &lumps) { __VA_ARGS__; }, __LINE__)
    REFUSES("textures", SetS32(lumps[LumpTextures], 0, 100000));
    REFUSES("textures", SetS32(lumps[LumpTextures], 0, -1));
    REFUSES("textures", SetS32(lumps[LumpTextures], 4, -2));
    REFUSES("textures", SetS32(lumps[LumpTextures], 4, static_cast<std::int32_t>(lumps[LumpTextures].size()) - 15));
    REFUSES("textures", lumps[LumpTextures].resize(3));
    REFUSES("texture info", SetS32(lumps[LumpTextureInfo], TextureInfoTexture, 2));
    REFUSES("texture info", SetS32(lumps[LumpTextureInfo], TextureInfoTexture, -1));
    REFUSES("faces", SetS16(lumps[LumpFaces], FaceTextureInfo, 2));
    REFUSES("faces", SetS32(lumps[LumpFaces], FirstEdge, -1));
    REFUSES("faces", SetS32(lumps[LumpFaces], FirstEdge, 5));
    REFUSES("faces", SetS32(lumps[LumpFaces], FirstEdge, 9));
    REFUSES("faces", SetS16(lumps[LumpFaces], EdgeCount, 2));
    REFUSES("surface edges", SetS32(lumps[LumpSurfaceEdges], 0, 9));
    REFUSES("surface edges", SetS32(lumps[LumpSurfaceEdges], 0, -9));
    REFUSES("surface edges", SetS32(lumps[LumpSurfaceEdges], 0, std::numeric_limits<std::int32_t>::min()));
    REFUSES("edges", SetS16(lumps[LumpEdges], 4, 8));
    REFUSES("edges", SetS16(lumps[LumpEdges], 4, -1));
    REFUSES("vertices", SetF32(lumps[LumpVertices], 4, NotANumber));
    REFUSES("vertices", SetF32(lumps[LumpVertices], 4, std::numeric_limits<float>::infinity()));
    REFUSES("vertices", SetF32(lumps[LumpVertices], 4, -32769.0f));
    REFUSES("models", SetS32(lumps[LumpModels], FirstFace, -1));
    REFUSES("models", SetS32(lumps[LumpModels], FirstFace, 3));
    REFUSES("models", SetS32(lumps[LumpModels], ModelBytes + FaceCount, 2));
    REFUSES("models", SetS32(lumps[LumpModels], ModelBytes + FaceCount, -1));
    for (const auto &[lump, name] : { std::pair(LumpVertices, "vertices"), std::pair(LumpTextureInfo, "texture info"),
             std::pair(LumpFaces, "faces"), std::pair(LumpEdges, "edges"),
             std::pair(LumpSurfaceEdges, "surface edges") }) {
        const std::size_t cut = static_cast<std::size_t>(lump);
        REFUSES(name, lumps[cut].pop_back());
    }

    // A face with as many corners as there may be, and with one more.
    const auto withCorners = [](int corners) {
        return [corners](Lumps &lumps) {
            for (int corner = 0; corner <= corners; corner++) {
                PutS32(lumps[LumpSurfaceEdges], 1);
            }

            SetS16(lumps[LumpFaces], EdgeCount, corners);
        };
    };
    refuses("faces", withCorners(MostCorners + 1), __LINE__);
#undef REFUSES
    Lumps most = FaceLumps("floor", "crate", "func_wall");
    withCorners(MostCorners)(most);
    const Faces faces = ReadFaces(Join(most));
    CHECK(faces.read && !faces.groups.empty() && faces.groups[0].triangles.size() == 3 * (MostCorners - 2));

    // More vertices and faces than the format's viewer takes.
    constexpr std::size_t TooMany = 65536;
    Lumps many = FaceLumps("floor", "crate", "func_wall");
    many[LumpVertices].resize(TooMany * 12);
    CHECK(Contains(ReadFaces(Join(many)).error, "(vertices)"));
    many = FaceLumps("floor", "crate", "func_wall");
    many[LumpFaces].resize(TooMany * FaceBytes);
    CHECK(Contains(ReadFaces(Join(many)).error, "(faces)"));

    // Entities that share a model must not multiply its faces without end.
    many = FaceLumps("floor", "crate", "func_wall");
    constexpr std::size_t SharedFaces = 1000;
    const std::vector<std::uint8_t> face(many[LumpFaces].begin(), many[LumpFaces].begin() + FaceBytes);
    many[LumpFaces].clear();
    for (std::size_t index = 0; index < SharedFaces; index++) {
        many[LumpFaces].insert(many[LumpFaces].end(), face.begin(), face.end());
    }

    SetS32(many[LumpModels], ModelBytes + FirstFace, 0);
    SetS32(many[LumpModels], ModelBytes + FaceCount, static_cast<std::int32_t>(SharedFaces));
    CHECK(ReadFaces(Join(many)).read);
    const std::string entity = "{\n\"classname\" \"func_wall\"\n\"model\" \"*1\"\n}\n";
    many[LumpEntities].pop_back();
    for (std::size_t total = 0; total < TooMany; total += SharedFaces) {
        many[LumpEntities].insert(many[LumpEntities].end(), entity.begin(), entity.end());
    }

    many[LumpEntities].push_back(0);
    CHECK(Contains(ReadFaces(Join(many)).error, "(models)"));

    // An entity that names a model the file does not have.
    const std::vector<std::uint8_t> file = Join(FaceLumps("floor", "crate", "func_wall"));
    Bsp other;
    std::string error;
    const std::vector<std::uint8_t> twoBrushes = BoxesMap({}, {
        { { 200.0f, 0.0f, 0.0f }, { 264.0f, 64.0f, 64.0f }, "func_wall", "" },
        { { 200.0f, 100.0f, 0.0f }, { 264.0f, 164.0f, 64.0f }, "func_wall", "" },
    });
    CHECK(other.Load(twoBrushes.data(), twoBrushes.size(), error));
    Faces mixed;
    CHECK(!ReadMapFaces(file.data(), file.size(), other, mixed.vertices, mixed.groups, mixed.error));
    CHECK(Contains(mixed.error, "(models)"));

    // A lump that reaches past the end of the file, and files cut short. The
    // map comes from the whole file, as Bsp refuses these itself.
    Bsp map;
    CHECK(map.Load(file.data(), file.size(), error));
    std::vector<std::uint8_t> past = file;
    constexpr std::size_t VertexLength = sizeof(std::int32_t) + (2 * LumpVertices + 1) * sizeof(std::int32_t);
    SetS32(past, VertexLength, 12 * 1000000);
    CHECK(!ReadMapFaces(past.data(), past.size(), map, mixed.vertices, mixed.groups, mixed.error));
    CHECK(Contains(mixed.error, "(vertices)"));
    for (const std::size_t size : { std::size_t(0), std::size_t(3), HeaderBytes - 1, HeaderBytes, file.size() - 1 }) {
        CHECK(!ReadMapFaces(file.data(), size, map, mixed.vertices, mixed.groups, mixed.error));
    }
}

// Whatever the bytes, reading ends, and what it gives can be drawn.
void TestDamagedFaces() {
    constexpr int Tries = 10000;
    constexpr int MostChanges = 4;
    const std::vector<std::uint8_t> file = Join(FaceLumps("floor", "crate", "func_wall"));
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    std::vector<std::size_t> places;
    for (std::size_t place = 0; place < HeaderBytes; place++) {
        places.push_back(place);
    }

    for (const int lump : { LumpTextures, LumpVertices, LumpTextureInfo, LumpFaces, LumpEdges, LumpSurfaceEdges,
             LumpModels }) {
        const std::size_t entry = sizeof(std::int32_t) + static_cast<std::size_t>(lump) * 2 * sizeof(std::int32_t);
        const std::size_t begin = static_cast<std::size_t>(GetS32(file, entry));
        const std::size_t size = static_cast<std::size_t>(GetS32(file, entry + sizeof(std::int32_t)));
        for (std::size_t place = begin; place < begin + size; place++) {
            places.push_back(place);
        }
    }

    std::mt19937 random(1);
    int read = 0;
    int refused = 0;
    for (int attempt = 0; attempt < Tries; attempt++) {
        std::vector<std::uint8_t> damaged = file;
        for (std::uint32_t change = 0; change <= random() % MostChanges; change++) {
            damaged[places[random() % places.size()]] = static_cast<std::uint8_t>(random());
        }

        Faces faces;
        if (!ReadMapFaces(damaged.data(), damaged.size(), map, faces.vertices, faces.groups, faces.error)) {
            CHECK(!faces.error.empty());
            refused++;
            continue;
        }

        read++;
        for (const MapGroup &group : faces.groups) {
            CHECK(group.triangles.size() % 3 == 0);
            for (const std::uint32_t vertex : group.triangles) {
                CHECK(vertex < faces.vertices.size());
            }
        }
    }

    CHECK(read > 0 && refused > 0);
}

// ---------------------------------------------------------------- JSON

struct Json {
    enum class Type { Null, Boolean, Number, Text, List, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::vector<Json> items;
    std::map<std::string, Json> members;

    // A member, or null when there is none.
    const Json &operator[](const char *name) const {
        static const Json None;
        const auto member = members.find(name);
        return member != members.end() ? member->second : None;
    }

    bool Has(const char *name) const {
        return members.count(name) != 0;
    }
};

class JsonReader {
public:
    explicit JsonReader(const std::string &text) : m_text(text) {
    }

    // The whole text as one value; fails when more or less is there.
    bool Read(Json &value) {
        const bool read = Value(value);
        Space();
        return read && m_place == m_text.size();
    }

private:
    void Space() {
        while (m_place < m_text.size() && (m_text[m_place] == ' ' || m_text[m_place] == '\n')) {
            m_place++;
        }
    }

    bool Take(const std::string &expected) {
        Space();
        if (m_text.compare(m_place, expected.size(), expected) != 0) {
            return false;
        }

        m_place += expected.size();
        return true;
    }

    bool Text(std::string &value) {
        if (!Take("\"")) {
            return false;
        }

        while (m_place < m_text.size() && m_text[m_place] != '"') {
            if (m_text[m_place] != '\\') {
                value += m_text[m_place++];
                continue;
            }

            constexpr std::size_t HexDigits = 4;
            constexpr int HexBase = 16;
            const char escaped = m_text[m_place + 1];
            m_place += 2;
            if (escaped == 'u') {
                value += static_cast<char>(
                    std::strtol(m_text.substr(m_place, HexDigits).c_str(), nullptr, HexBase));
                m_place += HexDigits;
            } else if (escaped == '"' || escaped == '\\') {
                value += escaped;
            } else {
                return false;
            }
        }

        return Take("\"");
    }

    bool Value(Json &value) {
        Space();
        if (m_place >= m_text.size()) {
            return false;
        }

        if (Take("null")) {
            return true;
        }

        if (Take("true") || Take("false")) {
            value.type = Json::Type::Boolean;
            value.boolean = m_text[m_place - 2] == 'u';
            return true;
        }

        if (m_text[m_place] == '"') {
            value.type = Json::Type::Text;
            return Text(value.text);
        }

        if (Take("[")) {
            value.type = Json::Type::List;
            if (Take("]")) {
                return true;
            }

            do {
                value.items.emplace_back();
                if (!Value(value.items.back())) {
                    return false;
                }
            } while (Take(","));
            return Take("]");
        }

        if (Take("{")) {
            value.type = Json::Type::Object;
            if (Take("}")) {
                return true;
            }

            do {
                std::string name;
                if (!Text(name) || !Take(":") || value.Has(name.c_str()) || !Value(value.members[name])) {
                    return false;
                }
            } while (Take(","));
            return Take("}");
        }

        value.type = Json::Type::Number;
        const char *begin = m_text.c_str() + m_place;
        char *end = nullptr;
        value.number = std::strtod(begin, &end);
        m_place += static_cast<std::size_t>(end - begin);
        return end != begin;
    }

    const std::string &m_text;
    std::size_t m_place = 0;
};

Vec3 PlaceOf(const Json &value) {
    if (value.items.size() < 3) {
        CHECK(value.items.size() >= 3);
        return Vec3();
    }

    return Vec3(static_cast<float>(value.items[0].number), static_cast<float>(value.items[1].number),
        static_cast<float>(value.items[2].number));
}

// The cost of the quickest way between two areas over the document's links
// with the document's numbers alone; negative when there is none. A breakable is
// paid for once: not again by a link that follows another through it. A ride may
// have to wait for its lift, a jump for the legs to rest from the last one, and
// nobody goes where one is closed.
float CostByDocument(const Json &document, const Json &route) {
    const std::size_t count = document["areas"].items.size();
    std::vector<std::vector<const Json *>> links(count);
    for (const Json &link : document["links"].items) {
        links[static_cast<std::size_t>(link["a"].number)].push_back(&link);
    }

    const float walk = static_cast<float>(document["ability"]["walk"].number);
    const float duck = static_cast<float>(document["ability"]["duck"].number);
    const float heuristic = static_cast<float>(document["ability"]["heuristic"].number);
    const Vec3 goal = PlaceOf(route["to"]);
    const std::size_t goalArea = static_cast<std::size_t>(route["toArea"].number);
    std::vector<float> cost(count, std::numeric_limits<float>::infinity());
    std::vector<Vec3> entry(count);
    std::vector<const Json *> entered(count, nullptr);
    std::map<double, const Json *> breakables;
    for (const Json &breakable : document["breakables"].items) {
        breakables[breakable["model"].number] = &breakable;
    }

    // Infinite for a link through something that bots do not break.
    const auto breakSeconds = [&breakables](const Json &link, const Json *into) {
        float seconds = 0.0f;
        for (const Json &model : link["breaks"].items) {
            const auto breakable = breakables.find(model.number);
            if (breakable == breakables.end() || (*breakable->second)["seconds"].type == Json::Type::Null) {
                return std::numeric_limits<float>::infinity();
            }

            const std::vector<Json> none;
            const std::vector<Json> &broken = into != nullptr ? (*into)["breaks"].items : none;
            const bool again = std::any_of(broken.begin(), broken.end(),
                [&model](const Json &other) { return other.number == model.number; });
            seconds += again ? 0.0f : static_cast<float>((*breakable->second)["seconds"].number);
        }

        return seconds;
    };
    // After one jump the legs have to rest for the next.
    const auto restSeconds = [walk](const Json &link, const Json *into) {
        if (into == nullptr || !into->Has("flight") || !link.Has("rest")) {
            return 0.0f;
        }

        const float between = Length(PlaceOf(link["from"]) - PlaceOf((*into)["to"])) / walk;
        const float flight = static_cast<float>((*into)["flight"].number);
        return std::max(static_cast<float>(link["rest"].number) - flight - between, 0.0f);
    };
    std::vector<bool> closed(count, false);
    using Open = std::pair<float, std::size_t>;
    std::priority_queue<Open, std::vector<Open>, std::greater<Open>> open;
    const std::size_t startArea = static_cast<std::size_t>(route["fromArea"].number);
    cost[startArea] = 0.0f;
    entry[startArea] = PlaceOf(route["from"]);
    open.emplace(0.0f, startArea);
    while (!open.empty()) {
        const std::size_t area = open.top().second;
        open.pop();
        if (area == goalArea) {
            return cost[area];
        }

        if (closed[area]) {
            continue;
        }

        closed[area] = true;
        const int flags = static_cast<int>(document["areas"].items[area]["flags"].number);
        const float speed = (flags & NavCrouchOnly) != 0 ? walk * duck : walk;
        for (const Json *link : links[area]) {
            if ((*link)["s"].type == Json::Type::Null || link->Has("shut")) {
                continue;
            }

            const Vec3 to = PlaceOf((*link)["to"]);
            const float wait = link->Has("wait") ? static_cast<float>((*link)["wait"].number) : 0.0f;
            const float reached = cost[area] + Length(PlaceOf((*link)["from"]) - entry[area]) / speed
                + breakSeconds(*link, entered[area]) + wait + restSeconds(*link, entered[area])
                + static_cast<float>((*link)["s"].number);
            const std::size_t target = static_cast<std::size_t>((*link)["b"].number);
            if (!closed[target] && reached < cost[target]) {
                cost[target] = reached;
                entry[target] = to;
                entered[target] = link;
                open.emplace(reached + (heuristic > 0.0f ? Length(goal - to) / heuristic : 0.0f), target);
            }
        }
    }

    return -1.0f;
}

constexpr float VentBottom = 80.0f;

// A box to jump on in the north, and in the south a vent high above the floor
// that is open in the west: out of it leads only a ducked drop.
std::vector<std::uint8_t> VentMap() {
    const TestBrush ceiling { { 156.0f, -224.0f, VentBottom + 40.0f }, { 300.0f, -176.0f, RoomHeight }, "func_wall",
        "" };
    return BoxesMap(
        {
            { 156.0f, -224.0f, 300.0f, -176.0f, VentBottom },
            { 156.0f, -260.0f, 300.0f, -224.0f, RoomHeight },
            { 156.0f, -176.0f, 300.0f, -140.0f, RoomHeight },
            { 300.0f, -260.0f, 330.0f, -140.0f, RoomHeight },
            { 200.0f, 200.0f, 300.0f, 300.0f, 40.0f },
        },
        { ceiling });
}

void TestJson() {
    const std::vector<std::uint8_t> file = VentMap();
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    // With so low a jump the box cannot be reached.
    MovementParams movement;
    movement.jumpSpeed = 150.0f;
    NavExport data;
    data.map = "de_test";
    data.crc = 0xABCu;
    data.ability = NavAbility::From(movement);
    data.graph = &graph;
    data.vertices = { Vec3(0.04f, -0.04f, -12.25f), Vec3(1.0f, 2.06f, 3.0f), Vec3(-32768.0f, 0.0f, 100.0f) };
    const std::string hostile = "</script><b>&\"\\ \x01\x7F\xE4\xFF";
    data.groups = { { 0, "worldspawn", Vec3(), { 0, 1, 2 } }, { 1, hostile, Vec3(8.0f, 0.0f, 0.5f), {} } };
    const Vec3 west(-400.0f, 0.0f, 0.0f);
    const Vec3 vent(280.0f, -200.0f, VentBottom);
    const Vec3 box(250.0f, 250.0f, 40.0f);
    data.goals = { { "objective A", west }, { "T spawn", vent } };
    data.routes = {
        PlanRoute(graph, data.ability, "out", vent, west),
        PlanRoute(graph, data.ability, "in", west, vent),
        PlanRoute(graph, data.ability, "up", west, box),
        PlanRoute(graph, data.ability, "down", box, west),
        PlanRoute(graph, data.ability, "nowhere", west, Vec3(5000.0f, 0.0f, 0.0f)),
    };
    data.findings = { { "move", "learned", 60, 58, 66, west, vent, 0.684f, std::numeric_limits<float>::infinity() },
        { "ladder", "refused", 2, 2, 3, vent, west, 1.0f, 6.71f } };
    data.stuck = { { PlaceKind::Blocked, west, vent, 14, "<func_door>", {}, 0.0f },
        { PlaceKind::Stuck, west, vent, 4, "", { { "rule-off", 1 }, { "holds", 3 } }, 31.04f } };

    const std::string text = WriteNavJson(data);
    CHECK(text == WriteNavJson(data));
    CHECK(!Contains(text, "<") && !Contains(text, ">") && !Contains(text, "&"));
    CHECK(std::all_of(text.begin(), text.end(), [](char letter) {
        return letter == '\n' || (letter >= 0x20 && letter < 0x7F);
    }));
    Json document;
    CHECK(JsonReader(text).Read(document));
    for (const char *section : { "format", "version", "map", "crc", "ability", "vertices", "groups", "areas", "moves",
             "links", "ladders", "movers", "breakables", "goals", "routes", "findings", "stuck", "graph" }) {
        CHECK(document.Has(section));
    }

    char graphText[16];
    std::snprintf(graphText, sizeof(graphText), "%08x", static_cast<unsigned int>(graph.Id()));
    CHECK(document["graph"].text == graphText);

    CHECK(document["format"].text == "botbrain-nav" && document["version"].number == 1.0);
    CHECK(document["map"].text == "de_test" && document["crc"].text == "00000abc");
    CHECK(static_cast<float>(document["ability"]["jump"].number) == movement.jumpSpeed);
    CHECK(static_cast<float>(document["ability"]["speed"].number) == movement.maxSpeed);
    CHECK(Contains(text, "\"vertices\":[0,0,-12.3,1,2.1,3,-32768,0,100]"));
    CHECK(document["groups"].items.size() == 2 && document["groups"].items[1]["class"].text == hostile);
    CHECK(document["groups"].items[0]["triangles"].items.size() == 3);

    // The areas and links are the graph's, in its order.
    CHECK(document["areas"].items.size() == graph.Areas().size());
    CHECK(document["moves"].items.size() == static_cast<std::size_t>(NavMoveCount));
    const std::vector<Json> &links = document["links"].items;
    std::size_t next = 0;
    std::size_t refused = 0;
    std::size_t crouchOnly = 0;
    for (std::size_t area = 0; area < graph.Areas().size() && area < document["areas"].items.size(); area++) {
        const NavNode &node = graph.Areas()[area];
        const Json &written = document["areas"].items[area];
        crouchOnly += (node.flags & NavCrouchOnly) != 0 ? 1 : 0;
        CHECK(static_cast<int>(written["flags"].number) == node.flags);
        CHECK(std::fabs(written["base"].number - node.baseZ) <= 0.051);
        CHECK(written["lo"].items.size() == 2 && written["hi"].items.size() == 2 && written["slope"].items.size() == 2);
        for (const NavLink &link : node.links) {
            if (next >= links.size()) {
                next++;
                continue;
            }

            const Json &entry = links[next++];
            CHECK(entry["a"].number == static_cast<double>(area) && entry["b"].number == link.target);
            CHECK(entry["m"].number == static_cast<double>(link.move));
            CHECK(SamePlace(PlaceOf(entry["from"]), link.from) && SamePlace(PlaceOf(entry["to"]), link.to));
            const bool allowed = NavGraph::Allows(link, data.ability);
            refused += allowed ? 0 : 1;
            CHECK((entry["s"].type == Json::Type::Null) == !allowed);
            CHECK(!allowed
                || static_cast<float>(entry["s"].number) == NavGraph::LinkSecondsFrom(node, link, data.ability));
            CHECK(entry.Has("rise") == (link.rise != 0.0f) && entry.Has("span") == (link.span != 0.0f));
        }
    }

    CHECK(next == links.size());
    CHECK(refused > 0 && crouchOnly > 0);

    // The document's numbers are enough to find the routes and their costs. The
    // vent's ledge takes a ducked player about two seconds to creep over.
    const std::vector<Json> &routes = document["routes"].items;
    CHECK(routes.size() == data.routes.size());
    for (const Json &route : routes) {
        constexpr float Rounding = 0.001f;
        const bool near = route["fromArea"].number >= 0.0 && route["toArea"].number >= 0.0;
        const float cost = near ? CostByDocument(document, route) : -1.0f;
        CHECK(route["found"].boolean == (cost >= 0.0f));
        CHECK((route["cost"].type == Json::Type::Null) == !route["found"].boolean);
        CHECK(!route["found"].boolean || std::fabs(static_cast<float>(route["cost"].number) - cost) <= Rounding);
        CHECK(route["found"].boolean == !route["points"].items.empty());
    }

    if (routes.size() == data.routes.size()) {
        constexpr double CreepSeconds = 2.0;
        const double straight = Length(west - vent) / movement.maxSpeed;
        CHECK(routes[0]["found"].boolean && routes[0]["cost"].number > straight + CreepSeconds);
        CHECK(routes[0]["length"].number >= Length2D(west - vent));
        CHECK(!routes[1]["found"].boolean && !routes[2]["found"].boolean);
        CHECK(routes[2]["toArea"].number >= 0.0);
        CHECK(routes[3]["found"].boolean);
        CHECK(routes[4]["toArea"].number == -1.0 && !routes[4]["found"].boolean);
        const std::vector<Json> &points = routes[3]["points"].items;
        CHECK(std::any_of(points.begin(), points.end(), [](const Json &point) {
            return point.items.size() == 4 && point.items[3].number == static_cast<double>(NavMove::Drop);
        }));
    }

    const std::vector<Json> &findings = document["findings"].items;
    CHECK(findings.size() == 2);
    if (findings.size() == 2) {
        CHECK(findings[0]["kind"].text == "move" && findings[0]["verdict"].text == "learned");
        CHECK(findings[0]["people"].number == 60.0 && findings[0]["seconds"].number == 0.68);
        CHECK(findings[0].Has("graph") && findings[0]["graph"].type == Json::Type::Null);
        CHECK(findings[1]["graph"].number == 6.71);
    }

    CHECK(document["stuck"].items.size() == 2);
    if (document["stuck"].items.size() == 2) {
        const Json &stay = document["stuck"].items[1];
        CHECK(stay["kind"].text == "stuck" && stay["detail"].text == "holds 3, rule-off 1");
        CHECK(stay["seconds"].number == 31.0);
    }

    if (!document["stuck"].items.empty()) {
        const Json &place = document["stuck"].items[0];
        CHECK(place["kind"].text == "blocked" && place["count"].number == 14.0);
        CHECK(place["detail"].text == "<func_door>" && SamePlace(PlaceOf(place["from"]), west));
        CHECK(place["seconds"].number == 0.0);
    }
}

constexpr float PlugHealth = 40.0f;
constexpr float VaultHealth = 500.0f;

// A thick wall with two tunnels: in the middle one that a breakable fills
// deeper than a player is wide, so that ways lead through it over more than
// one link, and in the south one behind something that takes too long to break.
std::vector<std::uint8_t> TunnelMap() {
    const TestBrush plug { { 240.0f, -32.0f, 0.0f }, { 360.0f, 32.0f, RoomHeight }, "func_breakable",
        "\"health\" \"40\"\n" };
    const TestBrush vault { { 300.0f, -432.0f, 0.0f }, { 308.0f, -368.0f, RoomHeight }, "func_breakable",
        "\"health\" \"500\"\n" };
    return BoxesMap(
        {
            { 200.0f, -RoomHalfWidth, 400.0f, -432.0f, RoomHeight },
            { 200.0f, -368.0f, 400.0f, -32.0f, RoomHeight },
            { 200.0f, 32.0f, 400.0f, RoomHalfWidth, RoomHeight },
        },
        { plug, vault });
}

// The ladders with their boxes, and which one each ladder link is on.
void TestLaddersJson() {
    constexpr float Top = 168.0f;
    const TestBrush west { { 196.0f, -16.0f, 0.0f }, { 200.0f, 16.0f, Top }, "func_ladder", "" };
    const TestBrush east { { 350.0f, 40.0f, 0.0f }, { 354.0f, 72.0f, Top }, "func_ladder", "" };
    const std::vector<std::uint8_t> file = BoxesMap({ { 200.0f, -100.0f, 350.0f, 100.0f, Top } }, { west, east });
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    NavExport data;
    data.map = "de_test";
    data.ability = NavAbility::From(MovementParams());
    data.graph = &graph;
    Json document;
    CHECK(JsonReader(WriteNavJson(data)).Read(document));
    const std::vector<Json> &ladders = document["ladders"].items;
    CHECK(ladders.size() == 2 && graph.Ladders().size() == 2);
    for (std::size_t index = 0; index < std::min(ladders.size(), graph.Ladders().size()); index++) {
        const TestBrush &brush = index == 0 ? west : east;
        CHECK(SamePlace(PlaceOf(ladders[index]["mins"]), Vec3(brush.lo[0], brush.lo[1], brush.lo[2])));
        CHECK(SamePlace(PlaceOf(ladders[index]["maxs"]), Vec3(brush.hi[0], brush.hi[1], brush.hi[2])));
        CHECK(ladders[index]["front"].number == (index == 0 ? -1.0 : 1.0));
    }

    const std::vector<Json> &links = document["links"].items;
    std::size_t next = 0;
    std::size_t named[2] = {};
    for (const NavNode &node : graph.Areas()) {
        for (const NavLink &link : node.links) {
            if (next >= links.size()) {
                next++;
                continue;
            }

            const Json &entry = links[next++];
            CHECK(entry.Has("record") == (link.move == NavMove::Ladder));
            if (link.move == NavMove::Ladder && link.record >= 0 && link.record < 2) {
                CHECK(entry["record"].number == link.record);
                named[link.record]++;
            }
        }
    }

    CHECK(next == links.size() && named[0] > 0 && named[1] > 0);
}

// The learned ways with how people go them, and which one each such link is.
void TestWaysJson() {
    const std::vector<std::uint8_t> file = BoxesMap(WayBoxes(), {}, WaySpawn);
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavWay way;
    way.takeoff.z = WayTop;
    way.landing.z = WayTop;
    PlaceAlong(-4.0f, 0.0f, way.takeoff.x, way.takeoff.y);
    PlaceAlong(WayGap + 30.0f, 0.0f, way.landing.x, way.landing.y);
    way.style = WayStyle::JumpDuck;
    way.minSpeed = 240.0f;
    way.people = 12;
    NavWay other = way;
    PlaceAlong(-4.0f, 40.0f, other.takeoff.x, other.takeoff.y);
    PlaceAlong(WayGap + 30.0f, 40.0f, other.landing.x, other.landing.y);
    other.style = WayStyle::Jump;
    NavBuildParams build;
    build.ways = { way, other };
    NavGraph graph;
    graph.Build(map, build);
    CHECK(graph.Ways().size() == 2);
    NavExport data;
    data.map = "de_test";
    data.ability = NavAbility::From(MovementParams());
    data.graph = &graph;
    const Vec3 west(WestMiddle[0], WestMiddle[1], WayTop);
    data.routes = { PlanRoute(graph, data.ability, "without", west, way.landing) };
    data.ability.ways = true;
    data.routes.push_back(PlanRoute(graph, data.ability, "with", west, way.landing));
    CHECK(!data.routes[0].found && data.routes[1].found);

    Json document;
    CHECK(JsonReader(WriteNavJson(data)).Read(document));
    const std::vector<Json> &ways = document["ways"].items;
    CHECK(ways.size() == 2);
    if (ways.size() == 2) {
        CHECK(Length(PlaceOf(ways[0]["takeoff"]) - way.takeoff) < 0.1f);
        CHECK(Length(PlaceOf(ways[0]["landing"]) - way.landing) < 0.1f);
        CHECK(ways[0]["style"].text == "jumpduck" && ways[1]["style"].text == "jump");
        CHECK(ways[0]["speed"].number == 240.0 && ways[0]["people"].number == 12.0);
    }

    const double move = static_cast<double>(static_cast<int>(NavMove::Way));
    CHECK(document["moves"].items.size() == static_cast<std::size_t>(NavMoveCount));
    std::vector<double> records;
    for (const Json &link : document["links"].items) {
        CHECK(link.Has("record") == (link["m"].number == move));
        if (link["m"].number == move) {
            records.push_back(link["record"].number);
        }
    }

    std::sort(records.begin(), records.end());
    CHECK(records == std::vector<double>({ 0.0, 1.0 }));
}

// The lift with its stops, which rides wait for it, what is closed under it, and
// a route over it.
void TestMoversJson() {
    const Vec3 below(-100.0f, -300.0f, 0.0f);
    const Vec3 above(420.0f, 0.0f, LedgeTop);
    // Where the map draws it up at the ledge it comes down to open ground.
    for (const bool startsUp : { false, true }) {
        const float down = startsUp ? LedgeTop - LiftThickness : 0.0f;
        TestBrush lift = LedgeLift();
        lift.lo[2] += down;
        lift.hi[2] += down;
        if (startsUp) {
            lift.keys.replace(lift.keys.find(AngleUp), std::string(AngleUp).size(), "90 0 0");
        }

        const std::vector<std::uint8_t> file = LedgeMap({ lift, Button(LowButton), Button(HighButton) });
        Bsp map;
        std::string error;
        CHECK(map.Load(file.data(), file.size(), error));
        NavGraph graph;
        graph.Build(map, NavBuildParams());
        CHECK(graph.Movers().size() == 1);
        if (graph.Movers().size() != 1) {
            continue;
        }

        NavExport data;
        data.map = "de_test";
        data.ability = NavAbility::From(MovementParams());
        data.graph = &graph;
        data.routes = { PlanRoute(graph, data.ability, "without", below, above) };
        data.ability.rides = true;
        data.routes.push_back(PlanRoute(graph, data.ability, "up", below, above));
        CHECK(!data.routes[0].found && data.routes[1].found);

        Json document;
        CHECK(JsonReader(WriteNavJson(data)).Read(document));
        const NavMover &mover = graph.Movers()[0];
        const std::vector<Json> &movers = document["movers"].items;
        CHECK(movers.size() == 1);
        if (movers.size() != 1 || movers[0]["stops"].items.size() != 2) {
            CHECK(false);
            continue;
        }

        CHECK(movers[0]["model"].number == 1.0 && movers[0]["mins"].items[0].number == LiftLow[0]);
        CHECK(movers[0]["maxs"].items[2].number == lift.hi[2]);
        for (std::size_t index = 0; index < 2; index++) {
            const Json &stop = movers[0]["stops"].items[index];
            const bool low = (index == 0) != startsUp;
            CHECK(std::fabs(static_cast<float>(stop["floor"].number) - (low ? LiftThickness : LedgeTop)) < 0.1f);
            CHECK(stop["button"].number == (low ? 2.0 : 3.0));
            CHECK(stop["boardings"].items.size() == mover.stops[index].boardings.size());
            CHECK(!stop["boardings"].items.empty());
        }

        const double ride = static_cast<double>(static_cast<int>(NavMove::Ride));
        int rides = 0;
        int shut = 0;
        for (const Json &link : document["links"].items) {
            CHECK(link.Has("wait") == (link["m"].number == ride));
            CHECK(link.Has("record") == (link["m"].number == ride));
            shut += link.Has("shut") ? 1 : 0;
            if (link["m"].number == ride) {
                const bool fromFirst = (link["from"].items[2].number < link["to"].items[2].number) != startsUp;
                CHECK(link["record"].number == 0.0);
                CHECK(fromFirst ? link["wait"].number == 0.0 : link["wait"].number > 1.0);
                rides++;
            }
        }

        CHECK(rides > 0 && (shut > 0) == startsUp);
        const std::vector<Json> &routes = document["routes"].items;
        CHECK(routes.size() == 2);
        if (routes.size() == 2) {
            constexpr float Rounding = 0.001f;
            CHECK(std::fabs(static_cast<float>(routes[1]["cost"].number) - CostByDocument(document, routes[1]))
                <= Rounding);
        }
    }
}

// With a teleport a straight line tells nothing of the least time.
void TestTeleportJson() {
    const TestBrush trigger { { 200.0f, -300.0f, 0.0f }, { 260.0f, -240.0f, 96.0f }, "trigger_teleport",
        Key("target", "there") };
    const std::vector<std::uint8_t> file = BoxesMap({}, { trigger },
        "{\n" + Key("classname", "info_teleport_destination") + Key("targetname", "there") + Key("origin", "-300 300 1")
            + "}\n");
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    NavExport data;
    data.map = "de_test";
    data.ability = NavAbility::From(MovementParams());
    data.graph = &graph;
    const Vec3 near(160.0f, -270.0f, 0.0f);
    const Vec3 there(-300.0f, 300.0f, 0.0f);
    data.routes = { PlanRoute(graph, data.ability, "through", near, there) };
    CHECK(data.routes[0].found && data.routes[0].cost < 1.0f);
    Json document;
    CHECK(JsonReader(WriteNavJson(data)).Read(document));
    CHECK(document["ability"]["heuristic"].number == 0.0);
    const double teleport = static_cast<double>(static_cast<int>(NavMove::Teleport));
    const std::vector<Json> &links = document["links"].items;
    CHECK(std::any_of(
        links.begin(), links.end(), [teleport](const Json &link) { return link["m"].number == teleport; }));
    CHECK(std::fabs(data.routes[0].cost - CostByDocument(document, document["routes"].items[0])) < 0.001f);
}

// What stands in links' way and what breaking it counts as.
void TestBreakablesJson() {
    const std::vector<std::uint8_t> file = TunnelMap();
    Bsp map;
    std::string error;
    CHECK(map.Load(file.data(), file.size(), error));
    NavGraph graph;
    graph.Build(map, NavBuildParams());
    NavExport data;
    data.map = "de_test";
    data.ability = NavAbility::From(MovementParams());
    data.graph = &graph;
    const Vec3 west(100.0f, -300.0f, 0.0f);
    const Vec3 east(460.0f, -300.0f, 0.0f);
    data.routes = { PlanRoute(graph, data.ability, "unbroken", west, east) };
    data.ability.breaks = true;
    data.routes.push_back(PlanRoute(graph, data.ability, "through", west, east));
    CHECK(!data.routes[0].found && data.routes[1].found);

    Json document;
    CHECK(JsonReader(WriteNavJson(data)).Read(document));
    const std::vector<Json> &breakables = document["breakables"].items;
    CHECK(breakables.size() == 2);
    if (breakables.size() == 2) {
        CHECK(breakables[0]["model"].number == 1.0 && breakables[0]["health"].number == PlugHealth);
        CHECK(static_cast<float>(breakables[0]["seconds"].number) == BreakCost(PlugHealth));
        CHECK(breakables[1]["model"].number == 2.0 && breakables[1]["health"].number == VaultHealth);
        CHECK(breakables[1].Has("seconds") && breakables[1]["seconds"].type == Json::Type::Null);
    }

    const std::vector<Json> &links = document["links"].items;
    std::size_t next = 0;
    std::size_t named[3] = {};
    for (const NavNode &node : graph.Areas()) {
        for (const NavLink &link : node.links) {
            if (next >= links.size()) {
                next++;
                continue;
            }

            const Json &entry = links[next++];
            std::vector<int> models;
            for (const Json &model : entry["breaks"].items) {
                models.push_back(static_cast<int>(model.number));
            }

            std::vector<int> expected;
            for (const int model : link.breaks) {
                if (model != 0) {
                    expected.push_back(model);
                    named[model]++;
                }
            }

            CHECK(models == expected && entry.Has("breaks") == !expected.empty());
        }
    }

    CHECK(next == links.size() && named[1] > 0 && named[2] > 0);
    const std::vector<Json> &routes = document["routes"].items;
    CHECK(routes.size() == data.routes.size());
    if (routes.size() == data.routes.size()) {
        constexpr float Rounding = 0.001f;
        const float cost = CostByDocument(document, routes[1]);
        CHECK(std::fabs(static_cast<float>(routes[1]["cost"].number) - cost) <= Rounding);
        // The breakable once, and the way.
        CHECK(cost > BreakCost(PlugHealth) + Length(east - west) / MovementParams().maxSpeed);
        CHECK(cost < BreakCost(PlugHealth) * 2.0f);
    }
}

// ---------------------------------------------------------------- the page

void TestPage(const std::string &viewer) {
    const std::string openTag = "<script type=\"application/json\" id=\"nav-data\">";
    const std::string json = "{\n\"format\":\"botbrain-nav\"}\n";
    std::string html;
    std::string error;
    CHECK(PutInPage("<p>" + openTag + "</script><script>1</script>", json, html, error));
    CHECK(html == "<p>" + openTag + json + "</script><script>1</script>");
    CHECK(!PutInPage("<p></p>", json, html, error) && !error.empty());
    CHECK(!PutInPage(openTag + "</script>" + openTag + "</script>", json, html, error));
    CHECK(!PutInPage(openTag + "{}</script>", json, html, error));

    // The viewer itself takes data once, and may not load anything.
    const std::string page = TextOf(viewer);
    CHECK(PutInPage(page, json, html, error));
    CHECK(html.size() == page.size() + json.size() && !PutInPage(html, json, html, error));
    const std::size_t head = page.find("<head>");
    const std::size_t policy = page.find("<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; "
                                         "script-src 'unsafe-inline'; style-src 'unsafe-inline'\">");
    CHECK(head != std::string::npos && policy == head + std::string("<head>\n").size());
    CHECK(!Contains(page, "innerHTML") && !Contains(page, "http://") && !Contains(page, "https://"));
}

// ---------------------------------------------------------------- logs and reports

constexpr std::uint32_t LogCrc = 0x97408A07u;
constexpr char StuckLine[] = "bot_brain: stuck de_nuke (632 -1144 -415) pushing 5.0 s to (700 -1144 -415)";
constexpr char FailedLine[] =
    "bot_brain: failed de_nuke (632 -1144 -415) -> (700 -1144 -415) gap time after 2.5 s enemy no";
constexpr char BlockedLine[] =
    "bot_brain: blocked de_nuke (632 -1144 -415) -> (648 -1144 -415) strikes 2 for 40 s by func_door";
constexpr char LogTime[] = "L 12/23/2026 - 01:53:11: ";

struct Log {
    bool read = false;
    std::vector<NavPlace> places;
    NavLogStats stats;
    std::string error;
};

Log ReadLog(const std::string &text) {
    Log log;
    log.read = ReadNavLog(ScratchFile("nav_tool.log", text), "de_nuke", LogCrc, log.places, log.stats, log.error);
    return log;
}

void TestLogLines() {
    for (const std::string &start : { std::string(), std::string(LogTime) }) {
        for (const std::string &end : { std::string("\n"), std::string("\r\n") }) {
            std::string text = "Server started" + end;
            for (const char *line : { "bot_brain: map de_nuke crc 97408a07 ways 83", StuckLine, FailedLine,
                     "bot_brain: landed de_nuke (820 -1390 -416) -> (820 -1434 -416) break after 0.9 s enemy no",
                     BlockedLine, "bot_brain: crushed de_nuke (220 1470 -640) by func_door",
                     "bot_brain: moves de_nuke jump 40/42 0.7 s, ladder 11/12 2.1 s",
                     "bot_brain: errand de_nuke 4 gives-up-talking (632 -1144 -415) time 93.4",
                     "bot_brain: log full" }) {
                text += start + line + end;
            }

            const Log log = ReadLog(text);
            CHECK(log.read && log.error.empty() && log.stats.malformed == 0 && log.stats.otherVersion == 0);
            CHECK(log.places.size() == 4);
            if (log.places.size() != 4) {
                continue;
            }

            const Vec3 at(632.0f, -1144.0f, -415.0f);
            const NavPlace &stuck = log.places[0];
            CHECK(stuck.kind == PlaceKind::Stuck && PlaceDetail(stuck) == "pushing" && stuck.count == 1);
            CHECK(stuck.seconds == 5.0f);
            CHECK(SamePlace(stuck.from, at) && SamePlace(stuck.to, Vec3(700.0f, -1144.0f, -415.0f)));
            const NavPlace &failed = log.places[1];
            CHECK(failed.kind == PlaceKind::Failed && PlaceDetail(failed) == "gap time" && SamePlace(failed.from, at));
            CHECK(failed.seconds == 2.5f);
            const NavPlace &landed = log.places[2];
            CHECK(landed.kind == PlaceKind::Landed && PlaceDetail(landed) == "break" && landed.seconds == 0.0f);
            const NavPlace &blocked = log.places[3];
            CHECK(blocked.kind == PlaceKind::Blocked && PlaceDetail(blocked) == "func_door");
            CHECK(SamePlace(blocked.to, Vec3(648.0f, -1144.0f, -415.0f)));
        }
    }

    // The other causes and moves, and the map's name in other letters.
    const Log others = ReadLog(
        "bot_brain: failed DE_Nuke (0 0 0) -> (0 0 90) ladder turned-back after 1.0 s enemy yes\n"
        "bot_brain: failed de_nuke (0 0 0) -> (0 0 90) ladder jumped-off after 1.0 s enemy no\n"
        "bot_brain: failed de_nuke (0 0 0) -> (0 0 90) break waited after 1.0 s enemy no");
    CHECK(others.read && others.places.size() == 3 && others.stats.malformed == 0);

    // Lines that say nothing about this map, on their own.
    const std::string longLine = std::string(StuckLine) + std::string(5000, 'x');
    for (const std::string &line : { std::string("bot_brain: stuck de_nuke2 (1 2 3) pushing 5.0 s to (4 5 6)"),
             std::string("bot_brain: stuck de_dust2 (1 2 3) pushing 5.0 s to (4 5 6)"),
             std::string("\"Bob<3><BOT><CT>\" say \"") + StuckLine + "\"",
             std::string(LogTime) + "\"" + StuckLine + "<3><BOT><CT>\" say \"hello\"", std::string("x") + StuckLine,
             std::string("L 12/23/2026 - 01:53: ") + StuckLine, longLine, std::string() }) {
        const Log log = ReadLog(line + "\n");
        CHECK(!log.read && !log.error.empty() && log.places.empty() && log.stats.malformed == 0);
        CHECK(ReadLog(line + "\n" + StuckLine + "\n").places.size() == 1);
    }

    // Damaged ones are counted.
    const std::string cut = StuckLine;
    for (const std::string &line : { cut.substr(0, cut.size() - 4), std::string(FailedLine) + "w",
             std::string("bot_brain: stuck de_nuke (632 -1144"),
             std::string("bot_brain: stuck de_nuke (32769 0 0) pushing 5.0 s to (0 0 0)"),
             std::string("bot_brain: stuck de_nuke (0 0 0) pushing 5.0 s to (0 0 -99999999999999999999)"),
             std::string("bot_brain: stuck de_nuke (nan 0 0) pushing 5.0 s to (0 0 0)"),
             std::string("bot_brain: stuck de_nuke (0 0 0) sleeping 5.0 s to (0 0 0)"),
             std::string("bot_brain: stuck de_nuke (0 0 0) pushing -5.0 s to (0 0 0)"),
             std::string("bot_brain: failed de_nuke (0 0 0) -> (0 0 0) flying time after 2.5 s enemy no"),
             std::string("bot_brain: failed de_nuke (0 0 0) -> (0 0 0) gap boredom after 2.5 s enemy no"),
             std::string("bot_brain: blocked de_nuke (0 0 0) -> (0 0 0) strikes 2.5 for 40 s by func_door"),
             std::string("bot_brain: blocked de_nuke (0 0 0) -> (0 0 0) strikes 2 for 40 s by ") }) {
        const Log log = ReadLog(line + "\n" + BlockedLine + "\n");
        CHECK(log.read && log.places.size() == 1 && log.stats.malformed == 1);
    }

    Log missing;
    CHECK(!ReadNavLog(g_scratch + "/no such file", "de_nuke", LogCrc, missing.places, missing.stats, missing.error));
    CHECK(!missing.error.empty());
}

void TestLogPlaces() {
    // The lines after a "map" line of another version do not count, until the
    // next.
    const std::string stuck = std::string(StuckLine) + "\n";
    const std::string otherVersion = "bot_brain: map de_nuke crc 00000001 ways 0\n";
    const std::string thisVersion = "bot_brain: map de_nuke crc 97408A07 ways 0\n";
    Log log = ReadLog(stuck + otherVersion + stuck + stuck + thisVersion + stuck);
    CHECK(log.read && log.places.size() == 1 && log.places[0].count == 2 && log.stats.otherVersion == 2);
    log = ReadLog(otherVersion + stuck);
    CHECK(!log.read && log.stats.otherVersion == 1);
    log = ReadLog(otherVersion + "bot_brain: map de_dust2 crc 00000001 ways 0\n" + stuck);
    CHECK(log.read && log.stats.otherVersion == 0);

    // Places near the first one's ends are one, when they are of a kind. Bots that stay
    // are at one place wherever they are to go, and whether they push or stand.
    log = ReadLog("bot_brain: stuck de_nuke (0 0 0) pushing 5.0 s to (500 0 0)\n"
                  "bot_brain: stuck de_nuke (48 0 0) pushing 5.0 s to (500 -48 0)\n"
                  "bot_brain: stuck de_nuke (49 0 0) pushing 5.0 s to (500 0 0)\n"
                  "bot_brain: stuck de_nuke (0 0 0) pushing 5.0 s to (549 0 0)\n"
                  "bot_brain: stuck de_nuke (0 0 0) standing 5.0 s to (500 0 0)\n"
                  "bot_brain: failed de_nuke (0 0 0) -> (500 0 0) gap time after 2.5 s enemy no\n"
                  "bot_brain: failed de_nuke (0 0 0) -> (549 0 0) gap time after 2.5 s enemy no\n"
                  "bot_brain: failed de_nuke (0 40 0) -> (500 0 0) gap time after 1.5 s enemy no\n");
    CHECK(log.places.size() == 4);
    CHECK(!log.places.empty() && log.places[0].count == 4 && log.places[0].from.x == 0.0f);
    CHECK(!log.places.empty() && log.places[0].to.x == 500.0f && log.places[0].seconds == 20.0f);
    CHECK(!log.places.empty() && PlaceDetail(log.places[0]) == "pushing 3, standing 1");
    CHECK(log.places.size() == 4 && log.places[2].count == 2 && log.places[2].seconds == 4.0f);

    // A second log adds to the first.
    CHECK(ReadNavLog(ScratchFile("nav_tool.log", stuck), "de_nuke", LogCrc, log.places, log.stats, log.error));
    CHECK(log.places.size() == 5);

    // No more places than there may be, but known ones go on counting.
    std::string many;
    constexpr int Beyond = 5;
    constexpr int Spacing = 100;
    constexpr int Columns = 500;
    for (int index = 0; index < static_cast<int>(MaxNavPlaces) + Beyond; index++) {
        const std::string place = "(" + std::to_string(index % Columns * Spacing - 25000) + " "
            + std::to_string(index / Columns * Spacing) + " 0)";
        many += "bot_brain: stuck de_nuke " + place + " pushing 5.0 s to " + place + "\n";
    }

    many += "bot_brain: stuck de_nuke (-25000 0 0) pushing 5.0 s to (-25000 0 0)\n";
    log = ReadLog(many);
    CHECK(log.read && log.places.size() == MaxNavPlaces && log.stats.beyondLimit == Beyond);
    CHECK(!log.places.empty() && log.places[0].count == 2);
}

// The keys that a line may have after what older ones hold.
void TestLogTails() {
    const std::string stay = "bot_brain: stuck de_nuke (632 -1144 -415) standing 5.0 s to (700 -1144 -415)";
    const std::string failed = "bot_brain: failed de_nuke (0 0 0) -> (0 0 60) jump time after 2.5 s enemy no";
    // Keys that nobody knows yet, with each form a value may have.
    const Log unknown = ReadLog(stay + " stay 3 mood angry cause holds spot (1 -2 3) spent 3.5 s left 10\n");
    CHECK(unknown.read && unknown.stats.malformed == 0 && unknown.places.size() == 1);
    CHECK(!unknown.places.empty() && PlaceDetail(unknown.places[0]) == "holds");
    CHECK(PlaceDetail(ReadLog(stay + " cause boredom\n").places.at(0)) == "other");
    for (const std::string &tail : { std::string(" stay"), std::string(" stay "), std::string(" stay 3 cause"),
             std::string(" stay 3 stay 3"), std::string(" stay x"), std::string(" stay 3.5"), std::string(" stay -1"),
             std::string(" next (1 2"), std::string(" clock 4.8"), std::string(" clock 4.8/8.0/1"),
             std::string(" cause a\"b"), std::string(" mood"), std::string(" "),
             " cause " + std::string(65, 'x') }) {
        const Log log = ReadLog(stay + tail + "\n" + BlockedLine + "\n");
        CHECK(log.read && log.places.size() == 1 && log.stats.malformed == 1);
    }

    // What went wrong with moves, by the tries they tell of.
    struct Case {
        const char *tail;
        const char *detail;
    };
    for (const Case &one : { Case { "", "jump time" }, Case { " at (1 2 3)", "jump time" },
             Case { " tries 0 at (1 2 3)", "jump time: stayed 1" },
             Case { " tries 1 rose 58/60 touched (0 0 0)", "jump time: low 1" },
             Case { " tries 1 rose 59/60 touched (0 0 0)", "jump time: short 1" },
             Case { " tries 1 rose 70/60", "jump time: in-air 1" },
             Case { " tries 2 rose -90/-60 touched (0 0 0)", "jump time: short 1" } }) {
        const Log log = ReadLog(failed + one.tail + "\n");
        CHECK(log.places.size() == 1 && log.stats.malformed == 0 && PlaceDetail(log.places[0]) == one.detail);
    }

    // The end of a stay tells how long it took; one of another map's stays does not.
    const std::string end =
        "bot_brain: unstuck de_nuke (632 -1144 -415) stay 3 after 8.5 s how moved by policy at (0 0 0)\n";
    const std::string numbered = stay + " stay 3 cause holds\n";
    CHECK(ReadLog(numbered + end).places.at(0).seconds == 8.5f);
    CHECK(ReadLog(numbered + end + end).places.at(0).seconds == 8.5f);
    CHECK(ReadLog(numbered + "bot_brain: map de_nuke crc 97408a07 ways 0\n" + end).places.at(0).seconds == 5.0f);
    CHECK(ReadLog(numbered + end.substr(0, end.find(" after")) + "\n").stats.malformed == 1);

    // Destinations without a way.
    const Log noWay = ReadLog("bot_brain: noway de_nuke (0 0 0) to (100 200 -300) sent lead\n"
                              "bot_brain: noway de_nuke (0 0 0) to (900 200 -300) sent nobody\n"
                              "bot_brain: noway de_nuke (0 0 0) to\n");
    CHECK(noWay.places.size() == 2 && noWay.stats.malformed == 1);
    CHECK(noWay.places.size() == 2 && noWay.places[0].kind == PlaceKind::NoWay && noWay.places[0].detail == "lead");
    CHECK(noWay.places.size() == 2 && noWay.places[1].detail == "other");

    // Lines of another graph count and are told of, if both sides name theirs.
    constexpr std::uint32_t Graph = 0x5B1F09C2u;
    for (const char *graph : { " graph 5b1f09c2", " graph 5b1f09c3", "" }) {
        const std::string path = ScratchFile("nav_tool.log",
            std::string("bot_brain: map de_nuke crc 97408a07 ways 0") + graph + "\n" + stay + "\n");
        for (const std::uint32_t own : { Graph, 0u }) {
            Log log;
            CHECK(ReadNavLog(path, "de_nuke", LogCrc, log.places, log.stats, log.error, own));
            CHECK(log.places.size() == 1);
            CHECK(log.stats.otherGraph == (own != 0 && Contains(graph, "5b1f09c3") ? 1 : 0));
        }
    }

    // A map whose name the log could not write as it is.
    Log odd;
    CHECK(ReadNavLog(ScratchFile("nav_tool.log", "bot_brain: map de_a_b crc 97408a07 ways 0\n"
                                                 "bot_brain: noway de_a_b (0 0 0) to (1 2 3) sent lead\n"),
        "de_a b", LogCrc, odd.places, odd.stats, odd.error));
    CHECK(odd.places.size() == 1);
}

// Made-up logs, whose numbers the comments work out.
constexpr char RoundStart[] = "L 12/23/2026 - 01:53:11: World triggered \"Round_Start\"\n";

std::string Repeated(const std::string &text, int count) {
    std::string repeated;
    for (int index = 0; index < count; index++) {
        repeated += text;
    }

    return repeated;
}

std::string OldStays(int count, const char *seconds = "5.0") {
    return Repeated(std::string("bot_brain: stuck de_test (0 0 0) standing ") + seconds + " s to (9 9 9)\n", count);
}

// A game with a "map" line in its first round, as a server prints it.
std::string GameText(int rounds, const std::string &lines, const std::string &version = "crc 0000000a ways 0") {
    return std::string(RoundStart) + "bot_brain: map de_test " + version + "\n" + lines
        + Repeated(RoundStart, rounds - 1);
}

std::vector<NavGame> GamesOf(const std::vector<std::string> &texts) {
    std::vector<NavGame> games;
    for (std::size_t index = 0; index < texts.size(); index++) {
        std::string error;
        CHECK(ReadNavGames(ScratchFile("game" + std::to_string(index) + ".log", texts[index]), games, error));
        std::remove((g_scratch + "/game" + std::to_string(index) + ".log").c_str());
    }

    return games;
}

// The line of a table that begins with name, its spaces drawn together; empty
// without one.
std::string RowOf(const std::string &text, const std::string &name) {
    const std::size_t begin = ("\n" + text).find("\n" + name + " ");
    if (begin == std::string::npos) {
        return std::string();
    }

    std::string row;
    for (const char letter : text.substr(begin, text.find('\n', begin) - begin)) {
        if (letter != ' ' || row.empty() || row.back() != ' ') {
            row += letter;
        }
    }

    return row;
}

std::string RoundLine(int lived, int decisions, const std::string &movers) {
    return "bot_brain: round de_test 1 bots 10 lived " + std::to_string(lived) + ".0 s game 20.0 s frames 2000 "
        "longest 0.012 s decisions " + std::to_string(decisions) + " throws 3 blinded 1 noway 2.0 s stays 1 movers "
        + movers + "\n";
}

void TestGames() {
    // Two maps in one log and a third game after a restart, whose lines go to their own.
    const std::string other = "L 12/23/2026 - 01:53:11: Started map \"de_other\" (CRC \"1\")\n"
        + std::string(RoundStart) + RoundStart
        + "bot_brain: map de_other crc 0000000b ways 2 graph 0000000c\n"
          "bot_brain: settings de_other log 2 ways 1\nbot_brain: stuck de_test (0 0 0) standing 5.0 s to (9 9 9)\n"
          "bot_brain: settings de_other log 2 ways 0\nbot_brain: log full\n";
    const std::vector<NavGame> games = GamesOf({ GameText(3, OldStays(2)) + other + GameText(1, OldStays(1)) });
    CHECK(games.size() == 3);
    if (games.size() != 3) {
        return;
    }

    CHECK(games[0].map == "de_test" && games[0].rounds == 3 && games[0].stays == 2 && games[0].stood == 10.0);
    CHECK(games[0].settings.empty() && games[0].graph == 0 && !games[0].full);
    // Of the second one's rounds before its "map" line only the last counts, and the start
    // of the third one's.
    CHECK(games[1].map == "de_other" && games[1].rounds == 2 && games[1].stays == 0 && games[1].full);
    CHECK(games[1].ways == 2 && games[1].graph == 12 && games[1].settingsChanged && games[1].stats.malformed == 0);
    CHECK(games[1].settings.size() == 2 && games[1].settings[1].second == "1");
    CHECK(games[2].stays == 1);

    // Without the server's own log, its "round" lines count the rounds.
    const std::string bare = "bot_brain: map de_test crc 0000000a ways 0\n";
    const std::vector<NavGame> quiet = GamesOf({ bare + Repeated(RoundLine(100, 3190, "policy 100.0 s 1"), 4) });
    CHECK(quiet.size() == 1 && quiet[0].rounds == 4 && quiet[0].lived == 400.0);

    // Switched on in a game's tenth round, a log is about that one and those after it.
    const std::string late = Repeated(RoundStart, 9) + GameText(3, RoundLine(100, 3190, "policy 100.0 s 1"));
    const std::vector<NavGame> joined = GamesOf({ late });
    CHECK(joined.size() == 1 && joined[0].rounds == 3);

    // The largest numbers that a line may hold add up all the same.
    constexpr double Most = 1.0e9;
    const std::vector<NavGame> large = GamesOf({ bare
        + Repeated("bot_brain: moves de_test jump 1000000000/1000000000 1.0 s, drop 0/1000000000 1.0 s, "
                   "jump 1000000000/1000000000 1.0 s, drop 0/1000000000 1.0 s\n", 2)
        + Repeated("bot_brain: round de_test 1 bots 1 lived 1.0 s throws 1000000000 blinded 1000000000 "
                   "movers policy 1.0 s 1000000000, policy 1.0 s 1000000000\n", 3) });
    CHECK(large.size() == 1 && large[0].stats.malformed == 0);
    if (large.size() == 1) {
        NavGame game = large[0];
        CHECK(game.throws == 3.0 * Most && game.blinded == 3.0 * Most && game.movers["policy"].times == 6.0 * Most);
        CHECK(game.moves["jump"].landed == 4.0 * Most && game.moves["jump"].failed == 0.0);
        CHECK(game.moves["drop"].landed == 0.0 && game.moves["drop"].failed == 4.0 * Most);
    }

    // A log's games end at a limit, and those of the next one count all the same.
    const std::vector<NavGame> many = GamesOf({ Repeated(bare, static_cast<int>(MaxNavGames) + 1), bare });
    CHECK(many.size() == MaxNavGames + 1);
    CHECK(many.size() == MaxNavGames + 1 && many.back().log != many.front().log);

    // Damaged lines are counted and change nothing.
    for (const std::string &line : { std::string("round de_test x bots 1 lived 1.0 s"),
             std::string("round de_test 1 bots 1"), std::string("round de_test 1 lived 1.0 s movers policy 3.0 s"),
             std::string("round de_test 1 lived 1.0 s movers policy 3.0 s 1,"),
             std::string("moves de_test jump 3/2 1.0 s"), std::string("moves de_test fly 1/2 1.0 s"),
             std::string("moves de_test jump 1/2 1.0 s, "),
             std::string("settings de_test log"), std::string("settings de_test log 2 log 2"),
             std::string("settings de_test"), std::string("unstuck de_test (0 0 0) stay 1") }) {
        const std::vector<NavGame> damaged = GamesOf({ GameText(1, "bot_brain: " + line + "\n") });
        CHECK(damaged.size() == 1 && damaged[0].stats.malformed == 1 && damaged[0].lived == 0.0);
        CHECK(damaged.size() == 1 && damaged[0].moves.empty() && damaged[0].settings.empty());
    }

    std::string error;
    std::vector<NavGame> none;
    CHECK(!ReadNavGames(ScratchFile("nav_tool.log", OldStays(1) + "bot_brain: map de_test\n"), none, error));
    CHECK(none.empty() && !error.empty());
    CHECK(!ReadNavGames(g_scratch + "/no such file", none, error));
}

void TestSpeed() {
    const auto speedOf = [](const std::string &lines) {
        return SpeedOf(GamesOf({ GameText(1, lines) }).at(0));
    };
    CHECK(speedOf(RoundLine(100, 3190, "policy 100.0 s 1")) == NavSpeed::Full);
    CHECK(speedOf(RoundLine(100, 2980, "policy 100.0 s 1")) == NavSpeed::Slowed);
    // A model with a pace of its own says so.
    const std::string slower = "bot_brain: settings de_test log 2 model-version 2 decision-rate 25\n";
    CHECK(speedOf(slower + RoundLine(100, 2490, "policy 100.0 s 1")) == NavSpeed::Full);
    CHECK(speedOf(slower + RoundLine(100, 2300, "policy 100.0 s 1")) == NavSpeed::Slowed);
    // Each side by its own model's, where the log tells what each did.
    const auto sides = [](int decisions, int decisionsT) {
        return "bot_brain: round de_test 1 bots 10 lived 100.0 s game 20.0 s frames 2000 longest 0.012 s decisions "
            + std::to_string(decisions) + " lived-t 40.0 s decisions-t " + std::to_string(decisionsT)
            + " throws 3 blinded 1 noway 2.0 s stays 1 movers policy 100.0 s 1\n";
    };
    const std::string two = "bot_brain: settings de_test log 2 model-version 2 model-t-version 1 decision-rate 25 "
                            "decision-rate-t 32\n";
    CHECK(speedOf(two + sides(1494 + 1276, 1276)) == NavSpeed::Full);
    CHECK(speedOf(two + sides(1494 + 1100, 1100)) == NavSpeed::Slowed);
    CHECK(speedOf(two + sides(1350 + 1276, 1276)) == NavSpeed::Slowed);
    CHECK(speedOf(slower + sides(2490, 996)) == NavSpeed::Full);
    CHECK(SlowDecisionsOf(GamesOf({ GameText(1, two + sides(1494 + 1100, 1100)) }).at(0)) == 27.5);
    // The rate counts, whatever the stays say.
    CHECK(speedOf(RoundLine(100, 3190, "policy 100.0 s 1") + OldStays(30, "5.2")) == NavSpeed::Full);
    CHECK(speedOf(OldStays(19)) == NavSpeed::Unknown);
    CHECK(speedOf(OldStays(20)) == NavSpeed::Full);
    CHECK(speedOf(OldStays(19) + OldStays(1, "5.1")) == NavSpeed::Full);
    CHECK(speedOf(OldStays(18) + OldStays(2, "5.1")) == NavSpeed::Slowed);
}

void TestSummary() {
    const std::string stay = "bot_brain: stuck de_test (0 0 0) standing 5.0 s to (9 9 9) stay 1 cause holds\n";
    const std::string end = "bot_brain: unstuck de_test (0 0 0) stay 1 after 8.0 s how moved by policy at (9 9 9)\n";
    const std::string far = "bot_brain: stuck de_test (900 0 0) pushing 5.0 s to (9 9 9) stay 2 cause pushes\n";
    const std::string landed = "bot_brain: landed de_test (0 0 0) -> (9 0 40) jump after 0.5 s enemy no tries 1 "
                               "at (9 0 40)\n";
    const std::string failed = "bot_brain: failed de_test (0 0 0) -> (9 0 40) jump time after 2.5 s enemy no tries 1 "
                               "rose 20/40 touched (0 0 0) at (0 0 0)\n";
    const std::string waited = "bot_brain: failed de_test (0 0 0) -> (9 0 40) ladder waited after 9.0 s enemy no "
                               "tries 0 at (0 0 0)\n";
    const std::string settings = "bot_brain: settings de_test log 2 ways 1\n";
    const std::string version = "crc 0000000a ways 3 graph 0000000d";
    // Stays 4, 1 and 4 in rounds 2, 1 and 2: 1.80 a round. Off that by 0.4, -0.8 and
    // 0.4, whose squares are 0.96 together: 2 * sqrt(0.96 * 3 / 2) / 5 = 0.48.
    const std::vector<std::string> first = {
        GameText(2, settings + stay + end + Repeated(far, 3) + Repeated(landed, 3) + failed + waited
                + RoundLine(100, 3190, "policy 60.0 s 5, route 40.0 s 4"), version),
        GameText(1, settings + far + landed + RoundLine(100, 3190, "policy 80.0 s 5, route 20.0 s 4"), version),
        GameText(2, settings + Repeated(far, 4) + landed + RoundLine(100, 3190, "policy 100.0 s 1"), version),
    };
    // One stay a round in each. Of 30 jumps 24 landed.
    const std::string old = OldStays(2) + "bot_brain: moves de_test jump 8/10 0.5 s\n";
    const std::vector<std::string> second = { GameText(2, old), GameText(2, old), GameText(2, old) };
    SummaryOptions options;
    options.logs = { "a" };
    const std::vector<NavGame> games = GamesOf(first);
    const std::string alone = SummaryText(games, {}, options);
    CHECK(RowOf(alone, "de_test crc 0000000a") == "de_test crc 0000000a 3 games");
    CHECK(RowOf(alone, "rounds") == "rounds 5");
    CHECK(RowOf(alone, "stays a round") == "stays a round 1.80");
    CHECK(RowOf(alone, "  pushes") == " pushes 1.60" && RowOf(alone, "  holds") == " holds 0.20");
    // 9 stays of 5 s, one of which went on for 3 s.
    CHECK(RowOf(alone, "seconds stood a round") == "seconds stood a round 9.6");
    CHECK(RowOf(alone, "jump began / landed") == "jump began / landed 6 / 83%");
    CHECK(RowOf(alone, "ladder began / landed") == "ladder began / landed 0 / -");
    CHECK(RowOf(alone, "moved by policy") == "moved by policy 80.0%");
    CHECK(RowOf(alone, "decisions a second") == "decisions a second 31.9");
    CHECK(RowOf(alone, "throws a round") == "throws a round 1.80");
    CHECK(RowOf(alone, "seconds without a way a round") == "seconds without a way a round 1.2");
    CHECK(Contains(alone, "  2.5 s 1x (0 0 0) -> (9 0 40) jump time: low 1\n"));
    CHECK(Contains(alone, "  40.0 s 8x (900 0 0) pushes\n  8.0 s 1x (0 0 0) holds\n"));
    CHECK(!Contains(alone, "warning"));

    options.against = { "b" };
    const std::string both = SummaryText(games, GamesOf(second), options);
    CHECK(RowOf(both, "de_test crc 0000000a") == "de_test crc 0000000a 3 games against 3 change");
    CHECK(RowOf(both, "stays a round") == "stays a round 1.80 1.00 +0.80 +-0.48");
    CHECK(RowOf(both, "decisions a second") == "decisions a second 31.9 -");
    // As if one more had come off and one more had not: 6 of 8 and 25 of 32, so
    // 2 * sqrt(0.1875 / 6 + 0.1709 / 30) = 0.38.
    CHECK(RowOf(both, "jump began / landed") == "jump began / landed 6 / 83% 30 / 80% +3% +-38%");
    for (const char *warning : { "the sets differ: settings known against unknown",
             "the sets differ: graph 0000000d against unknown", "the sets differ: learned ways 3 against 0",
             "the sets differ: level of the log 2 against 1", "game0.log: speed unknown" }) {
        CHECK(Contains(both, std::string("warning: ") + warning + "\n"));
    }

    // With fewer than three games there is no telling how sure it is.
    const std::string few = SummaryText({ games[0], games[2] }, GamesOf(second), options);
    CHECK(RowOf(few, "stays a round") == "stays a round 2.00 1.00 +1.00");
}

void TestSummaryWarnings() {
    SummaryOptions options;
    options.logs = { "a" };
    const std::string full = RoundLine(100, 3190, "policy 100.0 s 1");
    const auto summaryOf = [&options](const std::vector<std::string> &texts, const std::vector<std::string> &against) {
        options.against = against;
        return SummaryText(GamesOf(texts), GamesOf(against), options);
    };
    const auto settings = [](const std::string &list) {
        return "bot_brain: settings de_test " + list + "\n";
    };
    const std::string plain = settings("log 2 pace 1") + full;
    CHECK(!Contains(summaryOf({ GameText(1, plain) }, { GameText(1, plain) }), "warning"));
    CHECK(Contains(summaryOf({ GameText(1, plain), GameText(1, settings("log 1 pace 0.8") + full) }, {}),
        "warning: games of one set differ: level of the log 1 and 2\n"
        "warning: games of one set differ: pace 0.8 and 1\n"));
    CHECK(Contains(summaryOf({ GameText(1, plain) }, { GameText(1, settings("log 2 pace 0.8") + full) }),
        "warning: the sets differ: pace 1 against 0.8\n"));
    CHECK(Contains(summaryOf({ GameText(1, plain + settings("log 2 pace 0.5")) }, {}),
        "warning: game0.log: settings changed during the game\n"));
    CHECK(Contains(summaryOf({ GameText(1, plain + "bot_brain: stuck de_test (0\nbot_brain: log full\n") }, {}),
        "warning: game0.log: 1 damaged lines left out\nwarning: game0.log: the log was full before the game ended\n"));
    const std::string versions = summaryOf({ GameText(1, plain) }, { GameText(1, plain, "crc 0000000b ways 0") });
    CHECK(Contains(versions, "warning: only one set has games of this version of de_test\n"));
    CHECK(Contains(versions, "warning: there are games of another version of de_test\n"));

    // Slowed games, told by their rate or by late stays, and without them.
    const std::vector<std::string> mixed = { GameText(1, plain),
        GameText(1, settings("log 2 pace 1") + RoundLine(100, 2500, "policy 100.0 s 1")),
        GameText(1, OldStays(15) + OldStays(5, "5.3")) };
    const std::string slowed = summaryOf(mixed, {});
    CHECK(Contains(slowed, "warning: game1.log: slowed, 25.0 decisions a second\n"));
    CHECK(Contains(slowed, "warning: game2.log: slowed, 25% of its stays were logged late\n"));
    CHECK(RowOf(slowed, "rounds") == "rounds 3" && !Contains(slowed, "game0.log"));
    options.noSlow = true;
    const std::string left = summaryOf(mixed, {});
    CHECK(RowOf(left, "rounds") == "rounds 1" && Contains(left, "game1.log: left out, slowed, 25.0"));
    options.noSlow = false;

    // Only the map asked for.
    options.map = "DE_TEST";
    CHECK(Contains(summaryOf({ GameText(1, plain) }, {}), "de_test crc"));
    options.map = "de_other";
    CHECK(summaryOf({ GameText(1, plain) }, {}) == "no games\n");
}

constexpr char ReportHead[] = "bbaudit 1 de_nuke 97408a07 128\n"
                              "kind\tverdict\tpeople\trecordings\tmoves\tfrom_x\tfrom_y\tfrom_z\tto_x\tto_y\tto_z\t"
                              "seconds\tgraph_seconds\n";

void TestReport() {
    const auto read = [](const std::string &text, std::vector<NavFinding> &findings) {
        std::string error;
        const bool success =
            ReadAuditReport(ScratchFile("nav_tool.tsv", text), "de_nuke", LogCrc, findings, error);
        CHECK(success == error.empty());
        return success;
    };
    const std::string head = ReportHead;
    const std::string first = "move\tlearned\t60\t58\t66\t632.5\t-1144.0\t-415.0\t700.0\t-1144.0\t-415.0\t0.68\tinf\n";
    const std::string second = "ladder\treported\t2\t2\t3\t0.0\t0.0\t0.0\t0.0\t0.0\t90.0\t2.10\t6.71\r\n";
    std::vector<NavFinding> findings;
    CHECK(read(head + first + second, findings));
    CHECK(findings.size() == 2);
    if (findings.size() == 2) {
        CHECK(findings[0].kind == "move" && findings[0].verdict == "learned");
        CHECK(findings[0].people == 60 && findings[0].recordings == 58 && findings[0].moves == 66);
        CHECK(SamePlace(findings[0].from, Vec3(632.5f, -1144.0f, -415.0f)));
        CHECK(findings[0].seconds == 0.68f && std::isinf(findings[0].graphSeconds));
        CHECK(findings[1].to.z == 90.0f && findings[1].graphSeconds == 6.71f);
    }

    // What the audit writes is what is read.
    CHECK(AuditReportText("de_nuke", LogCrc, 128, findings)
        == head + first + second.substr(0, second.size() - 2) + "\n");
    CHECK(read(head, findings) && findings.empty());
    const std::string columns = head.substr(head.find('\n') + 1);
    for (const std::string &text : { std::string(), first, "bbaudit 2 de_nuke 97408a07 128\n" + columns,
             "bbaudit 1 de_dust2 97408a07 128\n" + columns, "bbaudit 1 de_nuke 97408a08 128\n" + columns,
             "bbaudit 1 de_nuke 97408a07\n" + columns, "bbaudit 1 de_nuke 97408a07 128\n" + first,
             head + first.substr(0, first.size() - 5) + "\n", head + "move\tlearned\t-1" + first.substr(15),
             head + first.substr(0, first.size() - 1) + "\t1\n" }) {
        CHECK(!read(text, findings));
    }
}

// ---------------------------------------------------------------- the command

int Run(std::vector<std::string> arguments) {
    std::vector<char *> values;
    arguments.insert(arguments.begin(), "navtool");
    for (std::string &argument : arguments) {
        values.push_back(argument.data());
    }

    return RunNavTool(static_cast<int>(values.size()), values.data());
}

void TestCommand(const std::string &viewer) {
    const std::vector<std::uint8_t> bsp = Join(FaceLumps("floor", "crate", "func_wall"));
    std::uint32_t crc = 0;
    std::string error;
    CHECK(MapCrc(bsp.data(), bsp.size(), crc, error));
    const std::string map = "nav_tool_map";
    ScratchFile(map + ".bsp", std::string(bsp.begin(), bsp.end()));
    std::remove((g_scratch + "/" + map + ".nav").c_str());
    const std::string output = g_scratch + "/nav_tool_out.json";
    const std::string page = g_scratch + "/nav_tool_out.html";
    std::remove(output.c_str());
    std::remove(page.c_str());
    const auto fails = [&](const std::vector<std::string> &arguments) {
        const bool failed = Run(arguments) == 1;
        const bool left = Exists(output) || Exists(page);
        std::remove(output.c_str());
        std::remove(page.c_str());
        return failed && !left;
    };

    // Without a mesh there are no goals, but routes between given places.
    CHECK(Run({ "export", g_scratch, "Nav_Tool_Map", output, "--route", "-400 0 0", "400 -200 0", "--speed", "200" })
        == 0);
    Json document;
    CHECK(JsonReader(TextOf(output)).Read(document));
    char crcText[16];
    std::snprintf(crcText, sizeof(crcText), "%08x", static_cast<unsigned int>(crc));
    CHECK(document["crc"].text == crcText && document["ability"]["speed"].number == 200.0);
    CHECK(document["goals"].items.empty() && document["routes"].items.size() == 1);
    CHECK(document["groups"].items.size() == 2 && !document["areas"].items.empty());
    if (!document["routes"].items.empty()) {
        CHECK(document["routes"].items[0]["found"].boolean);
        CHECK(document["routes"].items[0]["name"].text == "-400 0 0 to 400 -200 0");
    }

    // Bots break what stands in their way.
    const std::vector<std::uint8_t> tunnels = TunnelMap();
    ScratchFile(map + ".bsp", std::string(tunnels.begin(), tunnels.end()));
    CHECK(Run({ "export", g_scratch, map, output, "--route", "100 -300 0", "460 -300 0" }) == 0);
    document = Json();
    CHECK(JsonReader(TextOf(output)).Read(document));
    CHECK(document["routes"].items.size() == 1 && document["routes"].items[0]["found"].boolean);

    // With a mesh, a route each way for every pair of goals. The page holds what
    // the JSON file does.
    Lumps lumps = Split(bsp);
    const std::string goals = "{\n\"classname\" \"info_bomb_target\"\n\"origin\" \"-300 0 36\"\n}\n"
                              "{\n\"classname\" \"info_player_deathmatch\"\n\"origin\" \"300 0 36\"\n}\n";
    lumps[LumpEntities].insert(lumps[LumpEntities].end() - 1, goals.begin(), goals.end());
    const std::vector<std::uint8_t> withGoals = Join(lumps);
    ScratchFile(map + ".bsp", std::string(withGoals.begin(), withGoals.end()));
    const std::vector<std::uint8_t> nav = NavFile(TestAreas, static_cast<std::uint32_t>(withGoals.size()));
    ScratchFile(map + ".nav", std::string(nav.begin(), nav.end()));
    const std::string log = ScratchFile("nav_tool.log", "bot_brain: map " + map + " crc " + crcText + " ways 0\n"
        "bot_brain: stuck " + map + " (0 100 0) pushing 5.0 s to (300 0 0)\n");
    std::string reportText = ReportHead;
    reportText.replace(reportText.find("de_nuke 97408a07"), std::string("de_nuke 97408a07").size(),
        map + " " + crcText);
    const std::string report = ScratchFile("nav_tool.tsv", reportText
        + "move\tlearned\t60\t58\t66\t0.0\t0.0\t0.0\t9.0\t0.0\t0.0\t0.68\tinf\n");
    const std::vector<std::string> common = { "--log", log, "--log", log, "--audit", report };
    std::vector<std::string> arguments = { "export", g_scratch, map, output };
    arguments.insert(arguments.end(), common.begin(), common.end());
    CHECK(Run(arguments) == 0);
    const std::string json = TextOf(output);
    document = Json();
    CHECK(JsonReader(json).Read(document));
    CHECK(document["goals"].items.size() == 3 && document["routes"].items.size() == 6);
    CHECK(document["findings"].items.size() == 1 && document["stuck"].items.size() == 1);
    CHECK(!document["stuck"].items.empty() && document["stuck"].items[0]["count"].number == 2.0);
    arguments[3] = page;
    arguments.insert(arguments.end(), { "--page", viewer });
    CHECK(Run(arguments) == 0);
    std::string html;
    CHECK(PutInPage(TextOf(viewer), json, html, error) && TextOf(page) == html);

    // The summary counts as many lines of each kind as the export.
    const std::string mapLog = " " + map + " (0 100 0) ";
    const std::string mixedLog = ScratchFile("nav_tool_mixed.log", "bot_brain: map " + map + " crc " + crcText
        + " ways 0\n" + Repeated("bot_brain: stuck" + mapLog + "pushing 5.0 s to (300 0 0)\n", 3)
        + Repeated("bot_brain: failed" + mapLog + "-> (9 9 9) jump time after 2.5 s enemy no\n", 4)
        + Repeated("bot_brain: landed" + mapLog + "-> (9 9 9) jump after 0.5 s enemy no\n", 5)
        + Repeated("bot_brain: blocked" + mapLog + "-> (9 9 9) strikes 2 for 40 s by func_door\n", 6)
        + "bot_brain: noway" + mapLog + "to (9 9 9) sent lead\n");
    CHECK(Run({ "export", g_scratch, map, output, "--log", mixedLog }) == 0);
    document = Json();
    CHECK(JsonReader(TextOf(output)).Read(document));
    std::map<std::string, int> counts;
    for (const Json &place : document["stuck"].items) {
        counts[place["kind"].text] += static_cast<int>(place["count"].number);
    }

    std::vector<NavGame> games;
    CHECK(ReadNavGames(mixedLog, games, error));
    SummaryOptions summary;
    summary.logs = { mixedLog };
    const std::string table = SummaryText(games, {}, summary);
    CHECK(counts.size() == PlaceKindCount && counts["stuck"] == 3 && counts["landed"] == 5);
    for (const auto &[kind, count] : counts) {
        CHECK(RowOf(table, "lines " + kind) == "lines " + kind + " " + std::to_string(count));
    }

    CHECK(Run({ "summary", mixedLog }) == 0);
    CHECK(Run({ "summary", mixedLog, "--against", mixedLog, "--no-slow", "--map", map }) == 0);
    CHECK(Run({ "summary" }) == 1 && Run({ "summary", mixedLog, "--against" }) == 1);
    CHECK(Run({ "summary", mixedLog, "--map" }) == 1 && Run({ "summary", mixedLog, "--colour" }) == 1);
    CHECK(Run({ "summary", report }) == 1 && Run({ "summary", mixedLog, g_scratch + "/no such file" }) == 1);
    std::remove(mixedLog.c_str());

    std::remove(output.c_str());
    std::remove(page.c_str());
    CHECK(fails({}));
    CHECK(fails({ "import" }));
    CHECK(fails({ "export", g_scratch, map }));
    CHECK(fails({ "export", g_scratch, "no_such_map", output }));
    CHECK(fails({ "export", g_scratch, map, page }));
    CHECK(fails({ "export", g_scratch, map, page, "--page", log }));
    CHECK(fails({ "export", g_scratch, map, output, "--log", g_scratch + "/no such file" }));
    CHECK(fails({ "export", g_scratch, map, output, "--log", report }));
    CHECK(fails({ "export", g_scratch, map, output, "--audit", log }));
    CHECK(fails({ "export", g_scratch, map, output, "--log" }));
    CHECK(fails({ "export", g_scratch, map, output, "--route", "0 0 0" }));
    CHECK(fails({ "export", g_scratch, map, output, "--route", "0 0 0", "0 0" }));
    CHECK(fails({ "export", g_scratch, map, output, "--route", "0 0 0", "0 0 nan" }));
    CHECK(fails({ "export", g_scratch, map, output, "--speed", "0" }));
    CHECK(fails({ "export", g_scratch, map, output, "--gravity", "800x" }));
    CHECK(fails({ "export", g_scratch, map, output, "--colour", "red" }));
    CHECK(fails({ "export", g_scratch, map, g_scratch + "/no such folder/out.json" }));

    // A mesh of another build of the map, and a map cut short.
    const std::vector<std::uint8_t> stale = NavFile(TestAreas);
    ScratchFile(map + ".nav", std::string(stale.begin(), stale.end()));
    CHECK(fails({ "export", g_scratch, map, output }));
    std::remove((g_scratch + "/" + map + ".nav").c_str());
    ScratchFile(map + ".bsp", std::string(bsp.begin(), bsp.end() - 1));
    CHECK(fails({ "export", g_scratch, map, output }));
    for (const std::string &name : { map + ".bsp", std::string("nav_tool.log"), std::string("nav_tool.tsv") }) {
        std::remove((g_scratch + "/" + name).c_str());
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: nav_tool_tests <scratch directory> <viewer.html>\n");
        return 2;
    }

    g_scratch = argv[1];
    TestFaces();
    TestRefusedFaces();
    TestDamagedFaces();
    TestJson();
    TestLaddersJson();
    TestWaysJson();
    TestMoversJson();
    TestTeleportJson();
    TestBreakablesJson();
    TestPage(argv[2]);
    TestLogLines();
    TestLogPlaces();
    TestLogTails();
    TestGames();
    TestSpeed();
    TestSummary();
    TestSummaryWarnings();
    TestReport();
    TestCommand(argv[2]);
    if (g_failures != 0) {
        std::fprintf(stderr, "%d navigation tool check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("navigation tool: all checks passed");
    return 0;
}
