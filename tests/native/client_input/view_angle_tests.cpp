#include "cvardef.h"
#include "kbutton.h"
#include "view_yaw.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <limits>

// Runs the complete CL_AdjustAngles of each game with controlled keys and cvars.

namespace {
enum { PITCH, YAW, ROLL };

cvar_t g_angleSpeedKey{};
cvar_t g_yawSpeed{};
cvar_t g_pitchSpeed{};
cvar_t g_pitchUp{};
cvar_t g_pitchDown{};
cvar_t* cl_anglespeedkey = &g_angleSpeedKey;
cvar_t* cl_yawspeed = &g_yawSpeed;
cvar_t* cl_pitchspeed = &g_pitchSpeed;
cvar_t* cl_pitchup = &g_pitchUp;
cvar_t* cl_pitchdown = &g_pitchDown;
kbutton_t in_speed{};
kbutton_t in_strafe{};
kbutton_t in_right{};
kbutton_t in_left{};
kbutton_t in_klook{};
kbutton_t in_forward{};
kbutton_t in_back{};
kbutton_t in_lookup{};
kbutton_t in_lookdown{};

void V_StopPitchDrift() {
}

#if CSE_GAME_CS
#include "cs_view_angles.inc"
#else
#include "hl_view_angles.inc"
#endif

constexpr float kFrameSeconds = 0.01f;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

// Turns by step on every frame, as slow mouse movement does, and returns the whole turn.
float TurnSlowly(float start, float step, int frames) {
    float angles[3] = {0.0f, start, 0.0f};
    double turned = 0.0;
    for (int frame = 0; frame < frames; ++frame) {
        const float before = angles[YAW];
        angles[YAW] += step;
        CL_AdjustAngles(kFrameSeconds, angles);
        turned += std::remainder(static_cast<double>(angles[YAW]) - before, 360.0);
    }
    return static_cast<float>(turned);
}

void TestSlowTurns() {
    constexpr int kFrames = 1000;
    constexpr float kRelativeTolerance = 0.01f;
    for (float start : {10.0f, 90.0f, 200.0f, 359.0f}) {
        for (float step : {0.002f, 0.004f, 0.008f, 0.02f}) {
            for (float direction : {1.0f, -1.0f}) {
                const float wanted = direction * step * kFrames;
                const float turned = TurnSlowly(start, direction * step, kFrames);
                if (std::fabs(turned - wanted) > std::fabs(wanted) * kRelativeTolerance) {
                    std::fprintf(stderr, "from %.0f by %.3f a frame: turned %.2f degrees instead of %.2f\n",
                        start, direction * step, turned, wanted);
                    Require(false, "slow mouse movement should turn the view evenly in both directions");
                }
            }
        }
    }
}

void TestYawStaysInRange() {
    for (float yaw : {-1e-9f, -0.5f, -360.0f, -725.0f, 0.0f, 359.99f, 360.0f, 725.0f, 100000.0f}) {
        float angles[3] = {0.0f, yaw, 0.0f};
        CL_AdjustAngles(kFrameSeconds, angles);
        Require(angles[YAW] >= 0.0f && angles[YAW] < 360.0f, "yaw should stay from 0 up to 360 degrees");
        Require(std::fabs(std::remainder(static_cast<double>(angles[YAW]) - yaw, 360.0)) < 0.01,
            "keeping yaw in range should not turn the view");
    }
    for (float yaw : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        float angles[3] = {0.0f, yaw, 0.0f};
        CL_AdjustAngles(kFrameSeconds, angles);
        Require(angles[YAW] == 0.0f, "a yaw that is not a number should reset");
    }
}

void TestTurnKeys() {
    constexpr float kStart = 90.0f;
    constexpr float kTolerance = 0.01f;
    in_left.state = 1;
    float angles[3] = {0.0f, kStart, 0.0f};
    CL_AdjustAngles(kFrameSeconds, angles);
    in_left.state = 0;
    Require(std::fabs(angles[YAW] - (kStart + g_yawSpeed.value * kFrameSeconds)) < kTolerance,
        "+left should turn at cl_yawspeed");
}
} // namespace

int main() {
    g_yawSpeed.value = 210.0f;
    g_pitchSpeed.value = 225.0f;
    g_pitchUp.value = 89.0f;
    g_pitchDown.value = 89.0f;
    TestYawStaysInRange();
    TestTurnKeys();
    TestSlowTurns();
}
