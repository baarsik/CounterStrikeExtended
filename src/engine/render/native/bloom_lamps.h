#pragma once

// The lamps of a view and the triangles that draw them into the first small picture of bloom.
//
// A lamp has to give even light while it moves over the texels, however small it is. So each texel knows how much of it
// the lamp covers and reads the scene where that shows the lamp alone. Both follow from the nearest edge of the lamp,
// which is why every lamp is cut into one piece for each of its edges.

#include "gpu_effect_view.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace cse {
namespace bloom {

using Place = std::array<float, 3>; // In the world.

// Of the polygon that a disc is drawn as.
constexpr std::size_t kDiscCorners = 12;

struct BloomLamp {
    // No other lamp has it, and it stays the same from picture to picture. Its place in the list, unless the caller
    // gives it another one because lamps before it can come and go.
    std::uint64_t name = 0;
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
        lamps.push_back({lamps.size(), corners.size(), count, radius, isLate, most});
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
    // The work for what is drawn, in small pictures whose texels all lie near the edge of a lamp. It stays below
    // 10 / 3, whatever the map holds. Every lamp gets all of its light if they need no more than 0.7 together.
    double work = 0.0;
    bool areAllLit = true;
};

// The light of each lamp in the last picture. Whoever draws a view again and again keeps it, so that a lamp that has to
// fade does so over many pictures. A view that does not follow the last picture starts with an empty one.
struct LampLights {
    struct Lamp {
        std::uint64_t name = 0;
        double light = 0.0; // From 0 to 1, in steps that look equal.
    };
    std::vector<Lamp> lamps; // In the order of their names.
};

// Lamps behind the eye, outside the view, seen from behind or with values that are not numbers leave nothing.
LampTriangles MakeLampTriangles(const BloomLamps& lamps, const render::EffectView& view, const LampGrid& grid,
    LampLights& lights);

// Parts of the scene that lie in the view, do not overlap and hold every pixel that is read to draw these lamps,
// whatever light each of them has.
std::vector<render::EffectViewport> PartsWithLamps(const BloomLamps& lamps, const render::EffectView& view,
    const LampGrid& grid);

} // namespace bloom
} // namespace cse
