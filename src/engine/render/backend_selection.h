#pragma once

#include <cstddef>
#include <cstdint>

namespace cse {
namespace render {

enum class Backend : std::uint8_t { OpenGL, Metal, Direct3D12, Vulkan };
constexpr std::size_t kBackendCount = 4;

// The spelling used by launch flags, saved settings and the _setrenderer command.
constexpr const char* BackendName(Backend backend) {
    return backend == Backend::Metal ? "metal" : backend == Backend::Direct3D12 ? "d3d12" :
        backend == Backend::Vulkan ? "vulkan" : "gl";
}

// The name shown in menus, the console and error messages.
constexpr const char* BackendLabel(Backend backend) {
    return backend == Backend::Metal ? "Metal" : backend == Backend::Direct3D12 ? "Direct3D 12" :
        backend == Backend::Vulkan ? "Vulkan" : "OpenGL";
}

constexpr bool SameBackendName(const char* left, const char* right) {
    while (*left && *right) {
        const char lower = *left >= 'A' && *left <= 'Z' ? static_cast<char>(*left - 'A' + 'a') : *left;
        if (lower != *right) {
            return false;
        }
        ++left;
        ++right;
    }
    return *left == *right;
}

// Leaves the output unchanged when the name is not a renderer.
constexpr bool ParseBackend(const char* name, Backend& backend) {
    if (!name) {
        return false;
    }
    for (std::size_t index = 0; index < kBackendCount; ++index) {
        const auto candidate = static_cast<Backend>(index);
        if (SameBackendName(name, BackendName(candidate))) {
            backend = candidate;
            return true;
        }
    }
    return false;
}

constexpr unsigned BackendBit(Backend backend) {
    return 1u << static_cast<unsigned>(backend);
}

enum class SelectionSource : std::uint8_t { Automatic, Saved, Flag };

struct BackendRequest {
    // BackendBit masks. OpenGL is always compiled in.
    unsigned compiled = 0;
    unsigned flags = 0;
    // Null or empty when the player has not chosen a renderer.
    const char* saved = nullptr;
};

// Renderers to try in order. A flag names the only candidate, so its failure is reported instead of hidden.
struct BackendCandidates {
    Backend order[kBackendCount] = {};
    std::size_t count = 0;
    SelectionSource source = SelectionSource::Automatic;
    const char* error = nullptr;
};

constexpr void AppendCandidate(BackendCandidates& candidates, Backend backend) {
    for (std::size_t index = 0; index < candidates.count; ++index) {
        if (candidates.order[index] == backend) {
            return;
        }
    }
    candidates.order[candidates.count] = backend;
    ++candidates.count;
}

// Metal builds stay on Metal: a failure there is reported, never replaced by OpenGL without being asked.
constexpr BackendCandidates SelectBackend(const BackendRequest& request) {
    BackendCandidates result;
    const unsigned compiled = request.compiled | BackendBit(Backend::OpenGL);
    if (request.flags) {
        result.source = SelectionSource::Flag;
        if (request.flags & (request.flags - 1)) {
            result.error = "use only one of -gl, -metal, -d3d12 and -vulkan";
            return result;
        }
        if (!(request.flags & compiled)) {
            result.error = "the requested renderer is not available in this build";
            return result;
        }
        for (std::size_t index = 0; index < kBackendCount; ++index) {
            const auto backend = static_cast<Backend>(index);
            if (request.flags == BackendBit(backend)) {
                AppendCandidate(result, backend);
            }
        }
        return result;
    }
    Backend saved = Backend::OpenGL;
    if (ParseBackend(request.saved, saved) && (BackendBit(saved) & compiled)) {
        result.source = SelectionSource::Saved;
        AppendCandidate(result, saved);
        if (compiled & BackendBit(Backend::Metal)) {
            return result;
        }
    }
    if (compiled & BackendBit(Backend::Metal)) {
        AppendCandidate(result, Backend::Metal);
        return result;
    }
    constexpr Backend kAutomaticOrder[] = {Backend::Direct3D12, Backend::Vulkan, Backend::OpenGL};
    for (const auto backend : kAutomaticOrder) {
        if (compiled & BackendBit(backend)) {
            AppendCandidate(result, backend);
        }
    }
    return result;
}

}
}
