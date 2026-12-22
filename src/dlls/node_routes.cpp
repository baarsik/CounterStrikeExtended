#include "node_routes.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <queue>
#include <utility>

namespace cse {
namespace navigation {
namespace {
// Phrase counts and offsets to the next node are signed bytes in the graph file.
constexpr int MaximumPhraseCount = std::numeric_limits<std::int8_t>::max();
constexpr int MinimumNodeOffset = std::numeric_limits<std::int8_t>::min();
constexpr int MaximumNodeOffset = std::numeric_limits<std::int8_t>::max();
constexpr int NoNode = -1;
constexpr int NoRouteSet = -1;
constexpr int UnreachedDepth = -1;

using NeighborLists = std::vector<std::vector<int>>;

// Every link must belong to the link interval of exactly one node, its source.
bool IsConsistentGraph(const std::vector<RouteNode>& nodes, const std::vector<RouteLink>& links) {
    if (nodes.empty() || nodes.size() > static_cast<std::size_t>(RouteMaximumNodes)) {
        return false;
    }
    const int nodeCount = static_cast<int>(nodes.size());
    std::vector<bool> owned(links.size(), false);
    for (int node = 0; node < nodeCount; ++node) {
        const RouteNode& from = nodes[node];
        if (from.firstLink < 0 || from.linkCount < 0
            || static_cast<std::size_t>(from.firstLink) + static_cast<std::size_t>(from.linkCount) > links.size()) {
            return false;
        }
        for (int offset = 0; offset < from.linkCount; ++offset) {
            const int index = from.firstLink + offset;
            const RouteLink& link = links[index];
            if (owned[index] || link.source != node || link.destination < 0 || link.destination >= nodeCount) {
                return false;
            }
            owned[index] = true;
        }
    }
    return std::find(owned.begin(), owned.end(), false) == owned.end();
}

NeighborLists UndirectedNeighbors(std::size_t nodeCount, const std::vector<RouteLink>& links) {
    NeighborLists neighbors(nodeCount);
    for (const RouteLink& link : links) {
        if (link.source != link.destination) {
            neighbors[link.source].push_back(link.destination);
            neighbors[link.destination].push_back(link.source);
        }
    }
    for (std::vector<int>& list : neighbors) {
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    }
    return neighbors;
}

std::vector<int> BreadthFirstDepths(int start, const NeighborLists& neighbors) {
    std::vector<int> depths(neighbors.size(), UnreachedDepth);
    std::vector<int> visited{start};
    depths[start] = 0;
    for (std::size_t index = 0; index < visited.size(); ++index) {
        const int node = visited[index];
        for (const int neighbor : neighbors[node]) {
            if (depths[neighbor] == UnreachedDepth) {
                depths[neighbor] = depths[node] + 1;
                visited.push_back(neighbor);
            }
        }
    }
    return depths;
}

// The deepest node with the fewest neighbors, the lowest number first.
int DeepestNode(const std::vector<int>& depths, const NeighborLists& neighbors) {
    const int depth = *std::max_element(depths.begin(), depths.end());
    int best = NoNode;
    for (int node = 0; node < static_cast<int>(depths.size()); ++node) {
        if (depths[node] == depth && (best == NoNode || neighbors[node].size() < neighbors[best].size())) {
            best = node;
        }
    }
    return best;
}

// Moves to a far node until the depth of the component stops growing (George and Liu).
int PeripheralNode(int start, const NeighborLists& neighbors) {
    int node = start;
    std::vector<int> depths = BreadthFirstDepths(node, neighbors);
    int depth = *std::max_element(depths.begin(), depths.end());
    while (true) {
        const int candidate = DeepestNode(depths, neighbors);
        std::vector<int> candidateDepths = BreadthFirstDepths(candidate, neighbors);
        const int candidateDepth = *std::max_element(candidateDepths.begin(), candidateDepths.end());
        if (candidateDepth <= depth) {
            return node;
        }
        node = candidate;
        depths = std::move(candidateDepths);
        depth = candidateDepth;
    }
}

// Appends the start's component breadth first, visiting the neighbors with the fewest links first.
void AppendComponent(int start, const NeighborLists& neighbors, std::vector<bool>& placed, std::vector<int>& order) {
    const auto hasFewerNeighbors = [&neighbors](int first, int second) {
        if (neighbors[first].size() != neighbors[second].size()) {
            return neighbors[first].size() < neighbors[second].size();
        }
        return first < second;
    };

    std::size_t position = order.size();
    order.push_back(start);
    placed[start] = true;
    std::vector<int> unplaced;
    for (; position < order.size(); ++position) {
        unplaced.clear();
        for (const int neighbor : neighbors[order[position]]) {
            if (!placed[neighbor]) {
                placed[neighbor] = true;
                unplaced.push_back(neighbor);
            }
        }
        std::sort(unplaced.begin(), unplaced.end(), hasFewerNeighbors);
        order.insert(order.end(), unplaced.begin(), unplaced.end());
    }
}

// Dijkstra's search over the links of one route set, recording the first node on the way to every other node.
class FirstNodeSearch {
public:
    FirstNodeSearch(const std::vector<RouteNode>& nodes, const std::vector<RouteLink>& links,
                    const std::vector<RouteLinkMask>& linkMasks)
        : m_nodes(nodes), m_links(links), m_linkMasks(linkMasks), m_distances(nodes.size()), m_done(nodes.size()) {
    }

    void Run(int set, int source, std::int16_t* firstNodes) {
        std::fill(m_distances.begin(), m_distances.end(), std::numeric_limits<double>::infinity());
        std::fill(m_done.begin(), m_done.end(), false);
        std::fill(firstNodes, firstNodes + m_nodes.size(), static_cast<std::int16_t>(source));
        m_distances[source] = 0.0;
        m_queue.push({0.0, source});
        while (!m_queue.empty()) {
            const int node = m_queue.top().second;
            m_queue.pop();
            // A node is queued again each time its distance shrinks, and only its first entry counts.
            if (!m_done[node]) {
                m_done[node] = true;
                VisitLinks(set, source, node, firstNodes);
            }
        }
    }

private:
    // Sums of finite float weights may not be finite as floats.
    using Entry = std::pair<double, int>;

    void VisitLinks(int set, int source, int node, std::int16_t* firstNodes) {
        const RouteNode& from = m_nodes[node];
        for (int offset = 0; offset < from.linkCount; ++offset) {
            const int index = from.firstLink + offset;
            const int destination = m_links[index].destination;
            const double distance = m_distances[node] + static_cast<double>(m_links[index].weight);
            const bool usable = ((m_linkMasks[index] >> set) & 1) != 0;
            if (usable && distance < m_distances[destination]) {
                m_distances[destination] = distance;
                firstNodes[destination] = node == source ? static_cast<std::int16_t>(destination) : firstNodes[node];
                m_queue.push({distance, destination});
            }
        }
    }

    const std::vector<RouteNode>& m_nodes;
    const std::vector<RouteLink>& m_links;
    const std::vector<RouteLinkMask>& m_linkMasks;
    std::vector<double> m_distances;
    std::vector<bool> m_done;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> m_queue;
};

// Route sets that may use the same links have the same table; often both capabilities of a hull do.
int EquivalentRouteSet(int set, const std::vector<RouteLinkMask>& linkMasks) {
    for (int earlier = 0; earlier < set; ++earlier) {
        const auto hasSameUse = [earlier, set](RouteLinkMask mask) {
            return ((mask >> earlier) & 1) == ((mask >> set) & 1);
        };
        if (std::all_of(linkMasks.begin(), linkMasks.end(), hasSameUse)) {
            return earlier;
        }
    }
    return NoRouteSet;
}

// CGraph::NextNodeInRoute wraps an offset around the node count.
bool AppendNodeOffset(int next, int source, int nodeCount, std::vector<std::int8_t>& row) {
    for (const int offset : {next - source, next - source + nodeCount, next - source - nodeCount}) {
        if (offset >= MinimumNodeOffset && offset <= MaximumNodeOffset) {
            row.push_back(static_cast<std::int8_t>(offset));
            return true;
        }
    }
    return false;
}

// Writes the phrases that CGraph::NextNodeInRoute reads: a negative count of destinations that are their own next node,
// or one less than the count of destinations that share a next node, followed by the offset to that node.
bool CompressRow(const std::int16_t* next, int nodeCount, int source, std::vector<std::int8_t>& row) {
    row.clear();
    int destination = 0;
    while (destination < nodeCount) {
        int sequence = 0;
        while (destination + sequence < nodeCount && sequence < MaximumPhraseCount
               && next[destination + sequence] == destination + sequence) {
            ++sequence;
        }
        int repeats = 1;
        while (destination + repeats < nodeCount && repeats < MaximumPhraseCount
               && next[destination + repeats] == next[destination]) {
            ++repeats;
        }
        // A single destination of a sequence costs less as part of the repeats that follow it.
        if (sequence > 1 || (sequence == 1 && repeats == 1)) {
            row.push_back(static_cast<std::int8_t>(-sequence));
            destination += sequence;
            continue;
        }
        row.push_back(static_cast<std::int8_t>(repeats - 1));
        if (!AppendNodeOffset(next[destination], source, nodeCount, row)) {
            return false;
        }
        destination += repeats;
    }
    return true;
}
} // namespace

bool OrderNodesForRoutes(const std::vector<RouteNode>& nodes, const std::vector<RouteLink>& links,
                         std::vector<int>& newNumbers) {
    if (!IsConsistentGraph(nodes, links)) {
        return false;
    }
    const NeighborLists neighbors = UndirectedNeighbors(nodes.size(), links);
    std::vector<bool> placed(nodes.size(), false);
    std::vector<int> order;
    order.reserve(nodes.size());
    for (int node = 0; node < static_cast<int>(nodes.size()); ++node) {
        if (!placed[node]) {
            AppendComponent(PeripheralNode(node, neighbors), neighbors, placed, order);
        }
    }

    newNumbers.resize(nodes.size());
    const int last = static_cast<int>(order.size()) - 1;
    for (int position = 0; position <= last; ++position) {
        newNumbers[order[position]] = last - position;
    }
    return true;
}

bool ComputeNextNodes(const std::vector<RouteNode>& nodes, const std::vector<RouteLink>& links,
                      const std::vector<RouteLinkMask>& linkMasks, NextNodeTable& table) {
    const auto hasInvalidWeight = [](const RouteLink& link) {
        return !std::isfinite(link.weight) || link.weight < 0.0f;
    };
    if (!IsConsistentGraph(nodes, links) || linkMasks.size() != links.size()
        || std::any_of(links.begin(), links.end(), hasInvalidWeight)) {
        return false;
    }

    table.nodeCount = static_cast<int>(nodes.size());
    const std::size_t setSize = nodes.size() * nodes.size();
    table.next.assign(static_cast<std::size_t>(RouteSetCount) * setSize, 0);
    FirstNodeSearch search(nodes, links, linkMasks);
    for (int set = 0; set < RouteSetCount; ++set) {
        const int equivalent = EquivalentRouteSet(set, linkMasks);
        if (equivalent != NoRouteSet) {
            const std::int16_t* const computed = &table.next[table.Index(equivalent, 0, 0)];
            std::copy(computed, computed + setSize, &table.next[table.Index(set, 0, 0)]);
            continue;
        }
        for (int source = 0; source < table.nodeCount; ++source) {
            search.Run(set, source, &table.next[table.Index(set, source, 0)]);
        }
    }
    return true;
}

bool CompressRoutes(const NextNodeTable& table, CompressedRoutes& routes) {
    routes.bytes.clear();
    routes.offsets.assign(static_cast<std::size_t>(table.nodeCount), {});
    std::vector<std::int8_t> row;
    for (int hull = 0; hull < RouteHullCount; ++hull) {
        for (int capability = 0; capability < RouteCapabilityCount; ++capability) {
            const int set = RouteSetIndex(hull, capability);
            for (int source = 0; source < table.nodeCount; ++source) {
                if (!CompressRow(&table.next[table.Index(set, source, 0)], table.nodeCount, source, row)) {
                    return false;
                }
                // Rows share equal bytes that are already stored.
                const auto found = std::search(routes.bytes.begin(), routes.bytes.end(), row.begin(), row.end());
                routes.offsets[source][hull][capability] =
                    static_cast<std::int32_t>(std::distance(routes.bytes.begin(), found));
                if (found == routes.bytes.end()) {
                    routes.bytes.insert(routes.bytes.end(), row.begin(), row.end());
                }
            }
        }
    }
    return true;
}
} // namespace navigation
} // namespace cse
