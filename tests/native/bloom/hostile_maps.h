#pragma once

// Maps with many lamps in bad places, made at random with fixed seeds, and what a view shows of their lamps.

#include "bloom_lamps.h"
#include "gpu_effect_view.h"

#include <array>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace bloom_test {

using cse::bloom::BloomLamps;
using cse::bloom::LampLights;
using cse::bloom::LampTriangles;
using cse::bloom::Place;
using cse::render::EffectView;

// Lamps that carry their number as their color, so that a test finds them among the triangles.
class LampSet {
public:
    // Clockwise as seen from the bright side.
    void Add(const std::vector<Place>& corners);
    // Around middle, with its bright side to direction.
    void AddRound(const Place& middle, const Place& direction, float radius, std::size_t corners);

    const BloomLamps& All() const {
        return all_;
    }
    std::size_t Count() const {
        return all_.lamps.size();
    }
    std::vector<Place> CornersOf(std::size_t lamp) const;

    // The share of its light that the lamp would have as the only one, or 0 if the view does not show it.
    double LightAlone(std::size_t lamp, const EffectView& view) const;
    // Whether every part of the lamp that the view could show is behind other lamps.
    bool IsHidden(std::size_t lamp, const EffectView& view) const;
    double DistanceFrom(const Place& eye) const; // To the nearest lamp.

private:
    BloomLamps all_;
};

enum class HostileKind {
    Room,         // Everywhere, in all directions
    Stack,        // Behind each other
    FarFirst,     // The same, but the farthest comes first in the map
    Row,          // To both sides of the way
    Corridor,     // On its walls
    Closet,       // Small ones in one place far away,
    NearCloset,   // and close to the way
    BehindWall,   // Beside the way
    EnterAsOne,   // Their edges lie in one line of sight outside the first view
    Ring,         // Around the eye
    Slabs,        // Long and narrow
    Ceiling,      // Panels
};
constexpr std::array<const char*, 12> kHostileKinds{{"room", "stack", "far first", "row", "corridor", "closet",
    "near closet", "behind a wall", "enter as one", "ring", "slabs", "ceiling"}};

// What the engine would draw of such a map, so with the limits that count when it is loaded. Two lamps stand free.
LampSet MakeHostileMap(HostileKind kind, unsigned seed);

struct Drawn {
    std::vector<double> lights; // The share of its light of each lamp, from 0 to 1.
    double pictures = 0.0;      // What the lamps cover, times the texels of the small picture.
    double work = 0.0;          // The same, but a texel deep inside a lamp counts for a quarter.
    LampTriangles triangles;
};

Drawn DrawLamps(const LampSet& lamps, const EffectView& view, LampLights& lights);

// The largest change of a pixel, in levels of 255, when a lamp changes the share of its light.
double LevelsBetween(double firstShare, double secondShare);

struct Change {
    double levels = 0.0;
    std::size_t lamp = 0;
    int picture = 0;
    double before = 0.0;
    double after = 0.0;
    // Of all pictures.
    double mostWork = 0.0;
    bool hasFaded = false;
};

// The largest change from one picture to the next of a lamp that both show and that others do not hide. The pictures
// end where the eye would touch a lamp.
Change LargestChange(const LampSet& lamps, int pictures, const std::function<EffectView(int)>& viewOf);

} // namespace bloom_test
