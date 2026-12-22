// Checks the node numbering, the shortest paths and the route bytes against a plain search and a plain decoder.
#include "node_routes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>

namespace {
using namespace cse::navigation;

void Require(bool condition, const char *text) {
    if (!condition) {
        std::fprintf(stderr, "failed: %s\n", text);
        std::exit(1);
    }
}

struct Graph {
    std::vector<RouteNode> nodes;
    std::vector<RouteLink> links;
    std::vector<RouteLinkMask> masks;
};

struct Edge {
    RouteLink link;
    RouteLinkMask mask;
};

constexpr RouteLinkMask EveryRouteSet = 0xff;

Graph MakeGraph(int nodeCount, std::vector<Edge> edges) {
    std::stable_sort(edges.begin(), edges.end(),
                     [](const Edge &first, const Edge &second) { return first.link.source < second.link.source; });
    Graph graph;
    graph.nodes.resize(nodeCount);
    for (const Edge &edge : edges) {
        ++graph.nodes[edge.link.source].linkCount;
        graph.links.push_back(edge.link);
        graph.masks.push_back(edge.mask);
    }
    int first = 0;
    for (RouteNode &node : graph.nodes) {
        node.firstLink = first;
        first += node.linkCount;
    }
    return graph;
}

Graph Renumber(const Graph &graph, const std::vector<int> &numbers) {
    std::vector<Edge> edges;
    for (std::size_t index = 0; index < graph.links.size(); ++index) {
        const RouteLink &link = graph.links[index];
        edges.push_back({{numbers[link.source], numbers[link.destination], link.weight}, graph.masks[index]});
    }
    return MakeGraph(static_cast<int>(graph.nodes.size()), edges);
}

// Bellman-Ford distances from the source over the links of one route set.
std::vector<double> Distances(const Graph &graph, int set, int source) {
    std::vector<double> distances(graph.nodes.size(), std::numeric_limits<double>::infinity());
    distances[source] = 0.0;
    for (bool changed = true; changed;) {
        changed = false;
        for (std::size_t index = 0; index < graph.links.size(); ++index) {
            const RouteLink &link = graph.links[index];
            const double distance = distances[link.source] + link.weight;
            if ((graph.masks[index] >> set & 1) && distance < distances[link.destination]) {
                distances[link.destination] = distance;
                changed = true;
            }
        }
    }
    return distances;
}

// The same decoding as CGraph::NextNodeInRoute.
int Decode(const CompressedRoutes &routes, int hull, int capability, int source, int destination, int nodeCount) {
    std::size_t position = routes.offsets[source][hull][capability];
    int remaining = destination + 1;
    while (true) {
        Require(position < routes.bytes.size(), "a row ends early");
        const int phrase = routes.bytes[position++];
        const int length = phrase < 0 ? -phrase : phrase + 1;
        if (remaining <= length) {
            if (phrase < 0) {
                return destination;
            }
            const int next = source + routes.bytes[position];
            return next >= nodeCount ? next - nodeCount : next < 0 ? next + nodeCount : next;
        }
        remaining -= length;
        position += phrase < 0 ? 0 : 1;
    }
}

void CheckTable(const Graph &graph, const NextNodeTable &table) {
    const int nodeCount = static_cast<int>(graph.nodes.size());
    for (int set = 0; set < RouteSetCount; ++set) {
        std::vector<std::vector<double>> distances;
        for (int source = 0; source < nodeCount; ++source) {
            distances.push_back(Distances(graph, set, source));
        }
        for (int source = 0; source < nodeCount; ++source) {
            for (int destination = 0; destination < nodeCount; ++destination) {
                const int next = table.next[table.Index(set, source, destination)];
                if (source == destination || std::isinf(distances[source][destination])) {
                    Require(next == source, "an unreachable destination has a next node");
                    continue;
                }
                double step = std::numeric_limits<double>::infinity();
                const RouteNode &node = graph.nodes[source];
                for (int index = node.firstLink; index < node.firstLink + node.linkCount; ++index) {
                    if (graph.links[index].destination == next && (graph.masks[index] >> set & 1)) {
                        step = std::min(step, static_cast<double>(graph.links[index].weight));
                    }
                }
                const double through = step + distances[next][destination];
                Require(std::abs(through - distances[source][destination]) < 1e-3, "a route is not the shortest");
            }
        }
    }
}

void CheckRoutes(const NextNodeTable &table, const CompressedRoutes &routes) {
    for (int hull = 0; hull < RouteHullCount; ++hull) {
        for (int capability = 0; capability < RouteCapabilityCount; ++capability) {
            for (int source = 0; source < table.nodeCount; ++source) {
                for (int destination = 0; destination < table.nodeCount; ++destination) {
                    const int next = table.next[table.Index(RouteSetIndex(hull, capability), source, destination)];
                    Require(Decode(routes, hull, capability, source, destination, table.nodeCount) == next,
                            "the route bytes lead to another node");
                }
            }
        }
    }
}

void TestRandomGraphs() {
    constexpr int GraphCount = 60;
    constexpr int MaximumNodes = 40;
    std::mt19937 random(1);
    for (int count = 0; count < GraphCount; ++count) {
        const int nodeCount = 1 + static_cast<int>(random() % MaximumNodes);
        std::vector<Edge> edges;
        for (int edge = 0; edge < nodeCount * 3; ++edge) {
            const int source = static_cast<int>(random() % nodeCount);
            const int destination = static_cast<int>(random() % nodeCount);
            const float weight = static_cast<float>(random() % 1000) / 4.0f;
            edges.push_back({{source, destination, weight}, static_cast<RouteLinkMask>(random())});
        }
        const Graph graph = MakeGraph(nodeCount, edges);
        std::vector<int> numbers;
        Require(OrderNodesForRoutes(graph.nodes, graph.links, numbers), "a valid graph is refused");
        std::vector<int> sorted = numbers;
        std::sort(sorted.begin(), sorted.end());
        for (int number = 0; number < nodeCount; ++number) {
            Require(sorted[number] == number, "the new numbers are not a permutation");
        }
        for (const Graph &tested : {graph, Renumber(graph, numbers)}) {
            NextNodeTable table;
            CompressedRoutes routes;
            Require(ComputeNextNodes(tested.nodes, tested.links, tested.masks, table), "a valid graph is refused");
            CheckTable(tested, table);
            Require(CompressRoutes(table, routes), "routes of a small graph do not fit");
            CheckRoutes(table, routes);
        }
    }
}

// A corridor whose nodes a mapper placed in random order, with the most nodes a graph can have.
void TestLargestGraph() {
    std::vector<int> places(RouteMaximumNodes);
    for (int index = 0; index < RouteMaximumNodes; ++index) {
        places[index] = index;
    }
    std::shuffle(places.begin(), places.end(), std::mt19937(2));
    std::vector<Edge> edges;
    for (int index = 0; index + 1 < RouteMaximumNodes; ++index) {
        edges.push_back({{places[index], places[index + 1], 10.0f}, EveryRouteSet});
        edges.push_back({{places[index + 1], places[index], 10.0f}, EveryRouteSet});
    }
    const Graph graph = MakeGraph(RouteMaximumNodes, edges);
    NextNodeTable table;
    CompressedRoutes routes;
    Require(ComputeNextNodes(graph.nodes, graph.links, graph.masks, table), "the largest graph is refused");
    Require(!CompressRoutes(table, routes), "a next node beyond a signed byte was stored");

    std::vector<int> numbers;
    Require(OrderNodesForRoutes(graph.nodes, graph.links, numbers), "the largest graph is not numbered");
    const Graph ordered = Renumber(graph, numbers);
    Require(ComputeNextNodes(ordered.nodes, ordered.links, ordered.masks, table), "the numbered graph is refused");
    Require(CompressRoutes(table, routes), "the routes of a numbered corridor do not fit");
    CheckRoutes(table, routes);
}

void TestInvalidGraphs() {
    NextNodeTable table;
    std::vector<int> numbers;
    const Graph valid = MakeGraph(2, {{{0, 1, 1.0f}, EveryRouteSet}});
    Graph graph = valid;
    graph.links[0].destination = 2;
    Require(!OrderNodesForRoutes(graph.nodes, graph.links, numbers), "a link to a missing node is accepted");
    graph = valid;
    graph.nodes[1] = {0, 1};
    Require(!ComputeNextNodes(graph.nodes, graph.links, graph.masks, table), "a link with two owners is accepted");
    graph = valid;
    graph.nodes[0].linkCount = std::numeric_limits<int>::max();
    Require(!ComputeNextNodes(graph.nodes, graph.links, graph.masks, table), "links beyond the pool are accepted");
    for (const float weight : {-1.0f, std::numeric_limits<float>::infinity(), std::nanf("")}) {
        graph = valid;
        graph.links[0].weight = weight;
        Require(!ComputeNextNodes(graph.nodes, graph.links, graph.masks, table), "an invalid weight is accepted");
    }
    graph = valid;
    graph.masks.clear();
    Require(!ComputeNextNodes(graph.nodes, graph.links, graph.masks, table), "missing link masks are accepted");
    Require(!OrderNodesForRoutes({}, {}, numbers), "an empty graph is accepted");
    Require(!OrderNodesForRoutes(std::vector<RouteNode>(RouteMaximumNodes + 1), {}, numbers),
            "too many nodes are accepted");
}
} // namespace

int main() {
    TestRandomGraphs();
    TestLargestGraph();
    TestInvalidGraphs();
    std::puts("node routes passed");
    return 0;
}
