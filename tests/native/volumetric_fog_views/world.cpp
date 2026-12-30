#include "world.h"

#include <algorithm>
#include <cstddef>

namespace fog_views {
namespace {

constexpr int kAxes = 3;
// Farther out than any box of a test.
constexpr float kFarAway = 90000.0f;

glpoly_t* AddPolygon(World& world, const std::vector<std::vector<float>>& vertices, glpoly_t* next) {
    // The structure ends with a list of four vertices, and larger polygons use more memory.
    const std::size_t bytes = sizeof(glpoly_t) + vertices.size() * sizeof(float) * VERTEXSIZE;
    static_assert(alignof(glpoly_t) <= alignof(std::max_align_t), "new aligns the polygon");
    world.polygons.emplace_back(bytes / sizeof(float) + 1, 0.0f);
    // The vector keeps its memory when the list of polygons grows.
    auto* const polygon = reinterpret_cast<glpoly_t*>(world.polygons.back().data());
    polygon->next = next;
    polygon->numverts = static_cast<int>(vertices.size());
    float* target = polygon->verts[0];
    for (const std::vector<float>& vertex : vertices) {
        std::copy(vertex.begin(), vertex.end(), target);
        target += VERTEXSIZE;
    }
    return polygon;
}

} // namespace

std::unique_ptr<World> MakeWorld(const cse::volfog::MapCopy& map, const std::string& entityText) {
    auto world = std::make_unique<World>();
    world->entities = entityText;
    world->planes.resize(map.nodes.size());
    world->nodes.resize(map.nodes.size());
    // Leaf 0 is the solid one, and every other leaf has one place in the tree.
    world->leafs.reserve(map.nodes.size() * 2 + 1);
    world->leafs.push_back({});
    world->leafs[0].contents = cse::volfog::SolidContents;
    std::fill_n(world->leafs[0].minmaxs, kAxes, -kFarAway);
    std::fill_n(world->leafs[0].minmaxs + kAxes, kAxes, kFarAway);
    const auto leafOf = [&world, &map](int contents) {
        if (contents == cse::volfog::SolidContents) {
            return &world->leafs[0];
        }
        mleaf_t leaf{};
        leaf.contents = contents;
        const bool isSky = contents == cse::volfog::SkyContents;
        for (int axis = 0; axis < kAxes; ++axis) {
            leaf.minmaxs[axis] = isSky ? -kFarAway : map.mins[axis];
            leaf.minmaxs[axis + kAxes] = isSky ? kFarAway : map.maxs[axis];
        }
        world->leafs.push_back(leaf);
        return &world->leafs.back();
    };
    for (std::size_t index = 0; index < map.nodes.size(); ++index) {
        const cse::volfog::MapNode& from = map.nodes[index];
        std::copy(from.normal, from.normal + kAxes, world->planes[index].normal);
        world->planes[index].dist = from.distance;
        world->nodes[index].plane = &world->planes[index];
        for (int side = 0; side < 2; ++side) {
            const int child = from.children[side];
            world->nodes[index].children[side] =
                child < 0 ? reinterpret_cast<mnode_t*>(leafOf(child)) : &world->nodes[static_cast<std::size_t>(child)];
        }
    }
    world->models.push_back({});
    world->models[0].headnode[0] = map.headNode;
    for (const cse::volfog::BrushEntity& brush : map.brushes) {
        dmodel_t model{};
        model.headnode[0] = brush.headNode;
        std::copy(brush.mins, brush.mins + kAxes, model.mins);
        std::copy(brush.maxs, brush.maxs + kAxes, model.maxs);
        world->models.push_back(model);
    }
    model_t& model = world->model;
    model.entities = world->entities.data();
    model.nodes = world->nodes.data();
    model.numnodes = static_cast<int>(world->nodes.size());
    model.leafs = world->leafs.data();
    model.numleafs = static_cast<int>(world->leafs.size()) - 1;
    model.submodels = world->models.data();
    model.numsubmodels = static_cast<int>(world->models.size());
    model.hulls[0].firstclipnode = map.headNode;
    return world;
}

void AddSurfaces(World& world) {
    // One that belongs to another model, the two of the sky and a wall.
    world.surfaces.resize(4);
    glpoly_t* const triangle = AddPolygon(world, {{0, 0, 9}, {8, 0, 9}, {8, 8, 9}}, nullptr);
    glpoly_t* const pentagon = AddPolygon(world, {{0, 0, 5}, {4, 0, 5}, {6, 3, 5}, {4, 6, 5}, {0, 6, 5}}, nullptr);
    glpoly_t* const square = AddPolygon(world, {{1, 1, 7}, {2, 1, 7}, {2, 2, 7}, {1, 2, 7}}, pentagon);
    world.surfaces[0].flags = SURF_DRAWSKY;
    world.surfaces[0].polys = AddPolygon(world, {{0, 0, 1}, {1, 0, 1}, {1, 1, 1}}, nullptr);
    world.surfaces[1].flags = SURF_DRAWSKY;
    world.surfaces[1].polys = triangle;
    world.surfaces[2].polys = AddPolygon(world, {{0, 0, 2}, {1, 0, 2}, {1, 1, 2}}, nullptr);
    world.surfaces[3].flags = SURF_DRAWSKY;
    world.surfaces[3].polys = square;
    world.model.surfaces = world.surfaces.data();
    world.model.numsurfaces = static_cast<int>(world.surfaces.size());
    world.model.firstmodelsurface = 1;
    world.model.nummodelsurfaces = 3;
}

std::vector<float> ExpectedSkyTriangles() {
    return {0, 0, 9, 8, 0, 9, 8, 8, 9,
        1, 1, 7, 2, 1, 7, 2, 2, 7,
        1, 1, 7, 2, 2, 7, 1, 2, 7,
        0, 0, 5, 4, 0, 5, 6, 3, 5,
        0, 0, 5, 6, 3, 5, 4, 6, 5,
        0, 0, 5, 4, 6, 5, 0, 6, 5};
}

} // namespace fog_views
