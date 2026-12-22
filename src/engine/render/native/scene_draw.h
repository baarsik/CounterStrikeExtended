#pragma once

#include "gpu_capture.h"
#include <string>

namespace cse {
namespace render {

struct SceneTextureData {
    std::vector<std::shared_ptr<const TextureImage>> levels;
    std::array<float, 4> components{{1, 1, 0, 0}};
    bool incomplete = false;
};

struct alignas(16) SceneFragmentConstants {
    GpuFragmentConstants legacy;
    // width, height, rectangle, anisotropy; coordinates remain homogeneous until fragment shading.
    std::array<std::array<float, 4>, kTextureUnits> texture{};
    // wrap S, wrap T, minification, magnification; preserves GL_CLAMP border semantics.
    std::array<std::array<float, 4>, kTextureUnits> sampling{};
};
static_assert(sizeof(SceneFragmentConstants) == 240, "Offline production GPU fragment layout");

struct alignas(16) SceneVertexConstants {
    Matrix4 modelView;
    Matrix4 projection;
    std::array<Matrix4, kTextureUnits> textureMatrix;
    std::array<float, 4> color{{1, 1, 1, 1}};
    std::array<std::array<float, 4>, kTextureUnits> uvOffset{};
};
static_assert(sizeof(SceneVertexConstants) == 384, "Offline production GPU vertex layout");

constexpr std::size_t kQuadCorners = 4;
constexpr std::array<std::uint32_t, 6> kQuadIndices{{0, 1, 2, 0, 2, 3}};

struct SceneDrawData {
    SceneVertexConstants vertex;
    std::shared_ptr<const SurfaceMesh> mesh;
    SceneFragmentConstants fragment;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    Primitive topology = Primitive::Triangles;
    RasterState raster;
    bool discardedNonfinite = false;
    bool indexedQuads = false;
    // Canonical position and unit-zero UVs can be reconstructed by the compact vertex shader.
    bool compactSingleTexture = true;

    const std::vector<Vertex>& Vertices() const {
        return borrowedVertices ? *borrowedVertices : vertices;
    }
    const std::vector<std::uint32_t>& Indices() const {
        return borrowedIndices ? *borrowedIndices : indices;
    }

    std::size_t IndexCount() const {
        return indexedQuads ? Vertices().size() / kQuadCorners * kQuadIndices.size() : Indices().size();
    }

    // Borrowed only during synchronous encoding while the frame owns the packet.
    const std::vector<Vertex>* borrowedVertices = nullptr;
    const std::vector<std::uint32_t>* borrowedIndices = nullptr;
};

// Clamp a valid GL request without changing the retained sampler state.
float EffectiveAnisotropy(float requested);

// Preparation is transactional: output is unchanged on validation failure.
bool PrepareSceneTexture(const TextureObject& object, const std::shared_ptr<const SharedPalette>& palette,
    SceneTextureData& output, std::string& error);
enum class GeometryOwnership { Own, Borrow };

// Preparation is transactional. Borrow requires the source packet to stay alive and unchanged until encoding ends.
bool PrepareSceneDraw(const DrawPacket& draw, SceneDrawData& output, std::string& error,
    GeometryOwnership ownership = GeometryOwnership::Own);
// The session already owns a new result and discards it on failure.
bool PrepareSceneDrawInto(const DrawPacket& draw, SceneDrawData& fresh, std::string& error,
    GeometryOwnership ownership);
}
}
