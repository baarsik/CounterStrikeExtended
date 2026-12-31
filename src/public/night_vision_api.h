#pragma once

#include "interface.h"
#include "cse_module_abi.h"
#include <cmath>
#include <cstdint>

namespace cse {
namespace nightvision {

constexpr char NightVisionInterface[] = "CSENightVision001";
constexpr std::uint32_t NightVisionVersion = 1;
constexpr char StyleCvar[] = "cl_nvgstyle";

// Saved cl_nvgstyle values. Anything other than 1 or 2 selects Classic.
enum class Style : std::uint32_t {
    Classic = 0,
    GreenPhosphor = 1,
    WhitePhosphor = 2,
};

// Per-frame request from the client. Valid for the frame it is submitted in and the next one.
struct Request {
    std::uint32_t size;
    std::uint32_t style;
    float exposureEv;
};

// Optional engine service. Available reports whether the renderer can run the effect;
// Submit queues a request for the main view and returns false when the effect cannot draw. The engine never draws
// Classic, so that returns false too, but the engine then knows that the client shows night vision.
struct NightVisionApi {
    std::uint32_t size;
    std::uint32_t version;
    bool (CSE_ABI_CALL *Available)();
    bool (CSE_ABI_CALL *Submit)(const Request* request);
};

// +nvgadjust is 30-220 with 110 neutral; one stop spans 90 units.
constexpr int kAdjustNeutral = 110;
constexpr float kAdjustPerStop = 90.0f;
constexpr float kGreenStyleValue = 1.0f;
constexpr float kWhiteStyleValue = 2.0f;

inline const NightVisionApi* QueryNightVision(CreateInterfaceFn factory) {
    const auto* api = factory ? static_cast<const NightVisionApi*>(factory(NightVisionInterface, nullptr)) : nullptr;
    return api && api->size >= sizeof(NightVisionApi) && api->version == NightVisionVersion && api->Available &&
        api->Submit ? api : nullptr;
}

inline Style StyleFromCvar(float value) {
    if (value == kGreenStyleValue) {
        return Style::GreenPhosphor;
    }
    if (value == kWhiteStyleValue) {
        return Style::WhitePhosphor;
    }
    return Style::Classic;
}

inline float ExposureFromAdjust(int adjust) {
    return static_cast<float>(adjust - kAdjustNeutral) / kAdjustPerStop;
}

} // namespace nightvision
} // namespace cse
