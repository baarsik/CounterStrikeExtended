#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// Static route tables of a node graph, independent of the engine and of entities. The game library decides which links
// each hull and capability may use; this module numbers the nodes, finds the shortest paths and compresses them into
// the route bytes of a version 16 graph file.
namespace cse {
namespace navigation {
constexpr int RouteMaximumNodes = 1024;
constexpr int RouteHullCount = 4;
constexpr int RouteCapabilityCount = 2;
constexpr int RouteSetCount = RouteHullCount * RouteCapabilityCount;

struct RouteNode {
    int firstLink = 0;
    int linkCount = 0;
};

struct RouteLink {
    int source = 0;
    int destination = 0;
    float weight = 0.0f;
};

// Bit RouteSetIndex(hull, capability) is set when monsters with that hull and capability may use the link.
using RouteLinkMask = std::uint8_t;
static_assert(RouteSetCount <= 8 * sizeof(RouteLinkMask), "every route set needs a bit");

constexpr int RouteSetIndex(int hull, int capability) {
    return hull * RouteCapabilityCount + capability;
}

// The next node on a shortest path for every route set, source and destination. A destination that cannot be reached,
// and the source itself, lead to the source.
struct NextNodeTable {
    int nodeCount = 0;
    std::vector<std::int16_t> next;

    std::size_t Index(int set, int source, int destination) const {
        const auto count = static_cast<std::size_t>(nodeCount);
        return (static_cast<std::size_t>(set) * count + static_cast<std::size_t>(source)) * count
            + static_cast<std::size_t>(destination);
    }
};

struct CompressedRoutes {
    using NodeOffsets = std::array<std::array<std::int32_t, RouteCapabilityCount>, RouteHullCount>;
    std::vector<std::int8_t> bytes;
    std::vector<NodeOffsets> offsets; // where each node's rows start in the bytes
};

// Finds a new number for every node, indexed by its current number. Reverse Cuthill-McKee ordering keeps linked nodes
// close, so that the offsets to the next nodes fit in a signed byte. Returns false for an inconsistent graph.
bool OrderNodesForRoutes(const std::vector<RouteNode>& nodes, const std::vector<RouteLink>& links,
                         std::vector<int>& newNumbers);

// Returns false for an inconsistent graph, a weight that is negative or not finite, or a missing link mask.
bool ComputeNextNodes(const std::vector<RouteNode>& nodes, const std::vector<RouteLink>& links,
                      const std::vector<RouteLinkMask>& linkMasks, NextNodeTable& table);

// Returns false when a next node is too far from its source for a signed byte, even around the end of the node list.
bool CompressRoutes(const NextNodeTable& table, CompressedRoutes& routes);
} // namespace navigation
} // namespace cse
