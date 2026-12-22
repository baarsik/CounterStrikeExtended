#pragma once

#include "test_support.h"
#include <string>

// How a fixture compares the GPU backend with its OpenGL oracle.
namespace cse {
namespace render {
namespace fixture {

// OpenGL leaves the last bits of a mip selection and the direction in which exact halves round to the driver, so two
// GPUs that both follow the rules can exceed limits that one GPU meets with both APIs.
enum class ParityMode {
    // Same GPU as the oracle: the images must agree as they are.
    Strict,
    // Another GPU or a software driver: the oracle is redrawn over the narrow range of the one quantity that the
    // driver may vary, and one of those images must agree.
    Search
};

// Whether an OpenGL renderer string and an SDL device name describe the same GPU. Windows drivers append the bus to the
// former, as in "NVIDIA GeForce RTX 3080/PCIe/SSE2", and OpenGL on Direct3D 12 puts the adapter in parentheses.
inline bool SameGpu(const std::string& renderer, const std::string& device) {
    const auto position = renderer.find(device);
    if (device.empty() || position == std::string::npos) {
        return false;
    }
    const auto end = position + device.size();
    // A longer model name is another GPU.
    return end == renderer.size() || renderer[end] == '/' || renderer[end] == ')';
}

inline ParityMode SelectParityMode(const std::string& renderer, SDL_GPUDevice* device) {
    const std::string name = SDL_GetStringProperty(SDL_GetGPUDeviceProperties(device),
        SDL_PROP_GPU_DEVICE_NAME_STRING, "");
    const bool strict = TestBackend() == Backend::Metal || SameGpu(renderer, name);
    std::printf("GL parity mode: %s\n", strict ? "strict (the oracle's GPU)" :
        "search (not the oracle's GPU)");
    std::fflush(stdout);
    return strict ? ParityMode::Strict : ParityMode::Search;
}

#ifdef CSE_GL_PARITY_SKIP_CODE
// Parallels' OpenGL appears to draw GL_CLAMP, flat shading and the grain hash differently from every other driver
// here, so a comparison with it says nothing about the GPU backend. CTest reports the exit code as a skipped test.
inline void SkipUnusableOracle(const std::string& renderer) {
    if (renderer.find("Parallels") == std::string::npos) {
        return;
    }
    std::printf("SKIPPED: OpenGL parity is not checked, because %s is not a usable oracle\n", renderer.c_str());
    std::fflush(stdout);
    std::_Exit(CSE_GL_PARITY_SKIP_CODE);
}
#endif

}
}
}
