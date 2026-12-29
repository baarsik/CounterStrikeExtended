#pragma once

// The formulas of soft smoke (section 13 of the design) in double precision, written on their own. They share nothing
// with the production code or the shaders, which are compared with them.

#include "sprite.h"
#include "todays_smoke.h"
#include "vectors.h"

#include <cstdint>
#include <vector>

namespace smoke_test {

// The repeating noise as stored in the texture: 128x128x128 texels with a byte for density and one for light.
class ReferenceNoise {
public:
    static constexpr int Size = 128;

    // Calculates the tile, one texel after the other.
    static ReferenceNoise Make();
    explicit ReferenceNoise(std::vector<std::uint8_t> stored);

    const std::vector<std::uint8_t>& Bytes() const {
        return bytes;
    }

    struct Value {
        double density;
        double light;
    };
    // Trilinear. One unit is the whole tile.
    Value Sample(Vec place) const;

private:
    std::vector<std::uint8_t> bytes;
};

struct Shade {
    double grey = 165.0;
    double folds = 0.0; // g, 0 to 1.
    double front = 0.0; // Distance to the visible front.
};

constexpr double FoldStrength = 0.12;

// All puffs seen from one eye.
class ReferenceSmoke {
public:
    ReferenceSmoke(const std::vector<Puff>& puffs, const Sprite& sprite, Vec eye);

    // tau between the eye and a surface. The direction has length 1.
    double OpticalDepth(Vec direction, double distance) const;
    Shade ShadeOf(Vec direction, double time, const ReferenceNoise& noise) const;

    // f, how much the folds darken the grey.
    static double Darkening(const Shade& shade);
    // T, with the extra density that pays for the folds.
    static double Transmission(double opticalDepth, const Shade& shade);

private:
    struct Lens {
        Vec centre; // From the eye.
        Vec across; // w and u of the design.
        Vec upward;
        double distance;
        double side;
        double cosRoll;
        double sinRoll;
        double alpha;
        double grey;
        double frontDensity;
        int frame;
    };

    const Sprite& sprite;
    Vec eye;
    std::vector<Lens> lenses;
};

} // namespace smoke_test
