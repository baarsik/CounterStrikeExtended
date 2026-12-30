#include "radar_renderer_gpu.h"
#include "gpu_session.h"
#include "test_support.h"
#include "../../../src/public/vgui_backdrop.h"
#include <SDL3/SDL.h>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <array>
#include <iostream>
#include <vector>

using namespace cse::render;
#define CHECK(condition) do { if (!(condition)) { \
    std::cerr << __LINE__ << ": " #condition << " " << error << '\n'; std::exit(1); \
} } while (false)

namespace {

// The map shader brightens the center by this factor and darkens towards the mask's edge. With the edge far away and
// the factor divided out, the scene shows the colors of the image.
CseRadarMapTextureDraw WholeMap(int side, std::uint64_t epoch, CseRadarTexture image) {
    constexpr float kCenterBrightness = 1.15f;
    constexpr float kFarEdge = 1.0e6f;
    const auto edge = static_cast<float>(side);
    CseRadarMapTextureDraw tile{};
    tile.size = sizeof(tile);
    tile.rendererEpoch = epoch;
    tile.hud = {edge, edge};
    tile.texture = image;
    tile.mode = CSE_RADAR_MAP_PREMULTIPLIED_IMAGE;
    tile.mask = {{edge / 2, edge / 2}, kFarEdge, 1, CSE_RADAR_SHAPE_SQUARE, 0};
    std::fill(tile.modulation, tile.modulation + 3, 1 / kCenterBrightness);
    tile.modulation[3] = 1;
    tile.vertexCount = 4;
    tile.vertices[0] = {{0, 0}, {0, 0}};
    tile.vertices[1] = {{edge, 0}, {1, 0}};
    tile.vertices[2] = {{edge, edge}, {1, 1}};
    tile.vertices[3] = {{0, edge}, {0, 1}};
    return tile;
}

// The map has the same colors with light pages of 8 and of 10 bits.
void LightPages() {
    constexpr int kSide = 64;
    constexpr std::uint64_t kEpoch = 3;
    constexpr int kColors = 3;
    constexpr std::size_t kTexels = 4;
    constexpr int kFullLight = 1023;
    constexpr int kFullByte = 255;
    constexpr int kTolerance = 1;
    constexpr std::array<std::array<int, kColors>, kTexels> kLight{{{{1000, 300, 90}}, {{60, 1023, 500}},
        {{0, 0, 1023}}, {{341, 682, 170}}}};
    std::string error;
    GpuSession session;
    CHECK(fixture::OpenSession(session, nullptr, error));
    CHECK(session.SamplesRgb10A2());
    CHECK(session.Resize(kSide, kSide, 1, error));
    RadarRendererGpu effects(session, kEpoch);
    // Each texel of the light covers a quarter of the map.
    std::array<CseRadarMapVertex, 4> vertices{};
    for (std::size_t corner = 0; corner < vertices.size(); ++corner) {
        auto& vertex = vertices[corner];
        vertex.position[0] = corner == 1 || corner == 2 ? 1.0f : 0.0f;
        vertex.position[1] = corner >= 2 ? 1.0f : 0.0f;
        vertex.position[2] = 1;
        vertex.lightmapUv[0] = vertex.position[0];
        vertex.lightmapUv[1] = 0.5f;
        std::fill(vertex.color, vertex.color + 4, 1.0f);
    }
    constexpr std::array<std::uint32_t, 6> kIndices{{0, 1, 2, 0, 2, 3}};
    FrameSnapshot frame;
    frame.info.width = kSide;
    frame.info.height = kSide;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor;
    frame.events.push_back(clear);
    RasterState raster;
    raster.viewport = {{0, 0, kSide, kSide}};
    const auto nearest = [](std::shared_ptr<const TextureImage> image) {
        auto texture = std::make_shared<TextureObject>();
        texture->levels[0] = std::move(image);
        texture->sampler.minification = Filter::Nearest;
        texture->sampler.magnification = Filter::Nearest;
        return texture;
    };
    auto whiteTexel = std::make_shared<TextureImage>();
    whiteTexel->width = 1;
    whiteTexel->height = 1;
    whiteTexel->defined = true;
    whiteTexel->pixels = {255, 255, 255, 255};
    const auto white = nearest(whiteTexel);
    std::uint32_t name = 0;
    const auto base = effects.RegisterTexture(++name, RadarRendererGpu::TextureRole::World, white, nullptr);
    for (const auto internal : {InternalFormat::RGBA8, InternalFormat::RGB10A2}) {
        const bool packed = internal == InternalFormat::RGB10A2;
        auto image = std::make_shared<TextureImage>();
        image->width = static_cast<int>(kTexels);
        image->height = 1;
        image->defined = true;
        image->internal = internal;
        for (const auto& light : kLight) {
            std::uint32_t texel = packed ? 3u << 30 : 255u << 24;
            for (std::size_t color = 0; color < light.size(); ++color) {
                const int value = packed ? light[color] : (light[color] * kFullByte + kFullLight / 2) / kFullLight;
                texel |= static_cast<std::uint32_t>(value) << color * (packed ? 10 : 8);
            }
            for (const int shift : {0, 8, 16, 24}) {
                image->pixels.push_back(static_cast<unsigned char>(texel >> shift));
            }
        }
        const auto page = nearest(image);
        CseRadarMapDraw draw{};
        draw.indexCount = static_cast<std::uint32_t>(kIndices.size());
        draw.base = base;
        draw.lightmap = effects.RegisterTexture(++name, RadarRendererGpu::TextureRole::World, page, nullptr);
        draw.textureFlags = CSE_RADAR_MAP_USE_BASE | CSE_RADAR_MAP_USE_LIGHTMAP;
        const CseRadarMapPass pass{0, 0, 1, 1, 0, 2, 0, 1, CSE_RADAR_DEPTH_TOPMOST, 1};
        CseRadarMapImageBuild build{};
        build.size = sizeof(build);
        build.rendererEpoch = kEpoch;
        build.tone = CSE_RADAR_TONE_FLAT;
        build.vertexCount = static_cast<std::uint32_t>(vertices.size());
        build.indexCount = draw.indexCount;
        build.drawCount = 1;
        build.passCount = 1;
        build.vertices = vertices.data();
        build.indices = kIndices.data();
        build.draws = &draw;
        build.passes = &pass;
        CseRadarTexture map{};
        CHECK(effects.BuildMapImage(build, map) == CSE_RADAR_OK);
        CHECK(session.Render(frame, error));
        CHECK(effects.DrawMapTexture(WholeMap(kSide, kEpoch, map), raster) == CSE_RADAR_OK);
        for (std::size_t texel = 0; texel < kTexels; ++texel) {
            const int x = static_cast<int>(texel * 2 + 1) * kSide / static_cast<int>(kTexels * 2);
            std::array<unsigned char, 4> pixel{};
            CHECK(session.ReadPixels(x, kSide / 2, 1, 1, 4, 1, pixel.data(), error));
            for (std::size_t color = 0; color < kColors; ++color) {
                const int expected = (kLight[texel][color] * kFullByte + kFullLight / 2) / kFullLight;
                CHECK(std::abs(pixel[color] - expected) <= kTolerance);
            }
        }
        CHECK(effects.ReleaseImage(map) == CSE_RADAR_OK);
    }
}

// A stock map has thousands of polygons. One upload has to serve all of them, because every buffer costs at least
// 64 KiB on Direct3D 12, and neighbors with the same textures have to share a draw.
void ManyMapPolygons() {
    constexpr int kSide = CSE_RADAR_MAP_IMAGE_SIZE;
    constexpr int kColumns = 128;
    constexpr int kRows = 64;
    constexpr unsigned kPolygons = kColumns * kRows;
    constexpr int kCellWidth = kSide / kColumns;
    constexpr int kCellHeight = kSide / kRows;
    constexpr int kRedStep = 2;
    constexpr int kGreenStep = 4;
    constexpr int kFullColor = 255;
    constexpr int kTolerance = 1;
    constexpr std::size_t kChannels = 4;
    constexpr std::uint64_t kEpoch = 9;
    constexpr std::array<std::uint32_t, 6> kCorners{{0, 1, 2, 0, 2, 3}};
    // The clear and the final tone pass.
    constexpr std::uint64_t kFixedPasses = 2;
    // The map geometry and the quad of the tone pass.
    constexpr std::uint64_t kGeometryUploads = 2;
    std::string error;
    GpuSession session;
    CHECK(fixture::OpenSession(session, nullptr, error));
    CHECK(session.Resize(kSide, kSide, 1, error));
    session.EnableDiagnostics(true);
    RadarRendererGpu effects(session, kEpoch);
    std::vector<std::shared_ptr<TextureObject>> objects;
    const auto registerColor = [&](std::vector<unsigned char> pixels) {
        auto image = std::make_shared<TextureImage>();
        image->width = 1;
        image->height = 1;
        image->defined = true;
        image->pixels = std::move(pixels);
        auto object = std::make_shared<TextureObject>();
        object->levels[0] = image;
        object->sampler.minification = Filter::Nearest;
        object->sampler.magnification = Filter::Nearest;
        objects.push_back(object);
        return effects.RegisterTexture(static_cast<std::uint32_t>(objects.size()),
            RadarRendererGpu::TextureRole::World, object, nullptr);
    };
    const CseRadarTexture yellow = registerColor({kFullColor, kFullColor, 0, kFullColor});
    const CseRadarTexture white = registerColor({kFullColor, kFullColor, kFullColor, kFullColor});
    std::vector<CseRadarMapVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<CseRadarMapDraw> draws;
    for (int row = 0; row < kRows; ++row) {
        for (int column = 0; column < kColumns; ++column) {
            CseRadarMapDraw draw{};
            draw.firstIndex = static_cast<std::uint32_t>(indices.size());
            draw.indexCount = static_cast<std::uint32_t>(kCorners.size());
            for (const auto corner : kCorners) {
                indices.push_back(static_cast<std::uint32_t>(vertices.size()) + corner);
            }
            draws.push_back(draw);
            for (std::size_t corner = 0; corner < 4; ++corner) {
                CseRadarMapVertex vertex{};
                vertex.position[0] = static_cast<float>(column + (corner == 1 || corner == 2 ? 1 : 0));
                vertex.position[1] = static_cast<float>(row + (corner >= 2 ? 1 : 0));
                vertex.position[2] = 1;
                vertex.color[0] = static_cast<float>(column * kRedStep) / kFullColor;
                vertex.color[1] = static_cast<float>(row * kGreenStep) / kFullColor;
                vertex.color[2] = 1;
                vertex.color[3] = 1;
                vertices.push_back(vertex);
            }
        }
    }
    CseRadarMapPass pass{0, 0, kColumns, kRows, 0, 2, 0, kPolygons, CSE_RADAR_DEPTH_TOPMOST, 1};
    CseRadarMapImageBuild build{};
    build.size = sizeof(build);
    build.rendererEpoch = kEpoch;
    build.tone = CSE_RADAR_TONE_FLAT;
    build.vertexCount = static_cast<std::uint32_t>(vertices.size());
    build.indexCount = static_cast<std::uint32_t>(indices.size());
    build.drawCount = kPolygons;
    build.passCount = 1;
    build.vertices = vertices.data();
    build.indices = indices.data();
    build.draws = draws.data();
    build.passes = &pass;
    FrameSnapshot frame;
    frame.info.width = kSide;
    frame.info.height = kSide;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor;
    frame.events.push_back(clear);
    RasterState raster;
    raster.viewport = {{0, 0, kSide, kSide}};
    std::vector<unsigned char> pixels(static_cast<std::size_t>(kSide) * kSide * kChannels);
    // The first build uploads the renderer's white texture. The last one changes the texture at every polygon, which
    // binds more samplers in one submission than a Direct3D 12 heap holds.
    for (const bool textured : {false, false, true}) {
        for (std::size_t index = 0; index < draws.size(); ++index) {
            draws[index].base = textured ? (index % 2 ? yellow : white) : CseRadarTexture{};
            draws[index].textureFlags = textured ? CSE_RADAR_MAP_USE_BASE : 0;
        }
        const auto before = session.Diagnostics();
        CseRadarTexture image{};
        CHECK(effects.BuildMapImage(build, image) == CSE_RADAR_OK);
        const auto& after = session.Diagnostics();
        const std::uint64_t textures = objects.size();
        CHECK(after.copyPasses - before.copyPasses <= kGeometryUploads + textures);
        CHECK(after.streamAllocations - before.streamAllocations <= kGeometryUploads);
        CHECK(after.renderPasses - before.renderPasses == kFixedPasses + (textured ? kPolygons : 1));
        CHECK(session.Render(frame, error));
        CHECK(effects.DrawMapTexture(WholeMap(kSide, kEpoch, image), raster) == CSE_RADAR_OK);
        CHECK(session.ReadPixels(0, 0, kSide, kSide, static_cast<unsigned>(kChannels), 1, pixels.data(), error));
        for (unsigned index = 0; index < kPolygons; ++index) {
            const int column = static_cast<int>(index) % kColumns;
            const int row = static_cast<int>(index) / kColumns;
            const int x = column * kCellWidth + kCellWidth / 2;
            const int y = kSide - 1 - (row * kCellHeight + kCellHeight / 2);
            const auto* pixel = &pixels[(static_cast<std::size_t>(y) * kSide + x) * kChannels];
            CHECK(std::abs(int(pixel[0]) - column * kRedStep) <= kTolerance);
            CHECK(std::abs(int(pixel[1]) - row * kGreenStep) <= kTolerance);
            CHECK(std::abs(int(pixel[2]) - (textured && index % 2 ? 0 : kFullColor)) <= kTolerance);
        }
        CHECK(effects.ReleaseImage(image) == CSE_RADAR_OK);
    }
}

}

int main() {
    std::string error;
    CHECK(SDL_Init(SDL_INIT_VIDEO));
    SDL_SetAssertionHandler([](const SDL_AssertData* assertion, void*) {
        std::cerr << assertion->condition << '\n';
        return SDL_ASSERTION_ABORT;
    }, nullptr);
    ManyMapPolygons();
    LightPages();
    GpuSession session;
    CHECK(fixture::OpenSession(session, nullptr, error));
    CHECK(session.Resize(64, 64, 4, error));
    session.EnableDiagnostics(true);
    FrameSnapshot frame;
    frame.info.width = 64;
    frame.info.height = 64;
    FrameEvent clear;
    clear.kind = FrameEventKind::Clear;
    clear.clear.mask = kClearColor | kClearDepth;
    clear.clear.color = {{0, 0, 0, 1}};
    frame.events.push_back(clear);
    CHECK(session.Render(frame, error));
    RadarRendererGpu effects(session, 7);
    RasterState raster;
    raster.viewport = {{0, 0, 64, 64}};
    raster.enabled[static_cast<std::size_t>(Capability::AlphaTest)] = true;
    raster.alphaFunction = Compare::Greater;
    raster.alphaReference = 0.9f;
    CseRadarPrimitiveVertex vertices[4]{};
    const float positions[4][2] = {{0, 0}, {64, 0}, {64, 64}, {0, 64}};
    for (unsigned index = 0; index < 4; ++index) {
        vertices[index].position[0] = positions[index][0];
        vertices[index].position[1] = positions[index][1];
        vertices[index].shape[0] = CSE_RADAR_PRIMITIVE_DISC;
        vertices[index].shape[1] = 1.2f;
        vertices[index].shape[2] = 20;
        vertices[index].center[0] = 32;
        vertices[index].center[1] = 32;
        vertices[index].color[0] = 1;
        vertices[index].color[3] = 0.5f;
    }
    CseRadarPrimitiveBatch batch{};
    batch.size = sizeof(batch);
    batch.rendererEpoch = 7;
    batch.hud = {64, 64};
    batch.quadCount = 1;
    batch.vertices = vertices;
    CHECK(effects.DrawPrimitiveQuads(batch, raster) == CSE_RADAR_OK);
    std::vector<unsigned char> pixels(64 * 64 * 4);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(32 * 64 + 32) * 4] >= 127);
    CHECK(pixels[0] == 0);
    batch.rendererEpoch = 6;
    CHECK(effects.DrawPrimitiveQuads(batch, raster) == CSE_RADAR_STALE_EPOCH);
    batch.rendererEpoch = 7;
    batch.reserved = 1;
    CHECK(effects.DrawPrimitiveQuads(batch, raster) == CSE_RADAR_INVALID_ARGUMENT);
    CHECK(session.Render(frame, error));
    CseRadarMaskRingDraw ring{};
    ring.size = sizeof(ring);
    ring.rendererEpoch = 7;
    ring.hud = {64, 64};
    ring.outer = {{32, 32}, 20, 1, CSE_RADAR_SHAPE_CIRCLE, 0};
    ring.innerRadius = 10;
    ring.color[1] = 1;
    ring.color[3] = 0.5f;
    CHECK(effects.DrawMaskRing(ring, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(32 * 64 + 47) * 4 + 1] == 0); // inherited alpha threshold rejects ring
    raster.enabled[static_cast<std::size_t>(Capability::AlphaTest)] = false;
    CHECK(effects.DrawMaskRing(ring, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(32 * 64 + 47) * 4 + 1] >= 127);
    CHECK(pixels[(32 * 64 + 32) * 4 + 1] == 0);

    auto image = std::make_shared<TextureImage>();
    image->width = 2;
    image->height = 2;
    image->defined = true;
    image->pixels = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    auto texture = std::make_shared<TextureObject>();
    texture->levels[0] = image;
    texture->sampler.minification = Filter::Nearest;
    texture->sampler.magnification = Filter::Nearest;
    // Imported engine textures can carry requests above the sampler limit.
    texture->sampler.requestedAnisotropy = 32;
    const auto sprite = effects.RegisterTexture(1, RadarRendererGpu::TextureRole::Sprite, texture, nullptr);
    CseRadarMapTextureDraw tile{};
    tile.size = sizeof(tile);
    tile.rendererEpoch = 7;
    tile.hud = {64, 64};
    tile.texture = sprite;
    tile.mode = CSE_RADAR_MAP_MASKED_OVERVIEW;
    tile.mask = {{32, 32}, 30, 1.5f, CSE_RADAR_SHAPE_CIRCLE, 0};
    std::fill(tile.modulation, tile.modulation + 4, 1.0f);
    tile.vertexCount = 4;
    tile.vertices[0] = {{0, 0}, {0, 0}};
    tile.vertices[1] = {{64, 0}, {0, 1}};
    tile.vertices[2] = {{64, 64}, {1, 1}};
    tile.vertices[3] = {{0, 64}, {1, 0}};
    CHECK(session.Render(frame, error));
    CHECK(effects.DrawMapTexture(tile, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[0] == 0);
    CHECK(pixels[(47 * 64 + 16) * 4] > 120); // top left = red
    CHECK(pixels[(47 * 64 + 48) * 4 + 2] > 120); // top right = blue, TriAPI UV order

    auto crossed = tile;
    crossed.vertexCount = 5;
    constexpr float kStarStep = 2.51327412287f;
    for (unsigned index = 0; index < crossed.vertexCount; ++index) {
        crossed.vertices[index].position[0] = 32 + 20 * std::cos(index * kStarStep);
        crossed.vertices[index].position[1] = 32 + 20 * std::sin(index * kStarStep);
    }
    CHECK(effects.DrawMapTexture(crossed, raster) == CSE_RADAR_INVALID_ARGUMENT);

    CseRadarMapVertex mesh[6]{};
    const float triangles[6][3] = {{0, 0, 1}, {1, 0, 1}, {0, 1, 1}, {0, 0, 2}, {1, 0, 2}, {0, 1, 2}};
    for (unsigned index = 0; index < 6; ++index) {
        std::copy(triangles[index], triangles[index] + 3, mesh[index].position);
        mesh[index].color[index < 3 ? 0 : 1] = 1;
        mesh[index].color[3] = 0.5f;
    }
    const uint32_t indices[] = {0, 1, 2, 3, 4, 5};
    CseRadarMapDraw meshDraw{};
    meshDraw.indexCount = 6;
    CseRadarMapPass meshPass{0, 0, 1, 1, 0, 3, 0, 1, CSE_RADAR_DEPTH_TOPMOST, 1};
    CseRadarMapImageBuild build{};
    build.size = sizeof(build);
    build.rendererEpoch = 7;
    build.vertexCount = 6;
    build.indexCount = 6;
    build.drawCount = 1;
    build.passCount = 1;
    build.vertices = mesh;
    build.indices = indices;
    build.draws = &meshDraw;
    build.passes = &meshPass;
    CseRadarTexture generated{};
    CHECK(effects.BuildMapImage(build, generated) == CSE_RADAR_OK);
    effects.BeginSmokedFrame(); // Owned images survive borrowed-resource retirement.
    tile.texture = generated;
    tile.mode = CSE_RADAR_MAP_PREMULTIPLIED_IMAGE;
    tile.mask.shape = CSE_RADAR_SHAPE_SQUARE;
    tile.mask.radius = 64;
    CHECK(session.Render(frame, error));
    CHECK(effects.DrawMapTexture(tile, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(47 * 64 + 16) * 4] == 0);
    CHECK(pixels[(47 * 64 + 16) * 4 + 1] > 90); // topmost green, premultiplied once
    CHECK(effects.ReleaseImage(sprite) == CSE_RADAR_INVALID_TEXTURE);
    CHECK(effects.ReleaseImage(generated) == CSE_RADAR_OK);
    CHECK(effects.ReleaseImage(generated) == CSE_RADAR_INVALID_TEXTURE);
    CHECK(effects.DrawMapTexture(tile, raster) == CSE_RADAR_INVALID_TEXTURE);
    cse::ui::BackdropRect panel{0, 0, 64, 64};
    cse::ui::BackdropStyle glass{1, 1, 0};
    effects.BeginSmokedFrame();
    CHECK(!effects.DrawSmoked(panel, panel, 64, 64, glass, 8, raster));
    frame.events[0].clear.color = {{1, 0, 0, 1}};
    auto half = frame.events[0];
    half.clear.color = {{0, 0, 1, 1}};
    half.clear.scissorEnabled = true;
    half.clear.scissor = {{32, 0, 32, 64}};
    frame.events.push_back(half);
    CHECK(session.Render(frame, error));
    CHECK(effects.CaptureSmoked(0, 0, 64, 64));
    frame.events.resize(1);
    frame.events[0].clear.color = {{0, 1, 0, 1}};
    CHECK(session.Render(frame, error));
    CHECK(effects.DrawSmoked(panel, panel, 64, 64, glass, 8, raster));
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(32 * 64 + 32) * 4] > 50);
    CHECK(pixels[(32 * 64 + 32) * 4 + 2] > 50);
    CHECK(pixels[(32 * 64 + 32) * 4 + 1] == 0); // captured pre-HUD scene, not green foreground
    CHECK(pixels[1] == 255); // rounded corner preserves foreground
    CseRadarBackdropDraw backdrop{};
    backdrop.size = sizeof(backdrop);
    backdrop.rendererEpoch = 7;
    backdrop.hud = {64, 64};
    backdrop.extent = 64;
    backdrop.shape = CSE_RADAR_SHAPE_SQUARE;
    backdrop.darken = 0.35f;
    backdrop.opacity = 1;
    CHECK(session.Render(frame, error));
    CHECK(effects.DrawRadarBackdrop(backdrop, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(32 * 64 + 32) * 4 + 1] >= 88 && pixels[(32 * 64 + 32) * 4 + 1] <= 90);
    // The odd-sized, off-center crop must sample only the capture rectangle.
    // Surround it with a bright contrasting color to expose clamped-edge bleed.
    {
        constexpr int kX = 9;
        constexpr int kY = 11;
        constexpr int kExtent = 37;
        constexpr int kGlY = 64 - kY - kExtent;
        auto crop = frame;
        crop.events[0].clear.color = {{1, 0, 1, 1}};
        auto interior = crop.events[0];
        interior.clear.color = {{0, 1, 0, 1}};
        interior.clear.scissorEnabled = true;
        interior.clear.scissor = {{kX, kGlY, kExtent, kExtent}};
        crop.events.push_back(interior);
        CHECK(session.Render(crop, error));
        auto croppedBackdrop = backdrop;
        croppedBackdrop.x = kX;
        croppedBackdrop.y = kY;
        croppedBackdrop.extent = kExtent;
        croppedBackdrop.darken = 1;
        const auto passes = session.Diagnostics().renderPasses;
        const auto copies = session.Diagnostics().copyPasses;
        CHECK(effects.DrawRadarBackdrop(croppedBackdrop, raster) == CSE_RADAR_OK);
        CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
        for (int y = kGlY; y < kGlY + kExtent; ++y) {
            for (int x = kX; x < kX + kExtent; ++x) {
                const auto pixel = (y * 64 + x) * 4;
                CHECK(pixels[pixel] == 0 && pixels[pixel + 1] == 255 && pixels[pixel + 2] == 0);
            }
        }
        CHECK(pixels[0] == 255 && pixels[1] == 0 && pixels[2] == 255);
        // Resolve, downsample, two blur directions, draw the effect, and resolve for readback.
        CHECK(session.Diagnostics().renderPasses - passes == 6);
        // Only overlay vertices stream after filter geometry has warmed up. Readback is the other copy.
        CHECK(session.Diagnostics().copyPasses - copies == 2);
    }
    // Recycled engine names must never recycle the service identity.
    auto firstGeneration = std::make_shared<TextureObject>(*texture);
    firstGeneration->generation = 10;
    const auto oldSprite = effects.RegisterTexture(99, RadarRendererGpu::TextureRole::Sprite, firstGeneration, nullptr);
    auto nextGeneration = std::make_shared<TextureObject>(*firstGeneration);
    nextGeneration->generation = 11;
    const auto newSprite = effects.RegisterTexture(99, RadarRendererGpu::TextureRole::Sprite, nextGeneration, nullptr);
    CHECK(oldSprite.serial != newSprite.serial);
    tile.texture = oldSprite;
    tile.mode = CSE_RADAR_MAP_MASKED_OVERVIEW;
    CHECK(effects.DrawMapTexture(tile, raster) == CSE_RADAR_INVALID_TEXTURE);
    batch.reserved = 0;
    vertices[0].shape[2] = -1;
    CHECK(effects.DrawPrimitiveQuads(batch, raster) == CSE_RADAR_INVALID_ARGUMENT);
    vertices[0].shape[2] = 20;
    vertices[1].shape[2] = 21;
    CHECK(effects.DrawPrimitiveQuads(batch, raster) == CSE_RADAR_INVALID_ARGUMENT);
    vertices[1].shape[2] = 20;

    // Glyph coverage and black baked shadows use atlas alpha and red independently.
    auto glyphImage = std::make_shared<TextureImage>(*image);
    glyphImage->pixels = {255, 255, 255, 128, 0, 0, 0, 128, 255, 255, 255, 128, 0, 0, 0, 128};
    auto glyphTexture = std::make_shared<TextureObject>(*texture);
    glyphTexture->levels[0] = glyphImage;
    batch.atlas = effects.RegisterTexture(100, RadarRendererGpu::TextureRole::Glyph, glyphTexture, nullptr);
    for (unsigned index = 0; index < 4; ++index) {
        vertices[index].shape[0] = CSE_RADAR_PRIMITIVE_GLYPH;
        vertices[index].shape[1] = 0;
        vertices[index].shape[2] = 0;
        vertices[index].color[3] = 1;
        vertices[index].triangle[0] = positions[index][0] / 64;
        vertices[index].triangle[1] = positions[index][1] / 64;
    }
    frame.events[0].clear.color = {{0, 1, 0, 1}};
    CHECK(session.Render(frame, error));
    CHECK(effects.DrawPrimitiveQuads(batch, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(32 * 64 + 16) * 4] >= 127 && pixels[(32 * 64 + 16) * 4 + 1] >= 126);
    CHECK(pixels[(32 * 64 + 48) * 4] == 0 && pixels[(32 * 64 + 48) * 4 + 1] >= 126);

    // A later floor clears depth while preserving previous color, with final tone applied only once.
    CseRadarMapDraw floorDraws[2]{};
    floorDraws[0].firstIndex = 3;
    floorDraws[0].indexCount = 3;
    floorDraws[1].indexCount = 3;
    CseRadarMapPass floorPasses[2] = {meshPass, meshPass};
    floorPasses[1].firstDraw = 1;
    floorPasses[1].clearColor = 0;
    build.draws = floorDraws;
    build.drawCount = 2;
    build.passes = floorPasses;
    build.passCount = 2;
    build.tone = CSE_RADAR_TONE_TEXTURED;
    CHECK(effects.BuildMapImage(build, generated) == CSE_RADAR_OK);
    effects.BeginSmokedFrame(); // Owned images survive borrowed-resource retirement.
    tile.texture = generated;
    tile.mode = CSE_RADAR_MAP_PREMULTIPLIED_IMAGE;
    tile.alphaAa = 1;
    frame.events[0].clear.color = {{0, 0, 0, 1}};
    CHECK(session.Render(frame, error));
    CHECK(effects.DrawMapTexture(tile, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(47 * 64 + 16) * 4] > 95); // later lower red layer wins
    CHECK(pixels[(47 * 64 + 16) * 4 + 1] < 30); // only final shadow lift, no earlier green
    CHECK(effects.ReleaseImage(generated) == CSE_RADAR_OK);
    build.passes = &meshPass;
    build.passCount = 1;
    build.draws = &meshDraw;
    build.drawCount = 1;
    meshPass.depthOrder = CSE_RADAR_DEPTH_BOTTOMMOST;
    CHECK(effects.BuildMapImage(build, generated) == CSE_RADAR_OK);
    effects.BeginSmokedFrame(); // Owned images survive borrowed-resource retirement.
    tile.texture = generated;
    CHECK(session.Render(frame, error));
    CHECK(effects.DrawMapTexture(tile, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(47 * 64 + 16) * 4] > 95);
    CHECK(pixels[(47 * 64 + 16) * 4 + 1] < 30); // bottommost red wins even when higher green is submitted last
    CHECK(effects.ReleaseImage(generated) == CSE_RADAR_OK);

    // Independent base/lightmap modulation: white vertex * red base * blue lightmap = black.
    auto baseImage = std::make_shared<TextureImage>(*image);
    baseImage->pixels = {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255};
    auto lightImage = std::make_shared<TextureImage>(*image);
    lightImage->pixels = {0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255};
    auto baseTexture = std::make_shared<TextureObject>(*texture);
    auto lightTexture = std::make_shared<TextureObject>(*texture);
    baseTexture->levels[0] = baseImage;
    lightTexture->levels[0] = lightImage;
    const auto baseHandle = effects.RegisterTexture(201, RadarRendererGpu::TextureRole::World, baseTexture, nullptr);
    const auto lightHandle = effects.RegisterTexture(202, RadarRendererGpu::TextureRole::World, lightTexture, nullptr);
    for (auto& vertex : mesh) {
        std::fill(vertex.color, vertex.color + 4, 1.0f);
    }
    build.tone = CSE_RADAR_TONE_FLAT;
    meshDraw.base = baseHandle;
    meshDraw.textureFlags = CSE_RADAR_MAP_USE_BASE;
    for (unsigned light = 0; light < 2; ++light) {
        if (light) {
            meshDraw.lightmap = lightHandle;
            meshDraw.textureFlags |= CSE_RADAR_MAP_USE_LIGHTMAP;
        }
        CHECK(effects.BuildMapImage(build, generated) == CSE_RADAR_OK);
        tile.texture = generated;
        CHECK(session.Render(frame, error));
        CHECK(effects.DrawMapTexture(tile, raster) == CSE_RADAR_OK);
        CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
        CHECK(light ? pixels[(47 * 64 + 16) * 4] == 0 : pixels[(47 * 64 + 16) * 4] > 190);
        CHECK(pixels[(47 * 64 + 16) * 4 + 1] == 0 && pixels[(47 * 64 + 16) * 4 + 2] == 0);
        CHECK(effects.ReleaseImage(generated) == CSE_RADAR_OK);
    }

    // Shape 10 combines overlapping marker images before one straight-alpha composite.
    batch.atlas = {};
    for (auto& vertex : vertices) {
        std::fill(vertex.triangle, vertex.triangle + 4, 0.0f);
        std::fill(vertex.triangle2, vertex.triangle2 + 4, 0.0f);
        vertex.shape[0] = CSE_RADAR_PRIMITIVE_PLAYER_FADE;
        vertex.shape[1] = 1.2f;
        vertex.shape[2] = 12;
        vertex.shape[3] = 0.5f;
        vertex.center[0] = 32;
        vertex.center[1] = 32;
        vertex.center[2] = 32;
        vertex.center[3] = 32;
        vertex.color[3] = 0.5f;
        vertex.triangle2[1] = 0.5f;
        vertex.triangle2[2] = 0.5f;
    }
    frame.events[0].clear.color = {{0, 0, 0, 1}};
    CHECK(session.Render(frame, error));
    CHECK(effects.DrawPrimitiveQuads(batch, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(32 * 64 + 32) * 4] >= 127 && pixels[(32 * 64 + 32) * 4] <= 128);

    // Cone forward decay uses SRC_ALPHA / ONE rather than source-over blending.
    for (auto& vertex : vertices) {
        vertex.shape[0] = CSE_RADAR_PRIMITIVE_CONE;
        vertex.shape[1] = 1.5f;
        vertex.shape[2] = 0;
        vertex.shape[3] = 40;
        vertex.center[0] = 12;
        vertex.center[1] = 32;
        vertex.center[2] = 1;
        vertex.center[3] = 0;
        vertex.color[3] = 1;
        vertex.triangle2[1] = 0;
        vertex.triangle2[2] = 0.6f;
    }
    batch.blend = CSE_RADAR_BLEND_ADDITIVE_ALPHA;
    frame.events[0].clear.color = {{0.2f, 0, 0, 1}};
    CHECK(session.Render(frame, error));
    CHECK(effects.DrawPrimitiveQuads(batch, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    const int expectedCone = int((0.2f + std::exp(-3.5f * 10.5f / 40.0f)) * 255);
    CHECK(std::abs(int(pixels[(31 * 64 + 22) * 4]) - expectedCone) <= 2);
    CHECK(pixels[(31 * 64 + 8) * 4] == 51);

    // Accepted draws keep their immutable version; subsequent calls resolve the current logical image.
    TextureStore store;
    LegacyState state;
    CHECK(store.Bind(state, TextureTarget::Texture2D, 101) == Status::Ok);
    TextureUpload upload;
    upload.width = 1;
    upload.height = 1;
    upload.bytes = {255, 0, 0, 255};
    CHECK(store.Upload(state, TextureTarget::Texture2D, upload, {}, false) == Status::Ok);
    CHECK(store.Parameter(state, TextureTarget::Texture2D, TextureParameter::MinFilter, int(Filter::Nearest)) == Status::Ok);
    effects.SetTextureSource(&store, &state, nullptr);
    tile.texture = effects.RegisterTexture(101, RadarRendererGpu::TextureRole::Sprite,
        store.Bound(state, TextureTarget::Texture2D), nullptr);
    tile.mode = CSE_RADAR_MAP_PLAIN_OVERVIEW;
    tile.mask = {};
    tile.alphaAa = 0;
    CHECK(session.Render(frame, error));
    CHECK(effects.DrawMapTexture(tile, raster) == CSE_RADAR_OK);
    upload.bytes = {0, 255, 0, 255};
    CHECK(store.Upload(state, TextureTarget::Texture2D, upload, {}, false) == Status::Ok);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(32 * 64 + 32) * 4] == 255);
    CHECK(effects.DrawMapTexture(tile, raster) == CSE_RADAR_OK);
    CHECK(session.ReadPixels(0, 0, 64, 64, 4, 4, pixels.data(), error));
    CHECK(pixels[(32 * 64 + 32) * 4 + 1] == 255);
    store.Delete(state, {101});
    CHECK(effects.DrawMapTexture(tile, raster) == CSE_RADAR_INVALID_TEXTURE);
    effects.SetTextureSource(nullptr, nullptr, nullptr);

    // A real layered map carries 204,801 uint32 indices. Its expanded vertices exceed the 16 MiB limit of one draw,
    // but fit the one upload that serves the whole build.
    {
        constexpr std::uint32_t kMapIndices = 204801;
        constexpr std::uint32_t kFirstDrawIndices = 102399;
        constexpr std::uint32_t kOversizedDrawIndices = 190653;
        std::array<CseRadarMapVertex, 3> triangle{};
        triangle[0].position[0] = 0;
        triangle[1].position[0] = 1;
        triangle[2].position[1] = 1;
        for (auto& vertex : triangle) {
            vertex.position[2] = 1;
            vertex.color[0] = 1;
            vertex.color[3] = 1;
        }
        std::vector<std::uint32_t> manyIndices(kMapIndices);
        for (std::size_t index = 0; index < manyIndices.size(); ++index) {
            manyIndices[index] = static_cast<std::uint32_t>(index % triangle.size());
        }
        std::array<CseRadarMapDraw, 2> manyDraws{};
        manyDraws[0].indexCount = kFirstDrawIndices;
        manyDraws[1].firstIndex = kFirstDrawIndices;
        manyDraws[1].indexCount = kMapIndices - kFirstDrawIndices;
        CseRadarMapPass pass{0, 0, 1, 1, 0, 2, 0, 2, CSE_RADAR_DEPTH_TOPMOST, 1};
        CseRadarMapImageBuild large{};
        large.size = sizeof(large);
        large.rendererEpoch = 7;
        large.vertexCount = static_cast<std::uint32_t>(triangle.size());
        large.vertices = triangle.data();
        large.indexCount = kMapIndices;
        large.indices = manyIndices.data();
        large.drawCount = static_cast<std::uint32_t>(manyDraws.size());
        large.draws = manyDraws.data();
        large.passCount = 1;
        large.passes = &pass;
        CseRadarTexture largeImage{};
        CHECK(effects.BuildMapImage(large, largeImage) == CSE_RADAR_OK);
        CHECK(effects.ReleaseImage(largeImage) == CSE_RADAR_OK);
        manyDraws[0].indexCount = kOversizedDrawIndices;
        manyDraws[1].firstIndex = kOversizedDrawIndices;
        manyDraws[1].indexCount = kMapIndices - kOversizedDrawIndices;
        CHECK(effects.BuildMapImage(large, largeImage) == CSE_RADAR_INVALID_ARGUMENT);
        CHECK(largeImage.rendererEpoch == 0 && largeImage.serial == 0);
        // Draws may share indices, so few of them can expand to more than one upload holds.
        const auto drawsPerUpload = kMaximumStreamingBytes / (kFirstDrawIndices * sizeof(CseRadarPrimitiveVertex));
        CseRadarMapDraw shared{};
        shared.indexCount = kFirstDrawIndices;
        const std::vector<CseRadarMapDraw> sharedDraws(drawsPerUpload + 1, shared);
        large.drawCount = static_cast<std::uint32_t>(sharedDraws.size());
        large.draws = sharedDraws.data();
        pass.drawCount = large.drawCount;
        CHECK(effects.BuildMapImage(large, largeImage) == CSE_RADAR_INVALID_ARGUMENT);
        CHECK(largeImage.rendererEpoch == 0 && largeImage.serial == 0);
    }

    // Resize invalidates the pre-HUD cache; the next request/capture restores it at odd dimensions.
    CHECK(session.Resize(65, 63, 4, error));
    CHECK(!effects.DrawSmoked(panel, panel, 64, 64, glass, 8, raster));
    frame.info.width = 65;
    frame.info.height = 63;
    frame.events[0].clear.color = {{0, 0, 1, 0}};
    CHECK(session.Render(frame, error));
    CHECK(effects.CaptureSmoked(0, 0, 65, 63));
    frame.events[0].clear.color = {{0, 1, 0, 1}};
    CHECK(session.Render(frame, error));
    panel = {0, 0, 65, 63};
    const cse::ui::BackdropRect clippedPanel{8, 7, 40, 35};
    CHECK(effects.DrawSmoked(panel, clippedPanel, 65, 63, glass, 8, raster));
    pixels.resize(65 * 63 * 4);
    CHECK(session.ReadPixels(0, 0, 65, 63, 4, 4, pixels.data(), error));
    CHECK(pixels[(31 * 65 + 32) * 4 + 2] == 255); // captured alpha ignored
    CHECK(pixels[1] == 255); // explicit clip preserved
    // Effects and legacy packets retain order inside one pending command, even beyond the old
    // 64-effect streaming ring. Readback is the explicit submission boundary.
    CHECK(session.Finish(error));
    session.EnableDiagnostics(true);
    frame.events[0].clear.color = {{0, 0, 0, 1}};
    CHECK(session.Render(frame, error));
    const auto previousUploadBytes = session.Diagnostics().uploadBytes;
    const auto previousPasses = session.Diagnostics().renderPasses;
    for (unsigned index = 0; index < 130; ++index) {
        CHECK(effects.DrawSmoked(panel, clippedPanel, 65, 63, glass, 8, raster));
    }
    CHECK(session.Diagnostics().commandBuffers == 0);
    CHECK(session.Diagnostics().sceneResolves == 0);
    CHECK(session.Diagnostics().effectDraws == 130);
    CHECK(session.Diagnostics().renderPasses - previousPasses == 1);
    CHECK(session.Diagnostics().uploadBytes == previousUploadBytes);
    CHECK(session.ReadPixels(0, 0, 65, 63, 4, 4, pixels.data(), error));
    CHECK(session.Diagnostics().sceneResolves == 1);
    CHECK(session.Diagnostics().commandBuffers == 2); // frame + synchronous download
    CHECK(pixels[(31 * 65 + 32) * 4 + 2] == 255);
    // Texture-version uploads must force bounded prefix submissions even when effect geometry
    // is tiny. Earlier versions remain ordered while logical handles are replaced and reused.
    CHECK(session.Finish(error));
    session.EnableDiagnostics(true);
    constexpr unsigned kPressureTextureSide = 2048;
    constexpr unsigned kPressureTextureVersions = 10;
    for (unsigned version = 0; version < kPressureTextureVersions; ++version) {
        auto pressureImage = std::make_shared<TextureImage>();
        pressureImage->width = kPressureTextureSide;
        pressureImage->height = kPressureTextureSide;
        pressureImage->defined = true;
        pressureImage->pixels.resize(kPressureTextureSide * kPressureTextureSide * 4, 255);
        auto pressureObject = std::make_shared<TextureObject>();
        pressureObject->levels[0] = pressureImage;
        pressureObject->sampler.minification = Filter::Linear;
        auto pressureTile = tile;
        pressureTile.texture = effects.RegisterTexture(42, RadarRendererGpu::TextureRole::Sprite,
            pressureObject, nullptr);
        CHECK(effects.DrawMapTexture(pressureTile, raster) == CSE_RADAR_OK);
    }
    CHECK(session.Diagnostics().commandBuffers >= 1);
    CHECK(session.ReadPixels(32, 31, 1, 1, 4, 4, pixels.data(), error));
    CHECK(pixels[0] == 255 && pixels[1] == 255 && pixels[2] == 255);
    CHECK(session.Finish(error));
    session.EnableDiagnostics(true);
    frame.events[0].clear.color = {{0, 0, 1, 1}};
    CHECK(session.Render(frame, error));
    // A panel is one retained quad whatever its height; the outline, fade and material are uniforms, so style
    // changes reuse the quad instead of uploading new geometry.
    constexpr int kTallPanelHeight = 16384;
    const cse::ui::BackdropRect tallPanel{0, 0, 64, kTallPanelHeight};
    CHECK(effects.DrawSmoked(tallPanel, tallPanel, 64, kTallPanelHeight, glass, 8, raster));
    const auto tallUploadBytes = session.Diagnostics().uploadBytes;
    for (unsigned version = 0; version < 20; ++version) {
        const cse::ui::BackdropStyle tallStyle{0.8f + version * 0.001f, 1, 0};
        CHECK(effects.DrawSmoked(tallPanel, tallPanel, 64, kTallPanelHeight, tallStyle, 8, raster));
    }
    CHECK(session.Diagnostics().uploadBytes == tallUploadBytes);
    CHECK(session.ReadPixels(32, 31, 1, 1, 4, 4, pixels.data(), error));
    CHECK(pixels[0] == 0 && pixels[1] == 0 && pixels[2] == 255);
    std::cout << "Radar primitives, map layers, texture lifetime and blur pixels passed\n";
}
