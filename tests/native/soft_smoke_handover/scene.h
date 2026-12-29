#pragma once

// What the two sides of the hand-over tests show each other. The client library and the engine have headers that do not
// fit into one file.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

struct model_s;

namespace handover {

inline void Require(bool condition, const std::string& message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        std::exit(EXIT_FAILURE);
    }
}

constexpr float kDegreesToRadians = 0.017453292519943295f;

// As the game: pitch down, yaw left, roll right.
inline void AngleVectors(const float* angles, float* forward, float* right, float* up) {
    const float sinPitch = std::sin(angles[0] * kDegreesToRadians);
    const float cosPitch = std::cos(angles[0] * kDegreesToRadians);
    const float sinYaw = std::sin(angles[1] * kDegreesToRadians);
    const float cosYaw = std::cos(angles[1] * kDegreesToRadians);
    const float sinRoll = std::sin(angles[2] * kDegreesToRadians);
    const float cosRoll = std::cos(angles[2] * kDegreesToRadians);
    forward[0] = cosPitch * cosYaw;
    forward[1] = cosPitch * sinYaw;
    forward[2] = -sinPitch;
    right[0] = -sinRoll * sinPitch * cosYaw + cosRoll * sinYaw;
    right[1] = -sinRoll * sinPitch * sinYaw - cosRoll * cosYaw;
    right[2] = -sinRoll * cosPitch;
    up[0] = cosRoll * sinPitch * cosYaw + sinRoll * sinYaw;
    up[1] = cosRoll * sinPitch * sinYaw - sinRoll * cosYaw;
    up[2] = cosRoll * cosPitch;
}

constexpr int kSceneWidth = 640;
constexpr int kSceneHeight = 480;
constexpr float kFarPlane = 4096.0f;

struct Camera {
    std::array<float, 3> eye{};
    std::array<float, 3> angles{};
    // As given to glViewport, from the lower left corner.
    int x = 0;
    int bottom = 0;
    int width = kSceneWidth;
    int height = kSceneHeight;
    float tanHalfWidth = 1.0f;
    float tanHalfHeight = 0.75f;
    double depthNear = 0.0;
    double depthFar = 1.0;
    double farPlane = kFarPlane;
};

enum class ViewKind { Normal, ClientOverview, DeveloperOverview, EnvironmentMap };

struct PuffValues {
    std::array<float, 3> origin{};
    float side = 200.0f;
    float roll = 0.0f;
    int frame = 0;
    float brightness = 190.0f;
    float shade = 165.0f;
    float growth = 0.0f;
    const model_s* sprite = nullptr;
};

using Color = std::array<std::uint8_t, 4>;

// Every call of the triangle API with all its values, one after another.
using CallBytes = std::vector<std::uint8_t>;

template<typename Value>
void Append(CallBytes& calls, const Value& value) {
    const std::size_t end = calls.size();
    calls.resize(end + sizeof(value));
    std::memcpy(calls.data() + end, &value, sizeof(value));
}

// Client side -----------------------------------------------------------------

using Factory = void* (*)(const char* name, int* result);

namespace client {

void Start();
void Stop();
void SetTime(float time);
void UseFactory(Factory factory);
// Adds a puff through the game's own function and then gives it these values, so that it stays in place.
void AddPuff(const PuffValues& values);
void MoveNewestPuff(const std::array<float, 3>& origin);
// A puff whose time is over.
void AddDyingPuff(const PuffValues& values);
// A particle of another kind with the same picture.
void AddOtherParticle(const PuffValues& values);
void SetView(const Camera& camera);
// What the client library does in a view.
void DrawTransparentTriangles();
// Draws every smoke puff as the particle library does, from far to near, without the smoke class.
void DrawPuffsAsPictures();
// Takes the recorded calls of the triangle API.
CallBytes TakeCalls();
// Takes the colors among them, as the triangle API got them.
std::vector<std::array<float, 4>> TakeColors();
int PuffsAlive();
void CheckLayout();
// Whether the particle library draws the newest puff: as the game sets it up, and with the box test it had before.
struct Visibility {
    bool game = false;
    bool box = false;
};
Visibility CheckVisibility();
// Calls Draw of the newest puff without asking the particle library first.
void DrawNewestPuff();

} // namespace client

// Engine side -----------------------------------------------------------------

struct SpritePixels {
    int width = 8;
    int height = 8;
    int frames = 2;
    // Alpha of the first pixel; the others follow from it.
    std::uint8_t seed = 40;
    // The last frame is wider than the others.
    bool uneven = false;
};

// The alpha of a pixel, counted from the upper left one.
std::uint8_t SpriteAlpha(const SpritePixels& pixels, int frame, int pixel);

enum class Threading {
    // No render thread, as with -norenderthread.
    Inline,
    // The render thread works while the game goes on.
    Threaded
};

namespace engine {

constexpr int kSpriteSlots = 2;

void Start(Threading threading);
void Stop();
void StartService();
void StopService();
// Fills one of the model slots, whose addresses stay the same, and removes what was in it.
const model_s* LoadSprite(int slot, const SpritePixels& pixels);
void RemoveSprite(int slot);
void SetTime(double time);
void SetCamera(const Camera& camera);
// Draws one view with the engine's own function for transparent things.
void DrawView(ViewKind kind = ViewKind::Normal);
void GetMatrix(int name, float* matrix);
// The bytes that the engine makes of a color from the client.
Color TriangleColor(float red, float green, float blue, float alpha);
void* CreateInterface(const char* name, int* result);

} // namespace engine
} // namespace handover
