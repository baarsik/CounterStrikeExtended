#pragma once

#include <SDL3/SDL.h>
#include <cstddef>
#include <map>

// Counters and failures that sdl_probe.cpp applies to the renderer's SDL calls. Every successful call reaches SDL.
namespace cse {
namespace render {
namespace fixture {

inline unsigned sceneDrawCalls = 0;
inline unsigned sceneIndexedDrawCalls = 0;
inline unsigned sceneIndexBindings = 0;
inline unsigned geometryUploads = 0;
inline bool countDepthAttachments = false;
inline unsigned depthAttachments = 0;
inline bool mixedGeometryBufferUsage = false;
// Fails the given upcoming GPU buffer allocation while nonzero.
inline unsigned buffersUntilFailure = 0;
// The same for shaders and graphics pipelines.
inline unsigned shadersUntilFailure = 0;
inline unsigned pipelinesUntilFailure = 0;
inline unsigned createdShaders = 0;
inline unsigned vertexSamplerBinds = 0;
// Texels written by texture uploads.
inline std::size_t uploadedTexels = 0;
// Creates depth targets that shaders cannot read, whatever the renderer asks for.
inline bool stripDepthSampling = false;
// The usage that the renderer asked for with its latest depth target.
inline SDL_GPUTextureUsageFlags createdDepthUsage = 0;
// Fills color targets whose old content a pass does not need with values that are not numbers. A shader that reads what
// no pass has drawn then shows it, and does not depend on what the memory held before.
inline bool poisonUndefinedColor = false;

struct TrackedTexture {
    // Differs for every texture. A new one can get the address of one that was released.
    unsigned number = 0;
    std::size_t bytes = 0;
    // The color that its creation names for Direct3D 12, which clears fast only to that one.
    SDL_FColor clear{};
};
// While it is on, trackedTextures holds the textures made since then that nobody has released, and a pass that clears
// one of them to another color than the named one fails. For tests that use the renderer on one thread only.
inline bool trackTextures = false;
inline std::map<SDL_GPUTexture*, TrackedTexture> trackedTextures;

struct SceneBindings {
    unsigned pipelines = 0;
    unsigned samplers = 0;
    unsigned singleSamplerBinds = 0;
    unsigned vertexUniforms = 0;
    unsigned fragmentUniforms = 0;
};
inline SceneBindings sceneBindings;

// Narrow link seam around presentation allocation and command retirement. All successful calls use real SDL.
struct PresentationProbe {
    bool active = false;
    bool mismatch = false;
    bool zeroWindowPixels = false;
    bool noSwapchainTexture = false;
    // Model a prefetched drawable that is not ready yet.
    bool prefetchNotReady = false;
    // Report the window hidden and occluded, as SDL does after a missed window notification.
    bool staleWindowFlags = false;
    unsigned allocationsUntilFailure = 0;
    unsigned swapchainCalls = 0;
    // Acquisitions that skip rather than wait, and those that returned a prefetched drawable.
    unsigned nonblockingCalls = 0;
    unsigned nonblockingAcquisitions = 0;
    // Submissions already made when the latest drawable wait began.
    unsigned submissionsBeforeAcquire = 0;
    unsigned acquisitions = 0;
    unsigned cancellations = 0;
    unsigned submissions = 0;
    // Scaled or exact color copies, whichever way the backend makes them.
    unsigned blits = 0;
    unsigned clears = 0;
    unsigned fullOverwrites = 0;
};
inline PresentationProbe presentationProbe;

}
}
}
