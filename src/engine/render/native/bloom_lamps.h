#pragma once

// The lamps of a view and the triangles that draw them into the first small picture of bloom.
//
// A lamp has to give even light while it moves over the texels, however small it is. So each texel knows how much of it
// the lamp covers and reads the scene where that shows the lamp alone. Both follow from the nearest edge of the lamp,
// which is why every lamp is cut into one piece for each of its edges.

#include "gpu_effect_view.h"

#include <array>
#include <cstddef>
#include <vector>

namespace cse {
namespace bloom {

using Place = std::array<float, 3>; // In the world.

struct BloomLamp {
    std::size_t firstCorner = 0;
    std::size_t corners = 0;
    float radius = 0.0f;
    // For lamps that are drawn after the solid world, such as see-through brush entities and sprites. FindLamps cannot
    // see them. They give the light that the finished view shows, but no channel more than here.
    bool isLate = false;
    std::array<float, 3> most{};
};

// Everything by value, so that another thread can draw it.
struct BloomLamps {
    std::vector<Place> corners;
    std::vector<BloomLamp> lamps;

    // A convex, flat polygon with its corners in clockwise order as seen from its bright side, as those of glpoly_t.
    // Nobody sees its other side.
    void AddPolygon(const Place* places, std::size_t count) {
        Add(places, count, 0.0f, false, {});
    }
    void AddLatePolygon(const Place* places, std::size_t count, const std::array<float, 3>& most) {
        Add(places, count, 0.0f, true, most);
    }
    // A lamp that is only a sprite: a disc that always faces the eye.
    void AddDisc(const Place& middle, float radius, const std::array<float, 3>& most) {
        Add(&middle, 1, radius, true, most);
    }
    void Clear() {
        corners.clear();
        lamps.clear();
    }

private:
    void Add(const Place* places, std::size_t count, float radius, bool isLate, const std::array<float, 3>& most) {
        lamps.push_back({corners.size(), count, radius, isLate, most});
        corners.insert(corners.end(), places, places + count);
    }
};

// The first small picture of a view.
struct LampGrid {
    double pixels = 1.0; // Of the view, along the edge of a texel. Need not be whole.
    int columns = 1;
    int rows = 1;
};

LampGrid GridOf(const render::EffectViewport& viewport);

// As BloomLamp of shaders/shared/bloom.h, which explains the last three.
struct LampVertex {
    float position[2]; // In the clip space of the small picture.
    float edge[4];
    float plane[4];
    float most[4];
};

struct LampTriangles {
    std::vector<LampVertex> vertices;
    // Those of the lamps that are not late come first.
    std::size_t earlyVertices = 0;
    // What they cover, in pixels of the view.
    double left = 0.0;
    double top = 0.0;
    double right = 0.0;
    double bottom = 0.0;
    // The work for what is drawn. Up to 1 every lamp has all of its light. If the view asks for more, the farthest
    // lamps fade, and the load stays below 4 / 3 whatever the map holds.
    double load = 0.0;
    bool areAllLit = true;
};

// Lamps behind the eye, outside the view, seen from behind or with values that are not numbers leave nothing.
LampTriangles MakeLampTriangles(const BloomLamps& lamps, const render::EffectView& view, const LampGrid& grid);

// Parts of the scene that lie in the view, do not overlap and hold every pixel that is read to draw these lamps.
std::vector<render::EffectViewport> PartsWithLamps(const BloomLamps& lamps, const render::EffectView& view,
    const LampGrid& grid);

} // namespace bloom
} // namespace cse
