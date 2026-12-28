// A broken Direct3D 12 driver fails in whichever SDL call the render thread makes next. The main thread must still be
// able to shut the device down, or the game would hang instead of reporting the error.
#include "gpu_device.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <SDL3/SDL.h>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <future>
#include <iostream>
#include <string>
#include <thread>

namespace {

using Microsoft::WRL::ComPtr;

// Positions in the function tables of ID3D12GraphicsCommandList and ID3D12Fence.
constexpr std::size_t kClose = 9;
constexpr std::size_t kGetCompletedValue = 8;
constexpr std::size_t kSetEventOnCompletion = 9;

std::atomic<unsigned> failures{0};

void Check(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << " (SDL: " << SDL_GetError() << ")\n" << std::flush;
        // A thread may be stuck in the driver, so nothing can be destroyed.
        std::_Exit(EXIT_FAILURE);
    }
}

HRESULT STDMETHODCALLTYPE FailClose(ID3D12GraphicsCommandList*) {
    ++failures;
    return DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

// Zero makes SDL wait for the fence, however fast the driver is.
UINT64 STDMETHODCALLTYPE NeverCompleted(ID3D12Fence*) {
    return 0;
}

HRESULT STDMETHODCALLTYPE FailSetEvent(ID3D12Fence*, UINT64, HANDLE) {
    ++failures;
    return DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

// Replaces a function for every object of the same class while it exists.
class Replacement {
public:
    Replacement(IUnknown* object, std::size_t position, void* function)
        : slot_(*reinterpret_cast<void***>(object) + position), original_(*slot_) {
        Write(function);
    }

    ~Replacement() {
        Write(original_);
    }

    Replacement(const Replacement&) = delete;
    Replacement& operator=(const Replacement&) = delete;

private:
    void Write(void* function) {
        DWORD protection = 0;
        Check(VirtualProtect(slot_, sizeof(*slot_), PAGE_READWRITE, &protection) != FALSE, "replace a function");
        *slot_ = function;
        VirtualProtect(slot_, sizeof(*slot_), protection, &protection);
    }

    void** const slot_;
    void* const original_;
};

// Objects of the classes that SDL uses, on the same adapter.
struct Objects {
    Objects() {
        const HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
        const HMODULE d3d12 = LoadLibraryW(L"d3d12.dll");
        Check(dxgi && d3d12, "load Direct3D 12");
        const auto createFactory = reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(
            GetProcAddress(dxgi, "CreateDXGIFactory1"));
        const auto createDevice = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(
            GetProcAddress(d3d12, "D3D12CreateDevice"));
        Check(createFactory && createDevice, "find the Direct3D 12 functions");
        ComPtr<IDXGIFactory6> factory;
        ComPtr<IDXGIAdapter1> adapter;
        Check(SUCCEEDED(createFactory(IID_PPV_ARGS(&factory))), "create a DXGI factory");
        Check(SUCCEEDED(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
            IID_PPV_ARGS(&adapter))), "find the adapter that SDL uses");
        Check(SUCCEEDED(createDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))), "open a device");
        Check(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))), "create a fence");
        Check(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))),
            "create a command allocator");
        Check(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
            IID_PPV_ARGS(&commands))), "create a command list");
    }

    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commands;
};

// Runs a call that fails on another thread, and then shuts down on this one as the engine does.
void ShutDownAfter(const std::string& name, const std::function<bool(SDL_GPUDevice*)>& call) {
    constexpr std::chrono::seconds kPatience(20);
    std::string error;
    cse::render::GpuDeviceOptions options;
    options.allowSoftware = true;
    auto* device = cse::render::CreateGpuDevice(cse::render::Backend::Direct3D12, options, error);
    Check(device, name + ": " + error);
    std::thread([&]() {
        const unsigned before = failures;
        Check(!call(device), name + ": the call reports the failure");
        Check(failures == before + 1, name + ": the call used the failing function");
    }).join();
    auto shutdown = std::async(std::launch::async, [device]() {
        SDL_WaitForGPUIdle(device);
        SDL_DestroyGPUDevice(device);
    });
    Check(shutdown.wait_for(kPatience) == std::future_status::ready, name + ": the shutdown hangs");
}

}

int main() {
    Check(SDL_Init(SDL_INIT_VIDEO), "initialize SDL");
    {
        const Objects objects;
        ShutDownAfter("submit", [&objects](SDL_GPUDevice* device) {
            auto* commands = SDL_AcquireGPUCommandBuffer(device);
            Check(commands, "begin commands");
            const Replacement close(objects.commands.Get(), kClose, reinterpret_cast<void*>(&FailClose));
            return SDL_SubmitGPUCommandBuffer(commands);
        });
        ShutDownAfter("wait until idle", [&objects](SDL_GPUDevice* device) {
            const Replacement value(objects.fence.Get(), kGetCompletedValue, reinterpret_cast<void*>(&NeverCompleted));
            const Replacement event(objects.fence.Get(), kSetEventOnCompletion,
                reinterpret_cast<void*>(&FailSetEvent));
            return SDL_WaitForGPUIdle(device);
        });
        ShutDownAfter("wait for a fence", [&objects](SDL_GPUDevice* device) {
            auto* commands = SDL_AcquireGPUCommandBuffer(device);
            Check(commands, "begin commands");
            auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
            Check(fence, "submit commands");
            const Replacement event(objects.fence.Get(), kSetEventOnCompletion,
                reinterpret_cast<void*>(&FailSetEvent));
            const bool waited = SDL_WaitForGPUFences(device, true, &fence, 1);
            SDL_ReleaseGPUFence(device, fence);
            return waited;
        });
    }
    SDL_Quit();
    std::cout << "Direct3D 12 failures passed\n";
}
