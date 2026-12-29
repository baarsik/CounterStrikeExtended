#pragma once

// Invented maps made of boxes, and plain answers about them that use neither the tree nor the code of the game.

#include "volumetric_fog_bake.h"

#include "vectors.h"

#include <vector>

namespace fog_test {

using smoke_test::Vec;

constexpr int OpenContents = -1;
constexpr int WaterContents = -3;

struct Box {
    Vec mins;
    Vec maxs;
};

// Everything is solid at first. Later boxes replace earlier ones where they overlap.
class TestMap {
public:
    void Paint(Box box, int contents);
    // A box cut in two by a plane.
    void PaintSloped(Box box, Vec normal, double distance, int front, int back);
    // A solid box that blocks the sun, moved by an origin.
    void AddBrush(Box box, Vec origin);

    // Without entities. The box around the open leaves has to be given.
    cse::volfog::MapCopy Copy(Box open) const;

    int ContentsAt(Vec point) const;
    // Solid parts of the world and of the brushes.
    bool IsWall(Vec point) const;
    // Looks at every piece of the ray between two planes of the map.
    bool SeesSky(Vec point, Vec direction, bool withBrushes) const;

private:
    struct Part {
        Box box;
        bool sloped;
        Vec normal;
        double distance;
        int front;
        int back;
    };
    struct Brush {
        Box box;
        Vec origin;
    };

    int Split(cse::volfog::MapCopy& map, const std::vector<Part>& parts, Box region, int outside) const;

    std::vector<Part> parts;
    std::vector<Brush> brushes;
};

} // namespace fog_test
