#pragma once

#include <cmath>

namespace smoke_test {

constexpr double Pi = 3.14159265358979323846;
constexpr double DegreesToRadians = Pi / 180.0;

struct Vec {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

inline Vec operator+(Vec a, Vec b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline Vec operator-(Vec a, Vec b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline Vec operator*(Vec a, double scale) {
    return {a.x * scale, a.y * scale, a.z * scale};
}

inline double Dot(Vec a, Vec b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec Cross(Vec a, Vec b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline double Length(Vec a) {
    return std::sqrt(Dot(a, a));
}

inline Vec Normalized(Vec a) {
    return a * (1.0 / Length(a));
}

// Angles as in the game, in degrees. Pitch is positive when looking down.
struct ViewAngles {
    double pitch = 0.0;
    double yaw = 0.0;
};

struct Axes {
    Vec forward;
    Vec right;
    Vec up;
};

inline ViewAngles AnglesTo(Vec from, Vec to) {
    const Vec line = to - from;
    return {-std::atan2(line.z, std::hypot(line.x, line.y)) / DegreesToRadians,
        std::atan2(line.y, line.x) / DegreesToRadians};
}

inline Axes AxesOf(ViewAngles angles) {
    const double sinPitch = std::sin(angles.pitch * DegreesToRadians);
    const double cosPitch = std::cos(angles.pitch * DegreesToRadians);
    const double sinYaw = std::sin(angles.yaw * DegreesToRadians);
    const double cosYaw = std::cos(angles.yaw * DegreesToRadians);
    return {{cosPitch * cosYaw, cosPitch * sinYaw, -sinPitch}, {sinYaw, -cosYaw, 0.0},
        {sinPitch * cosYaw, sinPitch * sinYaw, cosPitch}};
}

} // namespace smoke_test
