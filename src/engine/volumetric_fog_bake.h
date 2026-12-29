#pragma once

// What volumetric fog knows about a map: where its sun stands, how much of the sun and of the sky reaches each place.
// Worked out once per map on threads of its own, from a copy of the map. It knows nothing about the engine or a
// graphics API.

#include "cse_fog.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace cse {
namespace volfog {

// Contents of a leaf, as in the map file. Everything else is open: air, water and the like.
constexpr int SolidContents = -2;
constexpr int SkyContents = -6;

struct Sun {
    bool usable = false;
    float direction[3] = {}; // Points to the sun and has length 1.
    float warmth = 1.0f;     // From -1, a blue sun, to 1, a yellow one.
};

struct MapNode {
    float normal[3];
    float distance;
    int children[2]; // In front of the plane and behind it. A negative child is a leaf's contents.
};

// A model of the map that stands still and blocks the sun.
struct BrushEntity {
    int headNode;
    float origin[3];
    float mins[3]; // Of the model, without the origin.
    float maxs[3];
};

struct MapCopy {
    std::vector<MapNode> nodes; // Of the world and of the brushes.
    int headNode = 0;
    std::vector<BrushEntity> brushes;
    float mins[3] = {}; // Around all open leaves of the world.
    float maxs[3] = {};
    std::vector<float> skyTriangles; // Handed on unchanged.
    std::string entities;
};

// Values from 0 to 255 for cubes with the given edge. x changes fastest, then y, then z.
struct Grid {
    int size[3] = {};
    float origin[3] = {}; // Corner of the first cube.
    float cell = 0.0f;
    std::vector<std::uint8_t> values;
};

struct FogMap {
    Sun sun;
    Grid sunGrid; // Share of a cube that the sun reaches. A single cube with 0 without a usable sun.
    Grid skyGrid; // Share of the sky that is seen from the middle of a cube.
    std::vector<float> skyTriangles;
};

// From the entity text of the map, or from the angle of the fog.
Sun ReadSun(std::string_view entities, const cse::fog::Fog& fog);

// An entity whose model blocks the sun: solid, never moving, drawn without transparency. Doors do not count.
struct StaticBrush {
    int model; // 1 is the first one after the world.
    float origin[3];
};
std::vector<StaticBrush> ReadStaticBrushes(std::string_view entities);

// One thread is left to the game.
unsigned BakeThreadCount(unsigned hardwareThreads);

// Nodes and brushes that one bake may look at, about seven times as many as for the largest stock map with cubes of 16
// units. A map can be built so that the work never seems to end, and free fog waits for it.
constexpr std::uint64_t MostBakeSteps = 20000000000;

class FogBake {
public:
    // Starts at once and returns. 0 threads: BakeThreadCount decides. The sun grid gets larger cubes than asked for if
    // it would not fit into a texture.
    FogBake(MapCopy map, const cse::fog::Fog& fog, float sunCell, unsigned threads,
        std::uint64_t mostSteps = MostBakeSteps);
    // Cancels and joins.
    ~FogBake();
    FogBake(const FogBake&) = delete;
    FogBake& operator=(const FogBake&) = delete;

    std::shared_ptr<const FogMap> Result() const; // Null until ready.
    std::shared_ptr<const FogMap> Wait();         // Null after a failure.
    bool Failed() const;                          // Broken map data, too much work, no memory or no thread.

private:
    void Run();
    void Finish(std::shared_ptr<const FogMap> made);

    MapCopy map;
    const cse::fog::Fog fog;
    const float sunCell;
    const unsigned threads;
    const std::uint64_t mostSteps;
    std::atomic<bool> cancelled{false};
    mutable std::mutex mutex;
    std::condition_variable finishedSignal;
    bool finished = false;
    std::shared_ptr<const FogMap> result;
    std::thread worker;
};

} // namespace volfog
} // namespace cse
