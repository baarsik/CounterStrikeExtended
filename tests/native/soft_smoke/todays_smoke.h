#pragma once

// A copy of today's smoke, made on 2026-12-28: how the puffs of a smoke grenade move (CPartSmokeGrenade in tri.cpp,
// CreateSmokePop in ev_hldm.cpp and CCoreTriangleEffect in the particle library) and how they are drawn. It must not
// follow later changes of the game, because soft smoke is measured against it.

#include "random.h"
#include "sprite.h"
#include "vectors.h"

#include <cstdint>
#include <vector>

namespace smoke_test {

// Solid where Dot(normal, point) < distance.
struct Plane {
    Vec normal;
    double distance;
};

// Solid where all planes are.
using Brush = std::vector<Plane>;

struct World {
    std::vector<Brush> brushes;

    struct Hit {
        bool hit = false;
        double fraction = 1.0;
        Vec end;
        Vec normal;
    };

    // The first solid between two points. Stops 1/32 unit before it, like the engine.
    Hit Trace(Vec from, Vec to) const;
};

struct Puff {
    Vec centre;
    double side;
    double rollDegrees;
    int frame;
    int alpha; // 0 to 255, as sent to the renderer.
    int grey;
};

class Cloud {
public:
    // The world must live as long as the cloud.
    Cloud(const World& world, std::uint64_t seed, double framesPerSecond);

    // A smoke grenade goes off. Call it before the Step of the same frame.
    void AddSmoke(Vec origin);
    // One frame.
    void Step();
    // Puffs that can be seen after the last frame.
    std::vector<Puff> Puffs() const;

private:
    struct Particle {
        Vec origin;
        Vec previousOrigin;
        Vec velocity;
        Vec smokeOrigin;
        double firstSize = 0.0;
        double size = 0.0;
        double growth = 0.0;
        double roll = 1.0; // Starts at one degree: the client passes the upward direction as the angles.
        double spin = 0.0;
        double brightness = 0.0;
        double grey = 0.0;
        double created = 0.0;
        double dies = 0.0;
        double slowsDown = 0.0; // Time of the next change, 0 if there is none.
        int frame = 0;
        bool startsMiddle = false;
        bool waitsToSlowDown = false;
        bool collides = true;
    };

    void AddParticle(Vec origin, Vec velocity, bool inMiddle, bool startsMiddle, Vec smokeOrigin);
    void AddMiddle(Vec origin);
    void Think(Particle& particle, std::vector<Vec>& newMiddles);
    void Collide(Particle& particle);

    const World& world;
    Random random;
    double framesPerSecond;
    double frameTime;
    int frame = 0;
    double now = 0.0;
    std::vector<Particle> particles; // Oldest first. The game goes through them from the newest to the oldest.
};

// Today's drawing: every puff is a flat picture that faces the direction in which the player looks.
class TodaysDrawing {
public:
    TodaysDrawing(const std::vector<Puff>& puffs, const Sprite& sprite, Vec eye, const Axes& view);

    // Share of the background that reaches the eye. The direction has length 1.
    double Transmission(Vec direction, double distance) const;
    // The level (0 to 255) of a pixel after all puffs were drawn over the background, not rounded.
    double Level(Vec direction, double distance, double background) const;

private:
    struct Quad {
        Vec middle; // From the eye.
        Vec right;  // Divided by the side.
        Vec up;
        double depth;
        double alpha;
        double grey;
        int frame;
    };

    double Opacity(const Quad& quad, Vec direction, double depthPerDistance, double distance) const;

    const Sprite& sprite;
    Vec forward;
    std::vector<Quad> quads; // In the order in which the game draws them.
};

} // namespace smoke_test
