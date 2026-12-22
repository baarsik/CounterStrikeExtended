// Loads small maps through the production loader, intact and damaged, and asks the questions the director asks.
#include "harness.h"

#include "HLTV/Core/BSPModel.h"

#include <cstdio>
#include <iostream>
#include <random>

namespace {
constexpr int LumpCount = 15;
constexpr int PlaneLump = 1;
constexpr int VisibilityLump = 4;
constexpr int NodeLump = 5;
constexpr int LeafLump = 10;
constexpr int ModelLump = 14;
constexpr int HeaderBytes = 4 + LumpCount * 8;
constexpr int ContentsEmpty = -1;
constexpr int ContentsSolid = -2;
constexpr int NoVisibility = -1;

struct Node {
    int plane;
    int front;
    int back;
};

struct Leaf {
    int contents;
    int visibility;
};

// Four leafs along the x axis: 1 is x > 0, 2 is -100 < x < 0 and 3 is x < -100. Leaf 1 sees itself, 2 sees 1 and 2.
struct Map {
    int version = 30;
    std::vector<float> planes = {0.0f, -100.0f};
    std::vector<Node> nodes = {{0, ~1, 1}, {1, ~2, ~3}};
    std::vector<Leaf> leafs = {
        {ContentsSolid, NoVisibility}, {ContentsEmpty, 0}, {ContentsEmpty, 1}, {ContentsEmpty, 2}};
    Bytes visibility = {0x01, 0x03, 0x00, 0x01};
    int visibleLeafs = 3;
    int headNode = 0;
    bool hasModel = true;

    Bytes Build() const {
        Writer lumps[LumpCount];
        for (const float distance : planes) {
            lumps[PlaneLump].Float(1.0f).Float(0.0f).Float(0.0f).Float(distance).Long(0);
        }
        lumps[VisibilityLump].Raw(visibility);
        for (const Node& node : nodes) {
            lumps[NodeLump].Long(static_cast<std::uint32_t>(node.plane)).Short(node.front).Short(node.back).Fill(16, 0);
        }
        for (const Leaf& leaf : leafs) {
            lumps[LeafLump].Long(static_cast<std::uint32_t>(leaf.contents));
            lumps[LeafLump].Long(static_cast<std::uint32_t>(leaf.visibility)).Fill(20, 0);
        }
        if (hasModel) {
            lumps[ModelLump].Fill(36, 0).Long(static_cast<std::uint32_t>(headNode)).Fill(12, 0);
            lumps[ModelLump].Long(static_cast<std::uint32_t>(visibleLeafs)).Long(0).Long(0);
        }

        Writer file;
        file.Long(static_cast<std::uint32_t>(version));
        std::uint32_t offset = HeaderBytes;
        for (const Writer& lump : lumps) {
            file.Long(offset).Long(static_cast<std::uint32_t>(lump.bytes.size()));
            offset += static_cast<std::uint32_t>(lump.bytes.size());
        }
        for (const Writer& lump : lumps) {
            file.Raw(lump.bytes);
        }
        return file.bytes;
    }
};

class MapSession {
public:
    TestSystem system;
    BSPModel model;

    explicit MapSession(const Bytes& file) {
        model.Init(&system);
        system.fileSystem.files["maps/test.bsp"] = file;
        loaded = model.Load("maps/test.bsp", true);
        Require(loaded == model.IsValid(), "A map that failed to load counts as loaded");
        Require(system.fatalErrors == 0, "A bad map stopped the whole program: " + system.printed);
    }
    ~MapSession() { model.Clear(); }

    bool Sees(float from, float to) {
        float start[3] = {from, 0.0f, 0.0f};
        float end[3] = {to, 0.0f, 0.0f};
        model.SetPVS(start);
        return model.InPVS(end);
    }
    // Every query a director can make; the answers do not matter for a damaged map.
    void Use() {
        for (const float position : {50.0f, -50.0f, -500.0f}) {
            Sees(position, 50.0f);
            Sees(position, -500.0f);
            float point[3] = {position, 0.0f, 0.0f};
            float end[3] = {-position, 0.0f, 0.0f};
            float impact[3];
            if (model.IsValid()) {
                model.TruePointContents(point);
                model.TraceLine(point, end, impact);
            }
        }
    }

    bool loaded;
};

void RequireRefused(const Map& map, const char* what) {
    MapSession session(map.Build());
    Require(!session.loaded, std::string(what) + " was accepted");
    session.Use();
}

void TestValid() {
    MapSession session(Map().Build());
    Require(session.loaded, "A valid map was refused: " + session.system.printed);
    Require(session.Sees(50.0f, 50.0f), "Leaf 1 does not see itself");
    Require(!session.Sees(50.0f, -60.0f), "Leaf 1 sees leaf 2");
    Require(session.Sees(-50.0f, 50.0f) && session.Sees(-50.0f, -60.0f), "Leaf 2 does not see leafs 1 and 2");
    float point[3] = {50.0f, 0.0f, 0.0f};
    Require(session.model.TruePointContents(point) == ContentsEmpty, "Contents changed");
    session.Use();

    Map withoutModels;
    withoutModels.hasModel = false;
    Require(MapSession(withoutModels.Build()).loaded, "A map without submodels was refused");

    // Leafs without stored visibility see everything.
    Map open;
    open.leafs[1].visibility = NoVisibility;
    MapSession unlimited(open.Build());
    Require(unlimited.loaded && unlimited.Sees(50.0f, -60.0f), "A leaf without visibility is blind");
}

void TestTruncated() {
    const Bytes good = Map().Build();
    for (std::size_t length = 0; length < good.size(); ++length) {
        Bytes cut = good;
        cut.resize(length);
        MapSession session(cut);
        Require(!session.loaded, "A map cut at " + std::to_string(length) + " was accepted");
        session.Use();
    }
}

void TestCorrupt() {
    constexpr int Rounds = 30000;
    std::mt19937 random(99);
    const Bytes good = Map().Build();
    for (int round = 0; round < Rounds; ++round) {
        Bytes bad = good;
        const int changes = 1 + static_cast<int>(random() % 3);
        for (int i = 0; i < changes; ++i) {
            bad[4 + random() % (bad.size() - 4)] = static_cast<unsigned char>(random());
        }
        MapSession(bad).Use();
    }
}

void TestGraph() {
    Map child;
    child.nodes[1].back = 2;
    RequireRefused(child, "A child after the nodes");
    child.nodes[1].back = ~4;
    RequireRefused(child, "A child after the leafs");
    Map self;
    self.nodes[1].back = 1;
    RequireRefused(self, "A node that contains itself");
    Map ring;
    ring.nodes = {{0, ~1, ~2}, {1, 2, ~2}, {1, 1, ~3}};
    RequireRefused(ring, "A separate ring of nodes");
    Map shared;
    shared.nodes[0].front = 1;
    RequireRefused(shared, "A node with two parents");
    Map plane;
    plane.nodes[1].plane = 2;
    RequireRefused(plane, "A plane after the planes");
    plane.nodes[1].plane = -1;
    RequireRefused(plane, "A negative plane");
    Map contents;
    contents.leafs[2].contents = 0;
    RequireRefused(contents, "A leaf that looks like a node");
    contents.leafs[2].contents = -65536;
    RequireRefused(contents, "Contents that do not fit a hull");
    Map head;
    head.headNode = 2;
    RequireRefused(head, "A world after the nodes");
    Map empty;
    empty.nodes.clear();
    RequireRefused(empty, "A map without nodes");

    // A chain of nodes would recurse once per node.
    Map deep;
    deep.nodes.clear();
    for (int i = 0; i < 32767; ++i) {
        deep.nodes.push_back({0, ~1, i + 1});
    }
    deep.nodes.back().back = ~2;
    RequireRefused(deep, "A chain of nodes");
    deep.nodes.resize(1000);
    deep.nodes.back().back = ~2;
    MapSession session(deep.Build());
    Require(session.loaded, "A deep but usable map was refused");
    session.Use();
}

void TestVisibility() {
    Map count;
    count.visibleLeafs = 5;
    RequireRefused(count, "More visible leafs than leafs");
    count.visibleLeafs = -1;
    RequireRefused(count, "A negative leaf count");
    Map tooMany;
    tooMany.leafs.resize(16387, {ContentsEmpty, NoVisibility});
    tooMany.visibleLeafs = 16385;
    RequireRefused(tooMany, "More visible leafs than the engine loads");
    tooMany.visibleLeafs = 16384;
    MapSession largest(tooMany.Build());
    Require(largest.loaded, "The largest visible leaf count was refused");
    largest.Use();

    // Rows outside the lump, or without an end, count as missing; the rest of the map stays usable.
    for (const int offset : {4, 1000000, -2}) {
        Map outside;
        outside.leafs[1].visibility = offset;
        MapSession session(outside.Build());
        Require(session.loaded && session.Sees(50.0f, -60.0f), "A row outside the lump was used");
        Require(session.Sees(-50.0f, 50.0f), "A good row was lost");
    }
    Map open;
    open.visibility = {0x01, 0x03, 0x00};
    MapSession session(open.Build());
    Require(session.loaded, "A row without an end failed the map");
    session.Use();
    Map endless;
    endless.visibility = {0x01, 0x03, 0x00, 0x00, 0x00, 0x00};
    MapSession zeros(endless.Build());
    zeros.Use();
}

void TestOtherFormat() {
    // A server names the level, so any local file can end up here.
    for (const char* ident : {"IDSP", "IDST", "IDPO", "WAD3"}) {
        Bytes file(4096, 0);
        std::memcpy(file.data(), ident, 4);
        MapSession session(file);
        Require(!session.loaded, std::string(ident) + " counts as a map");
        session.Use();
    }
    Map version;
    version.version = 29;
    RequireRefused(version, "Another map version");
}
} // namespace

extern const Scenario mapScenarios[] = {
    {"map-valid", TestValid},
    {"map-truncated", TestTruncated},
    {"map-corrupt", TestCorrupt},
    {"map-graph", TestGraph},
    {"map-visibility", TestVisibility},
    {"map-other-format", TestOtherFormat},
    {nullptr, nullptr},
};

// Prints one line per map: whether it loads, and a hash of the visibility between points spread over it.
int LoadMapFiles(int count, char** names) {
    constexpr int Points = 60;
    static constexpr float Extent = 3000.0f;
    for (int index = 0; index < count; ++index) {
        TestSystem system;
        system.fileSystem.allowDisk = true;
        BSPModel model;
        model.Init(&system);
        const bool loaded = model.Load(names[index], true);
        std::uint32_t hash = 2166136261u;
        if (loaded) {
            std::mt19937 random(1);
            const auto coordinate = [&random]() {
                return static_cast<float>(random()) / 4294967296.0f * 2.0f * Extent - Extent;
            };
            for (int from = 0; from < Points; ++from) {
                float start[3] = {coordinate(), coordinate(), coordinate() / 4.0f};
                model.SetPVS(start);
                hash = (hash ^ static_cast<std::uint32_t>(model.TruePointContents(start))) * 16777619u;
                for (int to = 0; to < Points; ++to) {
                    float end[3] = {coordinate(), coordinate(), coordinate() / 4.0f};
                    hash = (hash ^ (model.InPVS(end) ? 1u : 0u)) * 16777619u;
                }
            }
        }
        std::printf("%s %d %08x%s%s\n", names[index], loaded ? 1 : 0, hash, loaded ? "" : " ",
            loaded ? "" : system.printed.c_str());
        model.Clear();
    }
    return 0;
}
