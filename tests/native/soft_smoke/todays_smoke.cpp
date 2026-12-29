#include "todays_smoke.h"

#include <algorithm>
#include <cmath>

namespace smoke_test {
namespace {

constexpr double TraceGap = 0.03125;
constexpr double NearPlane = 4.0;
constexpr double EyeHeight = 17.0;
constexpr double ByteMaximum = 255.0;
constexpr double ParticleFramesPerSecond = 30.0;

constexpr double SmallestSide = 175.0;
constexpr double LargestSide = 225.0;
constexpr double StartBrightness = 190.0;
constexpr double DarkestGrey = 155.0;
constexpr double BrightestGrey = 175.0;
constexpr double FadeSeconds = 5.0;
constexpr double FadeSpeed = 0.1;
constexpr double OuterSeconds = 20.0;
constexpr double OuterGrowth = 0.1;
constexpr double OuterSpin = 1.0;
constexpr double MiddleSeconds = 30.0;
constexpr double MiddleGrowth = 0.05;
constexpr double MiddleSpin = 0.8;
constexpr double FirstSlowdown = 0.001;
constexpr double SecondSlowdown = 0.2;
constexpr double SlowdownFactor = 0.035;
// The game adds up times as floats. Without this a change could come a whole frame later than there.
constexpr double TimeRounding = 1.0e-6;
constexpr double PopSpeed = 375.0;
constexpr double StepDegrees = 45.0;

Vec Direction(double yaw) {
    return AxesOf({0.0, yaw}).forward;
}

} // namespace

World::Hit World::Trace(Vec from, Vec to) const {
    Hit result;
    result.end = to;
    for (const Brush& brush : brushes) {
        double enter = -1.0;
        double leave = 2.0;
        const Plane* entered = nullptr;
        bool misses = false;
        bool startsOutside = false;
        for (const Plane& plane : brush) {
            const double start = Dot(plane.normal, from) - plane.distance;
            const double finish = Dot(plane.normal, to) - plane.distance;
            if (start > 0.0 && finish > 0.0) {
                misses = true;
                break;
            }
            if (start <= 0.0 && finish <= 0.0) {
                continue;
            }
            if (start > finish) {
                startsOutside = true;
                const double fraction = std::max(0.0, (start - TraceGap) / (start - finish));
                if (fraction > enter) {
                    enter = fraction;
                    entered = &plane;
                }
            } else {
                leave = std::min(leave, start / (start - finish));
            }
        }
        if (misses || enter > leave) {
            continue;
        }
        if (!startsOutside) {
            result.hit = true;
            result.fraction = 0.0;
            result.end = from;
            result.normal = brush.front().normal;
        } else if (enter < result.fraction) {
            result.hit = true;
            result.fraction = enter;
            result.end = from + (to - from) * enter;
            result.normal = entered->normal;
        }
    }
    return result;
}

Cloud::Cloud(const World& surroundings, std::uint64_t seed, double rate)
    : world(surroundings), random(seed), framesPerSecond(rate), frameTime(1.0 / rate) {
}

void Cloud::AddParticle(Vec origin, Vec velocity, bool inMiddle, bool startsMiddle, Vec smokeOrigin) {
    Particle particle;
    particle.origin = origin;
    particle.previousOrigin = origin;
    particle.velocity = velocity;
    particle.smokeOrigin = smokeOrigin;
    particle.startsMiddle = startsMiddle;
    particle.brightness = StartBrightness;
    particle.created = now;
    particle.firstSize = random.Between(SmallestSide, LargestSide);
    particle.size = particle.firstSize;
    particle.frame = random.Below(Sprite::Frames);
    const double spin = inMiddle ? MiddleSpin : OuterSpin;
    particle.spin = random.Between(-spin, spin);
    particle.growth = inMiddle ? MiddleGrowth : OuterGrowth;
    particle.dies = now + (inMiddle ? MiddleSeconds : OuterSeconds);
    particle.slowsDown = inMiddle ? 0.0 : now + FirstSlowdown;
    particle.grey = random.Between(DarkestGrey, BrightestGrey);
    particles.push_back(particle);
}

void Cloud::AddSmoke(Vec origin) {
    for (const double upward : {165.0, 265.0}) {
        for (double yaw = 0.0; yaw < 360.0; yaw += StepDegrees) {
            AddParticle(origin, Direction(yaw) * PopSpeed + Vec{0.0, 0.0, upward}, false, false, origin);
        }
    }
    const Vec slowUp{0.0, 0.0, 120.0};
    AddParticle(origin, Direction(45.0) * PopSpeed + slowUp, false, false, origin);
    AddParticle(origin, Direction(270.0) * PopSpeed + slowUp, false, true, origin);
}

void Cloud::AddMiddle(Vec origin) {
    const Vec still{};
    for (double yaw = 0.0; yaw < 360.0; yaw += StepDegrees) {
        const double radius = random.Between(90.0, 110.0);
        AddParticle(origin + Direction(yaw) * radius + Vec{0.0, 0.0, 45.0}, still, true, false, origin);
    }
    for (double yaw = 0.0; yaw < 360.0; yaw += StepDegrees) {
        AddParticle(origin + Direction(yaw) * 90.0 + Vec{0.0, 0.0, 60.0}, still, true, false, origin);
    }
    AddParticle(origin + Direction(45.0) * 45.0 + Vec{0.0, 0.0, 55.0}, still, true, false, origin);
    AddParticle(origin + Direction(270.0) * 45.0 + Vec{0.0, 0.0, 55.0}, still, true, false, origin);
    AddParticle(origin, still, true, false, origin);
}

void Cloud::Collide(Particle& particle) {
    constexpr double SpeedKept = 0.6;
    constexpr double RestingSpeed = 10.0;
    constexpr double Bounce = 0.5;
    constexpr double RollKept = 0.9;
    constexpr double FloorNormal = 0.9;
    const World::Hit hit = world.Trace(particle.previousOrigin, particle.origin);
    if (hit.hit) {
        particle.velocity = particle.velocity * SpeedKept;
        if (Length(particle.velocity) < RestingSpeed) {
            particle.collides = false;
            particle.velocity = {};
            particle.spin = 0.0;
        }
        particle.origin = particle.previousOrigin + particle.velocity * (frameTime * hit.fraction);
        if (hit.normal.z > FloorNormal && particle.velocity.z == 0.0) {
            particle.collides = false;
            particle.velocity = {};
            particle.spin = 0.0;
        } else {
            const double into = Dot(particle.velocity, hit.normal);
            particle.velocity = (particle.velocity - hit.normal * (2.0 * into)) * Bounce;
        }
        particle.roll *= RollKept;
    }
    particle.previousOrigin = particle.origin;
}

void Cloud::Think(Particle& particle, std::vector<Vec>& newMiddles) {
    const double age = now - particle.created;
    if (particle.dies - now <= FadeSeconds) {
        if (particle.brightness > 0.0) {
            particle.brightness -= age * FadeSpeed;
        }
        if (particle.brightness < 0.0) {
            particle.brightness = 0.0;
            particle.dies = now;
        }
    }

    particle.size = particle.firstSize + age * particle.growth * ParticleFramesPerSecond;
    if (particle.spin != 0.0) {
        particle.roll = 1.0 + particle.spin * std::fabs(particle.spin) * age * ParticleFramesPerSecond;
    }
    particle.origin = particle.origin + particle.velocity * frameTime;
    if (particle.collides) {
        Collide(particle);
    }

    if (particle.slowsDown != 0.0 && now + TimeRounding >= particle.slowsDown) {
        if (!particle.waitsToSlowDown) {
            particle.waitsToSlowDown = true;
            particle.slowsDown = now + SecondSlowdown;
            if (particle.startsMiddle) {
                newMiddles.push_back(particle.smokeOrigin);
            }
        } else {
            particle.slowsDown = 0.0;
            particle.velocity = particle.velocity * SlowdownFactor;
        }
    }
}

void Cloud::Step() {
    std::vector<Vec> newMiddles;
    for (auto particle = particles.rbegin(); particle != particles.rend(); ++particle) {
        Think(*particle, newMiddles);
    }
    particles.erase(std::remove_if(particles.begin(), particles.end(),
        [this](const Particle& particle) { return now + TimeRounding >= particle.dies; }), particles.end());
    for (const Vec origin : newMiddles) {
        AddMiddle(origin);
    }
    ++frame;
    now = frame / framesPerSecond;
}

std::vector<Puff> Cloud::Puffs() const {
    // qglColor4ub gets the grey times 255.9 and the alpha times 255, both cut off (r_triangle.cpp).
    constexpr double GreyScale = 255.9 / 255.0;
    std::vector<Puff> puffs;
    for (auto particle = particles.rbegin(); particle != particles.rend(); ++particle) {
        const int alpha = static_cast<int>(particle->brightness);
        if (alpha > 0) {
            puffs.push_back({particle->origin, particle->size, particle->roll, particle->frame, alpha,
                static_cast<int>(particle->grey * GreyScale)});
        }
    }
    return puffs;
}

TodaysDrawing::TodaysDrawing(const std::vector<Puff>& puffs, const Sprite& picture, Vec eye, const Axes& view)
    : sprite(picture), forward(view.forward) {
    std::vector<Puff> ordered = puffs;
    const Vec player = eye - Vec{0.0, 0.0, EyeHeight};
    std::stable_sort(ordered.begin(), ordered.end(), [player](const Puff& a, const Puff& b) {
        return Dot(a.centre - player, a.centre - player) > Dot(b.centre - player, b.centre - player);
    });
    quads.reserve(ordered.size());
    for (const Puff& puff : ordered) {
        const double cosine = std::cos(puff.rollDegrees * DegreesToRadians);
        const double sine = std::sin(puff.rollDegrees * DegreesToRadians);
        const Vec middle = puff.centre - eye;
        const double depth = Dot(middle, forward);
        if (depth >= NearPlane) {
            quads.push_back({middle, (view.right * cosine - view.up * sine) * (1.0 / puff.side),
                (view.up * cosine + view.right * sine) * (1.0 / puff.side), depth, puff.alpha / ByteMaximum,
                static_cast<double>(puff.grey), puff.frame});
        }
    }
}

double TodaysDrawing::Opacity(const Quad& quad, Vec direction, double depthPerDistance, double distance) const {
    const double along = quad.depth / depthPerDistance;
    if (along >= distance) {
        return 0.0;
    }
    const Vec offset = direction * along - quad.middle;
    const double u = 0.5 + Dot(offset, quad.right);
    const double v = 0.5 - Dot(offset, quad.up);
    if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) {
        return 0.0;
    }
    return quad.alpha * sprite.Sample(quad.frame, u, v);
}

double TodaysDrawing::Transmission(Vec direction, double distance) const {
    const double depthPerDistance = Dot(direction, forward);
    if (depthPerDistance <= 0.0) {
        return 1.0;
    }
    double transmission = 1.0;
    for (const Quad& quad : quads) {
        transmission *= 1.0 - Opacity(quad, direction, depthPerDistance, distance);
    }
    return transmission;
}

double TodaysDrawing::Level(Vec direction, double distance, double background) const {
    const double depthPerDistance = Dot(direction, forward);
    double level = background;
    if (depthPerDistance <= 0.0) {
        return level;
    }
    for (const Quad& quad : quads) {
        level += (quad.grey - level) * Opacity(quad, direction, depthPerDistance, distance);
    }
    return level;
}

} // namespace smoke_test
