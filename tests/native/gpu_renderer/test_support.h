#pragma once

#include "gpu_effect_access.h"
#include "gpu_session.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#ifndef _WIN32
#include <dlfcn.h>
#endif

namespace cse {
namespace render {
namespace fixture {

constexpr const char* kDriverVariable = "CSE_GPU_TEST_DRIVER";

[[noreturn]] inline void Fail(const std::string& message) {
    std::fprintf(stderr, "%s\n", message.c_str());
    std::fflush(stderr);
    // A failed fixture must not wait in a crash dialog.
    std::_Exit(EXIT_FAILURE);
}

// The backend named by CSE_GPU_TEST_DRIVER in SDL's spelling, or the platform's own when it is unset.
inline Backend TestBackend() {
#ifdef __APPLE__
    constexpr Backend kPlatformBackend = Backend::Metal;
#else
    constexpr Backend kPlatformBackend = Backend::Direct3D12;
#endif
    const char* requested = SDL_getenv(kDriverVariable);
    if (!requested || !*requested) {
        return kPlatformBackend;
    }
    for (std::size_t index = 0; index < kBackendCount; ++index) {
        const auto candidate = static_cast<Backend>(index);
        const auto& traits = GpuTraits(candidate);
        if (traits.shaderFormat != SDL_GPU_SHADERFORMAT_INVALID && std::strcmp(traits.driver, requested) == 0) {
            return candidate;
        }
    }
    Fail(std::string(kDriverVariable) + " must be metal, direct3d12 or vulkan, not " + requested);
}

inline const GpuBackendTraits& TestTraits() {
    return GpuTraits(TestBackend());
}

// Fails unless SDL gave the fixture the driver it asked for, so a fallback cannot pass for the requested one.
inline void ReportDevice(SDL_GPUDevice* device) {
    static bool reported = false;
    const char* driver = SDL_GetGPUDeviceDriver(device);
    if (!driver || std::strcmp(driver, TestTraits().driver) != 0) {
        Fail(std::string("Expected the ") + TestTraits().driver + " driver, SDL selected " +
            (driver ? driver : "none"));
    }
    const auto properties = SDL_GetGPUDeviceProperties(device);
    const char* name = SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_NAME_STRING, "unknown");
    // SDL opens Direct3D 12 on whichever adapter DXGI prefers; software_adapter_win32.cpp replaces that choice.
    if (SDL_getenv("CSE_GPU_TEST_SOFTWARE_ADAPTER") && std::strcmp(name, "Microsoft Basic Render Driver") != 0) {
        Fail(std::string("Expected the software adapter, SDL selected ") + name);
    }
    if (!reported) {
        reported = true;
        std::printf("GPU fixture: driver=%s device=%s driver_info=%s\n", driver, name,
            SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING, "unknown"));
        std::fflush(stdout);
    }
}

// Invalid GPU use must fail the fixture instead of opening SDL's assertion dialog.
inline void FailOnSdlAssertions() {
    SDL_SetAssertionHandler([](const SDL_AssertData* assertion, void*) -> SDL_AssertState {
        Fail(std::string("SDL assertion: ") + assertion->condition + " in " + assertion->function);
    }, nullptr);
}

inline bool OpenSession(GpuSession& session, SDL_Window* window, std::string& error, bool debug = true) {
    FailOnSdlAssertions();
    GpuDeviceOptions options;
    options.debug = debug;
    options.allowSoftware = true;
    if (!session.Initialize(TestBackend(), window, options, error)) {
        return false;
    }
    ReportDevice(session.EffectAccess().device);
    return true;
}

// Fixtures replace SDL functions by defining them in the executable, which the linker prefers for every call from
// the executable and its static libraries. This returns the replaced function from SDL's own library.
template<typename Function>
Function Original(const char* name) {
#ifdef _WIN32
    static SDL_SharedObject* library = SDL_LoadObject("SDL3.dll");
    const auto function = library ? SDL_LoadFunction(library, name) : nullptr;
#else
    const auto function = dlsym(RTLD_NEXT, name);
#endif
    if (!function) {
        Fail(std::string("Cannot resolve the original ") + name);
    }
    return reinterpret_cast<Function>(function);
}

}
}
}
