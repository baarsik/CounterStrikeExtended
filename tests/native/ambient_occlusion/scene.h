#pragma once

// Rooms of flat surfaces and the rays that look into them.

#include "occlusion_reference.h"
#include "vectors.h"

#include <vector>

namespace occlusion_test {

using smoke_test::Axes;

constexpr double FarPlane = 4096.0;

struct Plane {
    Vec normal; // Points out of the solid.
    double distance = 0.0;
};

// A solid box, which one more plane can cut.
struct Brush {
    Vec low;
    Vec high;
    bool isCut = false;
    Plane cut;
};

Brush MakeBox(Vec low, Vec high);
// The part of the box behind the plane through the place.
Brush MakeCutBox(Vec low, Vec high, Vec normal, Vec place);

constexpr int NoBrush = -1;

struct Hit {
    double distance = FarPlane; // In lengths of the direction.
    int brush = NoBrush;
    Vec normal;
};

class Solids {
public:
    void Add(const Brush& brush) {
        brushes.push_back(brush);
    }

    const std::vector<Brush>& Brushes() const {
        return brushes;
    }

    Hit Trace(Vec from, Vec direction) const;
    bool IsFree(Vec low, Vec high) const;
    bool Sees(Vec from, Vec to) const;

private:
    std::vector<Brush> brushes;
};

struct Camera {
    Vec eye;
    Axes axes;
    View view;

    // Through a place in the viewport, in pixels. One unit long along the view.
    Vec Direction(double x, double y) const;
};

// Where the samples of a pixel lie, from its upper left corner.
struct SamplePlace {
    double x;
    double y;
};
SamplePlace PlaceOf(int sample, int samples);

// The horizontal field of view is that of a picture with 4:3, as in the game.
Camera Look(Vec eye, Vec target, int width, int height, double fieldOfView, int samples = 4);

// The depth buffer holds 32-bit numbers between the planes of the view, or exact ones.
SceneDepth DepthOf(const Solids& solids, const Camera& camera, bool exact);
// A depth after it was stored in such a buffer.
double StoredDepth(double depth);

} // namespace occlusion_test
