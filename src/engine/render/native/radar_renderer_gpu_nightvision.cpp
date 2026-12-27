#include "../../night_vision_policy.h"
#include "radar_renderer_gpu_internal.h"

// Phosphor night vision: the pass chain of night_vision_gl.cpp on the effect owner's targets.
// Uniform packing (the shaders repeat this table above the night vision functions; depth stays zero because
// RadarVertex reads it):
//   effects    = {kTargetBrightness * 2^EV, kMinimumGain, kMaximumGain, kToneShoulder} (bright, composite)
//              = {fadeLuminance, fadeOpacity, reset, holdFade} (adapt)
//   effectMode = {effect, brightenWeight, darkenWeight, style} (adapt)
//              = {effect, fadeGlow, darkenWeight, style} (composite)
//   color      = {shadow.rgb, kGrainStrength * grainScale}
//   fade       = {mid.rgb, kHaloStrength}
//   clip       = {high.rgb, kVignetteStrength}
//   alpha      = {kHaloThreshold, grainSeed, kSoftness, kGrainFloor}
// kRampMidpoint, kVignetteStart, kMinimumMeasure, kCenter, the grain gain share and hash constants and the Rec. 709
// weights are shader constants there; the oracle and gl-parity fixtures catch any drift.

namespace cse {
namespace render {
namespace {
namespace nv = nightvision;

// The halo and the brightness measurement start from a quarter-resolution copy of the scene.
constexpr unsigned kDownsample = 4;
// The measurement chain halves the quarter copy until one texel remains.
constexpr unsigned kMeasureReduction = 2;
// The halo reuses RadarFilter's 33-tap Gaussian (effects.z = 0), whose radius and sigma are fixed in the shader.
constexpr int kRadarFilterRadius = 16;
constexpr float kRadarFilterSigma = 6.0f;
static_assert(nv::kHaloRadius == kRadarFilterRadius && nv::kHaloSigmaTexels == kRadarFilterSigma,
    "The night vision halo must match the RadarFilter Gaussian");
constexpr SDL_GPUTextureUsageFlags kTargetUsage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
constexpr unsigned kAdaptedSide = 1;
// Private passes map the unit quad onto the whole target: x to [-1, 1], y to [1, -1].
constexpr std::array<float, 4> kPrivateTransform{{2, -2, -1, 1}};

unsigned Reduced(unsigned size, unsigned factor) {
    return (size + factor - 1) / factor;
}

struct RampColors {
    nv::Rgb shadow;
    nv::Rgb mid;
    nv::Rgb high;
};

RampColors RampFor(nv::Style style) {
    if (style == nv::Style::WhitePhosphor) {
        return {nv::kWhiteShadow, nv::kWhiteMid, nv::kWhiteHigh};
    }
    return {nv::kGreenShadow, nv::kGreenMid, nv::kGreenHigh};
}

Uniforms NightVisionUniforms(const nv::Frame& frame) {
    const RampColors ramp = RampFor(frame.style);
    Uniforms uniforms;
    uniforms.transform = kPrivateTransform;
    uniforms.effects = {{nv::kTargetBrightness * std::exp2(frame.exposureEv), nv::kMinimumGain, nv::kMaximumGain,
        nv::kToneShoulder}};
    uniforms.effectMode = {{0, frame.brightenWeight, frame.darkenWeight, static_cast<float>(frame.style)}};
    uniforms.color = {{ramp.shadow.r, ramp.shadow.g, ramp.shadow.b, nv::kGrainStrength * frame.grainScale}};
    uniforms.fade = {{ramp.mid.r, ramp.mid.g, ramp.mid.b, nv::kHaloStrength}};
    uniforms.clip = {{ramp.high.r, ramp.high.g, ramp.high.b, nv::kVignetteStrength}};
    uniforms.alpha = {{nv::kHaloThreshold, frame.grainSeed, nv::kSoftness, nv::kGrainFloor}};
    return uniforms;
}

bool Reduce(GpuSession& session, SDL_GPUTexture* source, unsigned sourceWidth, unsigned sourceHeight,
    SDL_GPUTexture* destination, unsigned destinationWidth, unsigned destinationHeight, std::string& error) {
    SDL_GPUBlitInfo blit{};
    blit.source.texture = source;
    blit.source.w = sourceWidth;
    blit.source.h = sourceHeight;
    blit.destination.texture = destination;
    blit.destination.w = destinationWidth;
    blit.destination.h = destinationHeight;
    blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
    blit.filter = SDL_GPU_FILTER_LINEAR;
    return session.Blit(blit, sourceWidth, sourceHeight, kEffectColorFormat, error);
}
} // namespace

void RadarRendererGpu::Impl::ReleaseNightVision() {
    auto& state = nightVision;
    Release(state.scene);
    Release(state.quarter);
    Release(state.haloA);
    Release(state.haloB);
    for (auto& level : state.measureChain) {
        Release(level);
    }
    for (auto& adapted : state.adapted) {
        Release(adapted);
    }
    state = NightVision{};
}

bool RadarRendererGpu::Impl::AllocateNightVision(unsigned width, unsigned height, unsigned sceneWidth,
    unsigned sceneHeight) {
    auto& state = nightVision;
    if (state.width == width && state.height == height && state.sceneWidth == sceneWidth &&
        state.sceneHeight == sceneHeight) {
        return true;
    }
    // Also restarts adaptation: the previous value belongs to another size.
    ReleaseNightVision();
    if (!SDL_GPUTextureSupportsFormat(device, kNightVisionAdaptationFormat, SDL_GPU_TEXTURETYPE_2D, kTargetUsage)) {
        return false;
    }
    const auto create = [this](Texture& texture, unsigned targetWidth, unsigned targetHeight, bool linear,
        SDL_GPUTextureFormat format) {
        texture.gpu = Target(targetWidth, targetHeight, false, format);
        texture.sampler = linear ? LinearSampler() : NearestSampler();
        return texture.gpu && texture.sampler;
    };
    constexpr SDL_GPUTextureFormat kColor = kEffectColorFormat;
    const unsigned quarterWidth = Reduced(width, kDownsample);
    const unsigned quarterHeight = Reduced(height, kDownsample);
    // The softness taps read exact neighbors; the reductions and the halo upsampling interpolate.
    bool created = create(state.scene, width, height, false, kColor) &&
        create(state.quarter, quarterWidth, quarterHeight, true, kColor) &&
        create(state.haloA, quarterWidth, quarterHeight, true, kColor) &&
        create(state.haloB, quarterWidth, quarterHeight, true, kColor);
    for (auto& adapted : state.adapted) {
        created = created && create(adapted, kAdaptedSide, kAdaptedSide, false, kNightVisionAdaptationFormat);
    }
    unsigned measureWidth = quarterWidth;
    unsigned measureHeight = quarterHeight;
    while (created && (measureWidth > 1 || measureHeight > 1)) {
        measureWidth = Reduced(measureWidth, kMeasureReduction);
        measureHeight = Reduced(measureHeight, kMeasureReduction);
        state.measureChain.emplace_back();
        created = create(state.measureChain.back(), measureWidth, measureHeight, true, kColor);
    }
    if (!created) {
        ReleaseNightVision();
        return false;
    }
    state.width = width;
    state.height = height;
    state.sceneWidth = sceneWidth;
    state.sceneHeight = sceneHeight;
    return true;
}

bool RadarRendererGpu::DrawNightVision(const nightvision::Frame& frame, int x, int y, int width, int height) {
    auto& front = *front_;
    if (!front.InsideScene(x, y, width, height)) {
        return false;
    }
    const auto draw = [&gpu = *impl_, frame, x, y, width, height]() {
        return gpu.DrawNightVision(frame, x, y, static_cast<unsigned>(width), static_cast<unsigned>(height));
    };
    if (!front.Threaded()) {
        return draw();
    }
    if (front.nightVisionFailed.exchange(false)) {
        return false;
    }
    front.thread->Post([&front, draw]() {
        if (!draw()) {
            front.nightVisionFailed = true;
        }
    });
    return true;
}

bool RadarRendererGpu::Impl::DrawNightVision(const nightvision::Frame& frame, int x, int y, unsigned rectangleWidth,
    unsigned rectangleHeight) {
    const auto scene = session.EffectAccess();
    if (!AllocateNightVision(rectangleWidth, rectangleHeight, scene.width, scene.height)) {
        return false;
    }
    auto& state = nightVision;
    std::string error;
    if (!session.ResolveScene(error)) {
        return false;
    }
    // Copy the rectangle exactly; the scene texture's rows run top-down, so flip y as CaptureBlur does.
    SDL_GPUBlitInfo capture{};
    // ResolveScene may select a different texture to preserve the previous presentation.
    capture.source.texture = session.EffectAccess().color;
    capture.source.x = static_cast<Uint32>(x);
    capture.source.y = scene.height - static_cast<Uint32>(y) - rectangleHeight;
    capture.source.w = rectangleWidth;
    capture.source.h = rectangleHeight;
    capture.destination.texture = state.scene.gpu;
    capture.destination.w = rectangleWidth;
    capture.destination.h = rectangleHeight;
    capture.load_op = SDL_GPU_LOADOP_DONT_CARE;
    capture.filter = SDL_GPU_FILTER_NEAREST;
    if (!session.Blit(capture, scene.width, scene.height, kEffectColorFormat, error)) {
        return false;
    }
    const unsigned quarterWidth = Reduced(rectangleWidth, kDownsample);
    const unsigned quarterHeight = Reduced(rectangleHeight, kDownsample);
    if (!Reduce(session, state.scene.gpu, rectangleWidth, rectangleHeight, state.quarter.gpu, quarterWidth,
        quarterHeight, error)) {
        return false;
    }
    Texture* measure = &state.quarter;
    unsigned measureWidth = quarterWidth;
    unsigned measureHeight = quarterHeight;
    for (auto& level : state.measureChain) {
        const unsigned levelWidth = Reduced(measureWidth, kMeasureReduction);
        const unsigned levelHeight = Reduced(measureHeight, kMeasureReduction);
        if (!Reduce(session, measure->gpu, measureWidth, measureHeight, level.gpu, levelWidth, levelHeight,
            error)) {
            return false;
        }
        measure = &level;
        measureWidth = levelWidth;
        measureHeight = levelHeight;
    }
    // Never destroyed: a fatal error can end the process while the render thread draws.
    static const auto& quad = *new auto(Quad(0, 0, 1, 1));
    if (!filterVertices) {
        // Draw can still stream the quad if allocating the small retained buffer fails.
        filterVertices = session.CreateEffectMesh(quad.data(), quad.size() * sizeof(quad[0]), error);
    }
    const auto drawPrivate = [&](Texture& target, unsigned targetWidth, unsigned targetHeight, unsigned effect,
        const Uniforms& uniforms, Texture* first, Texture* second) {
        GpuEffectAccess access{device, target.gpu, nullptr, targetWidth, targetHeight, SDL_GPU_SAMPLECOUNT_1};
        RasterState raster;
        raster.viewport = {{0, 0, static_cast<int>(targetWidth), static_cast<int>(targetHeight)}};
        return Draw(quad, {1, 1}, uniforms, 0, raster, first, effect, &access, second, nullptr, true, false,
            false, filterVertices) == CSE_RADAR_OK;
    };
    const Uniforms base = NightVisionUniforms(frame);
    Uniforms adapt = base;
    adapt.effectMode[0] = kNightVisionAdaptEffect;
    const bool reset = frame.resetAdaptation || state.adaptedEmpty;
    adapt.effects = {{frame.fadeLuminance, frame.fadeOpacity, reset ? 1.0f : 0.0f, frame.holdFade ? 1.0f : 0.0f}};
    const unsigned next = 1 - state.currentAdapted;
    if (!drawPrivate(state.adapted[next], kAdaptedSide, kAdaptedSide, kNightVisionAdaptEffect, adapt, measure,
        &state.adapted[state.currentAdapted])) {
        return false;
    }
    state.currentAdapted = next;
    state.adaptedEmpty = false;
    Texture* adapted = &state.adapted[state.currentAdapted];
    Uniforms bright = base;
    bright.effectMode[0] = kNightVisionBrightEffect;
    if (!drawPrivate(state.haloA, quarterWidth, quarterHeight, kNightVisionBrightEffect, bright, &state.quarter,
        adapted)) {
        return false;
    }
    Uniforms blur;
    blur.transform = kPrivateTransform;
    blur.effectMode[0] = kFilterEffect;
    blur.effects = {{1.0f / quarterWidth, 0, 0, 0}};
    if (!drawPrivate(state.haloB, quarterWidth, quarterHeight, kFilterEffect, blur, &state.haloA, nullptr)) {
        return false;
    }
    blur.effects = {{0, 1.0f / quarterHeight, 0, 0}};
    if (!drawPrivate(state.haloA, quarterWidth, quarterHeight, kFilterEffect, blur, &state.haloB, nullptr)) {
        return false;
    }
    Uniforms composite = base;
    composite.effectMode[0] = kNightVisionCompositeEffect;
    composite.effectMode[1] = nv::FadeGlow({frame.fadeLuminance, frame.fadeOpacity});
    RasterState raster;
    raster.viewport = {{x, y, static_cast<int>(rectangleWidth), static_cast<int>(rectangleHeight)}};
    return Draw(quad, {1, 1}, composite, 0, raster, &state.scene, kNightVisionCompositeEffect, nullptr,
        &state.haloA, nullptr, false, false, false, filterVertices, adapted) == CSE_RADAR_OK;
}

} // namespace render
} // namespace cse
