#pragma once

#include <cmath>

#include "botbrain/botbrain.h"

namespace cse::botbrain {

// Single-precision vector, like the engine's vec3_t.
struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    constexpr Vec3() = default;

    constexpr Vec3(float xValue, float yValue, float zValue) : x(xValue), y(yValue), z(zValue) {
    }

    // Component by axis: 0 is x, 1 is y and 2 is z.
    constexpr float operator[](int axis) const {
        return axis == 0 ? x : (axis == 1 ? y : z);
    }
};

constexpr Vec3 operator+(const Vec3 &left, const Vec3 &right) {
    return Vec3(left.x + right.x, left.y + right.y, left.z + right.z);
}

constexpr Vec3 operator-(const Vec3 &left, const Vec3 &right) {
    return Vec3(left.x - right.x, left.y - right.y, left.z - right.z);
}

constexpr Vec3 operator-(const Vec3 &value) {
    return Vec3(-value.x, -value.y, -value.z);
}

constexpr Vec3 operator*(const Vec3 &value, float scale) {
    return Vec3(value.x * scale, value.y * scale, value.z * scale);
}

constexpr float Dot(const Vec3 &left, const Vec3 &right) {
    return left.x * right.x + left.y * right.y + left.z * right.z;
}

inline float Length(const Vec3 &value) {
    return std::sqrt(Dot(value, value));
}

inline float Length2D(const Vec3 &value) {
    return std::sqrt(value.x * value.x + value.y * value.y);
}

constexpr Vec3 ToVec3(const bb_vec3 &value) {
    return Vec3(value.x, value.y, value.z);
}

constexpr bb_vec3 ToBbVec3(const Vec3 &value) {
    return bb_vec3 { value.x, value.y, value.z };
}

} // namespace cse::botbrain
