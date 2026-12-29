#pragma once

// A map in the engine's form, made from an invented one.

#include "test_map.h"

#include "client.h"
#include "gl_model.h"

#include <memory>
#include <string>
#include <vector>

namespace fog_views {

struct World {
    model_t model{};
    std::string entities;
    std::vector<mplane_t> planes;
    std::vector<mnode_t> nodes;
    std::vector<mleaf_t> leafs;
    std::vector<dmodel_t> models;
    std::vector<msurface_t> surfaces;
    std::vector<std::vector<float>> polygons;
};

// Brushes become the models 1, 2 and so on, without their origins, which only the entities know.
std::unique_ptr<World> MakeWorld(const cse::volfog::MapCopy& map, const std::string& entityText);

// Two polygons of the sky, one of them in two parts, and a wall.
void AddSurfaces(World& world);
// The triangles that the surfaces of the sky make.
std::vector<float> ExpectedSkyTriangles();

} // namespace fog_views
