#pragma once

#include "sdl_probe.h"
#include "test_support.h"
#include <array>
#include <iostream>

#define CHECK(x) do { \
    if (!(x)) { \
        std::cerr << __FILE__ << ":" << __LINE__ << ": " #x << " " << error << "\n"; \
        std::exit(1); \
    } \
} while (false)

namespace cse {
namespace render {
namespace fixture {

constexpr int kTargetSize = 16;

inline DrawPacket Solid(float red, float green, float blue) {
    DrawPacket draw;
    draw.primitive = Primitive::Quads;
    draw.raster.viewport = {{0, 0, kTargetSize, kTargetSize}};
    draw.vertices.resize(4);
    draw.vertices[0].position = {{-1, -1, 0, 1}};
    draw.vertices[1].position = {{1, -1, 0, 1}};
    draw.vertices[2].position = {{1, 1, 0, 1}};
    draw.vertices[3].position = {{-1, 1, 0, 1}};
    for (auto& vertex : draw.vertices) {
        vertex.color = {{red, green, blue, 1}};
    }
    for (auto& matrix : draw.textureMatrices) {
        matrix = Matrix4::Identity();
    }
    return draw;
}

using Pixel = std::array<unsigned char, 4>;

inline Pixel ReadScenePixel(GpuSession& session, int x, int y, std::string& error) {
    Pixel pixel{};
    CHECK(session.ReadPixels(x, y, 1, 1, static_cast<unsigned>(pixel.size()), 1, pixel.data(), error));
    return pixel;
}

inline Pixel ReadPresentedPixel(GpuSession& session, int x, int y, std::string& error) {
    Pixel pixel{};
    CHECK(session.ReadPresentedPixels(x, y, 1, 1, static_cast<unsigned>(pixel.size()), 1, pixel.data(), error));
    return pixel;
}

inline FrameEvent MakeClear(std::uint32_t mask, const std::array<float, 4>& color) {
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = mask;
    clear.clear.color = color;
    return clear;
}

// Window sizes are asynchronous, and the window system may refuse one.
inline void ResizeWindow(SDL_Window* window, int width, int height, std::string& error) {
    CHECK(SDL_SetWindowSize(window, width, height));
    CHECK(SDL_SyncWindow(window));
    SDL_PumpEvents();
    int pixelWidth = 0;
    int pixelHeight = 0;
    CHECK(SDL_GetWindowSizeInPixels(window, &pixelWidth, &pixelHeight));
    CHECK(pixelWidth == width && pixelHeight == height);
}

// Waits until SDL has heard that the shown window is visible. macOS does so only once its application is active.
inline void ShowWindow(SDL_Window* window, std::string& error) {
    constexpr int kPolls = 100;
    constexpr Uint32 kPollMilliseconds = 20;
    constexpr SDL_WindowFlags kNonpresenting = SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED;
    CHECK(SDL_ShowWindow(window));
    CHECK(SDL_SyncWindow(window));
    CHECK(SDL_RaiseWindow(window));
    for (int poll = 0; poll < kPolls && (SDL_GetWindowFlags(window) & kNonpresenting) != 0; ++poll) {
        SDL_Delay(kPollMilliseconds);
        SDL_PumpEvents();
    }
    CHECK((SDL_GetWindowFlags(window) & kNonpresenting) == 0);
}

}
}
}
