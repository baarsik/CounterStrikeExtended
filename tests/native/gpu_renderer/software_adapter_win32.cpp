// Runs the Direct3D 12 cases on WARP, the CPU rasterizer that ships with Windows, when
// CSE_GPU_TEST_SOFTWARE_ADAPTER is set. SDL always takes the adapter that DXGI prefers and has no option for this.
// WARP follows the specification closely, so a case that fails only on the graphics card points at its driver.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi1_6.h>
#include <cstdio>
#include <cstdlib>

namespace {

// Position of IDXGIFactory6::EnumAdapterByGpuPreference in the interface's function table.
constexpr std::size_t kEnumAdapterByGpuPreference = 29;

HRESULT STDMETHODCALLTYPE EnumerateWarp(IDXGIFactory6* factory, UINT index, DXGI_GPU_PREFERENCE, REFIID interfaceId,
    void** adapter) {
    if (index != 0) {
        *adapter = nullptr;
        return DXGI_ERROR_NOT_FOUND;
    }
    return factory->EnumWarpAdapter(interfaceId, adapter);
}

bool ReplaceEnumeration() {
    using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
    const HMODULE library = LoadLibraryW(L"dxgi.dll");
    const auto create = library ?
        reinterpret_cast<CreateFactory>(GetProcAddress(library, "CreateDXGIFactory1")) : nullptr;
    IDXGIFactory6* factory = nullptr;
    if (!create || FAILED(create(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&factory)))) {
        return false;
    }
    // Every factory in the process shares this table.
    void** const slot = *reinterpret_cast<void***>(factory) + kEnumAdapterByGpuPreference;
    DWORD protection = 0;
    const bool writable = VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &protection) != FALSE;
    if (writable) {
        *slot = reinterpret_cast<void*>(&EnumerateWarp);
        VirtualProtect(slot, sizeof(*slot), protection, &protection);
    }
    factory->Release();
    return writable;
}

// Linked into every fixture, and runs before any of them creates a device.
const bool selected = [] {
    char* requested = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&requested, &length, "CSE_GPU_TEST_SOFTWARE_ADAPTER") != 0 || !requested) {
        return false;
    }
    std::free(requested);
    if (!ReplaceEnumeration()) {
        std::fputs("Cannot select the WARP adapter\n", stderr);
        std::_Exit(EXIT_FAILURE);
    }
    return true;
}();

}
