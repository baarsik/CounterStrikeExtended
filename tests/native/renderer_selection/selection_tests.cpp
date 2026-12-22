#include "backend_selection.h"
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iostream>

#define CHECK(condition) do { \
    if (!(condition)) { \
        std::cerr << __LINE__ << ": " #condition << "\n"; \
        std::abort(); \
    } \
} while (false)

using namespace cse::render;

namespace {
constexpr unsigned kOpenGL = BackendBit(Backend::OpenGL);
constexpr unsigned kMetal = BackendBit(Backend::Metal);
constexpr unsigned kDirect3D12 = BackendBit(Backend::Direct3D12);
constexpr unsigned kVulkan = BackendBit(Backend::Vulkan);
constexpr unsigned kMacBuild = kOpenGL | kMetal;
constexpr unsigned kWindowsBuild = kOpenGL | kDirect3D12 | kVulkan;

int cases = 0;

BackendCandidates Select(unsigned compiled, unsigned flags, const char* saved) {
    ++cases;
    BackendRequest request;
    request.compiled = compiled;
    request.flags = flags;
    request.saved = saved;
    return SelectBackend(request);
}

bool Tries(const BackendCandidates& candidates, SelectionSource source, std::initializer_list<Backend> expected) {
    if (candidates.error || candidates.source != source || candidates.count != expected.size()) {
        return false;
    }
    std::size_t index = 0;
    for (const auto backend : expected) {
        if (candidates.order[index] != backend) {
            return false;
        }
        ++index;
    }
    return true;
}

bool Fails(const BackendCandidates& candidates) {
    return candidates.error && candidates.count == 0;
}

void WindowsSelection() {
    CHECK(Tries(Select(kWindowsBuild, 0, nullptr), SelectionSource::Automatic,
        {Backend::Direct3D12, Backend::Vulkan, Backend::OpenGL}));
    CHECK(Tries(Select(kWindowsBuild, 0, ""), SelectionSource::Automatic,
        {Backend::Direct3D12, Backend::Vulkan, Backend::OpenGL}));
    // The saved renderer goes first, once, and the others still back it up.
    CHECK(Tries(Select(kWindowsBuild, 0, "d3d12"), SelectionSource::Saved,
        {Backend::Direct3D12, Backend::Vulkan, Backend::OpenGL}));
    CHECK(Tries(Select(kWindowsBuild, 0, "vulkan"), SelectionSource::Saved,
        {Backend::Vulkan, Backend::Direct3D12, Backend::OpenGL}));
    CHECK(Tries(Select(kWindowsBuild, 0, "gl"), SelectionSource::Saved,
        {Backend::OpenGL, Backend::Direct3D12, Backend::Vulkan}));
    // A value this build cannot use counts as no choice.
    for (const char* saved : {"metal", "d3d", "direct3d12", "vulkan2", "software"}) {
        CHECK(Tries(Select(kWindowsBuild, 0, saved), SelectionSource::Automatic,
            {Backend::Direct3D12, Backend::Vulkan, Backend::OpenGL}));
    }
    CHECK(Tries(Select(kOpenGL | kVulkan, 0, "d3d12"), SelectionSource::Automatic,
        {Backend::Vulkan, Backend::OpenGL}));
    CHECK(Tries(Select(kOpenGL | kDirect3D12, 0, nullptr), SelectionSource::Automatic,
        {Backend::Direct3D12, Backend::OpenGL}));
}

void MacSelection() {
    // Metal is never replaced by OpenGL without being asked.
    CHECK(Tries(Select(kMacBuild, 0, nullptr), SelectionSource::Automatic, {Backend::Metal}));
    CHECK(Tries(Select(kMacBuild, 0, "metal"), SelectionSource::Saved, {Backend::Metal}));
    CHECK(Tries(Select(kMacBuild, 0, "gl"), SelectionSource::Saved, {Backend::OpenGL}));
    CHECK(Tries(Select(kMacBuild, 0, "d3d12"), SelectionSource::Automatic, {Backend::Metal}));
}

void FlagSelection() {
    // A flag is the only candidate and overrides any saved choice.
    for (std::size_t index = 0; index < kBackendCount; ++index) {
        const auto backend = static_cast<Backend>(index);
        for (const unsigned compiled : {kMacBuild, kWindowsBuild, kOpenGL, 0u}) {
            for (const char* saved : {"", "gl", "metal", "d3d12", "vulkan"}) {
                const auto result = Select(compiled, BackendBit(backend), saved);
                if ((compiled | kOpenGL) & BackendBit(backend)) {
                    CHECK(Tries(result, SelectionSource::Flag, {backend}));
                } else {
                    CHECK(Fails(result));
                }
            }
        }
        for (std::size_t other = index + 1; other < kBackendCount; ++other) {
            const unsigned both = BackendBit(backend) | BackendBit(static_cast<Backend>(other));
            CHECK(Fails(Select(kWindowsBuild, both, "gl")));
            CHECK(Fails(Select(kMacBuild, both, nullptr)));
        }
    }
    CHECK(Fails(Select(kWindowsBuild, kOpenGL | kDirect3D12 | kVulkan, nullptr)));
}

void OpenGLOnlySelection() {
    // OpenGL is always there, even for a caller that leaves it out.
    CHECK(Tries(Select(0, 0, nullptr), SelectionSource::Automatic, {Backend::OpenGL}));
    CHECK(Tries(Select(kOpenGL, 0, "vulkan"), SelectionSource::Automatic, {Backend::OpenGL}));
    CHECK(Tries(Select(kOpenGL, 0, "gl"), SelectionSource::Saved, {Backend::OpenGL}));
}

void Names() {
    for (std::size_t index = 0; index < kBackendCount; ++index) {
        const auto backend = static_cast<Backend>(index);
        Backend parsed = index == 0 ? Backend::Vulkan : Backend::OpenGL;
        CHECK(ParseBackend(BackendName(backend), parsed) && parsed == backend);
    }
    Backend parsed = Backend::Vulkan;
    CHECK(ParseBackend("D3D12", parsed) && parsed == Backend::Direct3D12);
    for (const char* name : {static_cast<const char*>(nullptr), "", "d3d", "d3d123", "opengl"}) {
        CHECK(!ParseBackend(name, parsed) && parsed == Backend::Direct3D12);
    }
    CHECK(std::strcmp(BackendLabel(Backend::Direct3D12), "Direct3D 12") == 0);
}
}

int main() {
    WindowsSelection();
    MacSelection();
    FlagSelection();
    OpenGLOnlySelection();
    Names();
    std::cout << cases << " selection cases passed\n";
}
