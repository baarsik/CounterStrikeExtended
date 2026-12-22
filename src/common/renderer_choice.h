#pragma once

// How the chosen renderer is saved and passed between runs. Shared by the engine, the launcher and GameUI; depends on
// none of them.

#include "../engine/render/backend_selection.h"

#include <algorithm>
#include <string>
#include <vector>

namespace cse {
namespace render {

// Registry value holding the renderer the player chose, by its BackendName. Missing or empty means automatic.
#if defined(__APPLE__)
constexpr char kSavedRendererKey[] = "MacVideoRenderer";
#else
constexpr char kSavedRendererKey[] = "VideoRenderer";
#endif

// Registry values describing a start in progress. They outlive a crash, so the next launch knows what failed: the flag
// is nonzero until the video mode is up, and the attempt names the renderer that was starting.
constexpr char kVideoStartKey[] = "CrashInitializingVideoMode";
constexpr char kRendererAttemptKey[] = "VideoRendererAttempt";

// Restart argument that replaces every renderer flag without naming a renderer, so the next run uses the saved choice
// and can still fall back when it fails to start.
constexpr char kSavedRendererSwitch[] = "-savedrenderer";

// BackendBit mask of the renderers this module was built with.
constexpr unsigned CompiledBackends() {
    return BackendBit(Backend::OpenGL)
#if defined(CSE_GPU_METAL)
        | BackendBit(Backend::Metal)
#endif
#if defined(CSE_GPU_D3D12)
        | BackendBit(Backend::Direct3D12)
#endif
#if defined(CSE_GPU_VULKAN)
        | BackendBit(Backend::Vulkan)
#endif
        ;
}

constexpr bool BackendCompiled(Backend backend) {
    return (CompiledBackends() & BackendBit(backend)) != 0;
}

// The launch flag that selects a renderer.
inline std::string BackendFlag(Backend backend) {
    return std::string("-") + BackendName(backend);
}

// Whether a restart drops a launch parameter. Restart text replaces only the groups of options it supplies, so a plain
// restart keeps the renderer, window mode and size the game was launched with. Parameters outside the groups, such as
// +connect, belong to one run and never carry over.
inline bool RestartReplacesParameter(const std::string& parameter, const std::vector<std::string>& generated) {
    static const std::vector<std::vector<std::string>> groups{
        // -soft, -software and -d3d belong to removed renderers; a renderer change drops them.
        {"-soft", "-software", "-d3d", "-gl", "-metal", "-d3d12", "-vulkan", kSavedRendererSwitch},
        {"-sw", "-startwindowed", "-windowed", "-window", "-full", "-fullscreen"},
        {"-w", "-width"},
        {"-h", "-height"}
    };
    for (const auto& group : groups) {
        if (std::find(group.begin(), group.end(), parameter) == group.end()) {
            continue;
        }
        return std::any_of(generated.begin(), generated.end(), [&group](const std::string& argument) {
            return std::find(group.begin(), group.end(), argument) != group.end();
        });
    }
    return true;
}

}
}
