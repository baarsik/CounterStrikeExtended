// A minimized window has an empty client area. Its Direct3D 12 swapchain must still get the size that the window has
// when it is restored, because the restore need not report a size change that would replace a wrong one.
#include "gpu_device.h"
#include <SDL3/SDL.h>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <string>
#include <thread>

namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 240;
constexpr int kNewWidth = 480;
constexpr int kNewHeight = 360;

void Check(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << " (SDL: " << SDL_GetError() << ")\n";
        std::exit(EXIT_FAILURE);
    }
}

void PumpUntil(const std::string& what, const std::function<bool()>& done) {
    constexpr Uint64 kPatienceMs = 5000;
    constexpr Uint32 kPauseMs = 5;
    const auto deadline = SDL_GetTicks() + kPatienceMs;
    SDL_PumpEvents();
    while (!done()) {
        Check(SDL_GetTicks() < deadline, what);
        SDL_Delay(kPauseMs);
        SDL_PumpEvents();
    }
}

bool Minimized(SDL_Window* window) {
    return (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
}

void Minimize(SDL_Window* window) {
    Check(SDL_MinimizeWindow(window), "minimize");
    PumpUntil("the window is minimized", [window]() { return Minimized(window); });
}

void Restore(SDL_Window* window) {
    Check(SDL_RestoreWindow(window), "restore");
    PumpUntil("the window is restored", [window]() { return !Minimized(window); });
}

// Acquires and presents on another thread, as the engine does, and checks the size of the texture.
void Present(SDL_GPUDevice* device, SDL_Window* window, int width, int height, const std::string& name) {
    std::thread([&]() {
        auto* commands = SDL_AcquireGPUCommandBuffer(device);
        Check(commands, name + ": begin commands");
        SDL_GPUTexture* texture = nullptr;
        Uint32 textureWidth = 0;
        Uint32 textureHeight = 0;
        Check(SDL_WaitAndAcquireGPUSwapchainTexture(commands, window, &texture, &textureWidth, &textureHeight),
            name + ": acquire");
        Check(texture, name + ": a texture");
        Check(textureWidth == static_cast<Uint32>(width) && textureHeight == static_cast<Uint32>(height),
            name + ": the texture is " + std::to_string(textureWidth) + "x" + std::to_string(textureHeight));
        SDL_GPUColorTargetInfo target{};
        target.texture = texture;
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        auto* pass = SDL_BeginGPURenderPass(commands, &target, 1, nullptr);
        Check(pass, name + ": begin a pass");
        SDL_EndGPURenderPass(pass);
        Check(SDL_SubmitGPUCommandBuffer(commands), name + ": present");
    }).join();
}

void Resized(SDL_GPUDevice* device, SDL_Window* window) {
    Present(device, window, kWidth, kHeight, "before the resize");
    Check(SDL_SetWindowSize(window, kNewWidth, kNewHeight) && SDL_SyncWindow(window), "resize");
    Minimize(window);
    Present(device, window, kNewWidth, kNewHeight, "resized, then minimized");
    Restore(window);
    Present(device, window, kNewWidth, kNewHeight, "resized, then restored");
}

void NewPresentMode(SDL_GPUDevice* device, SDL_Window* window) {
    Present(device, window, kWidth, kHeight, "before the new mode");
    Minimize(window);
    Check(SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
        SDL_GPU_PRESENTMODE_IMMEDIATE), "change the present mode");
    Present(device, window, kWidth, kHeight, "new mode while minimized");
    Restore(window);
    Present(device, window, kWidth, kHeight, "new mode, then restored");
}

void StartedMinimized(SDL_GPUDevice* device, SDL_Window* window) {
    Present(device, window, kWidth, kHeight, "started minimized");
    Restore(window);
    Present(device, window, kWidth, kHeight, "started minimized, then restored");
}

void Run(SDL_WindowFlags flags, void (*test)(SDL_GPUDevice*, SDL_Window*)) {
    std::string error;
    cse::render::GpuDeviceOptions options;
    options.allowSoftware = true;
    auto* device = cse::render::CreateGpuDevice(cse::render::Backend::Direct3D12, options, error);
    Check(device, error);
    auto* window = SDL_CreateWindow("Swapchain size", kWidth, kHeight, flags | SDL_WINDOW_BORDERLESS);
    Check(window, "create a window");
    Check(SDL_ClaimWindowForGPUDevice(device, window), "create a swapchain");
    test(device, window);
    SDL_ReleaseWindowFromGPUDevice(device, window);
    SDL_DestroyWindow(window);
    SDL_DestroyGPUDevice(device);
}

}

int main() {
    Check(SDL_Init(SDL_INIT_VIDEO), "initialize SDL");
    Run(0, Resized);
    Run(0, NewPresentMode);
    Run(SDL_WINDOW_MINIMIZED, StartedMinimized);
    SDL_Quit();
    std::cout << "Direct3D 12 swapchain sizes passed\n";
}
