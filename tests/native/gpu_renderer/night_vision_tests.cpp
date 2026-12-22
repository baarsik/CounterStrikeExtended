#include "gl_oracle.h"
#include "gl_parity.h"
#include "gpu_session.h"
#include "night_vision_gl.h"
#include "night_vision_policy.h"
#include "radar_renderer_gpu.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace nv = cse::nightvision;
using namespace cse::render;

constexpr int kWidth = 128;
constexpr int kHeight = 96;
constexpr int kChannels = 4;
constexpr unsigned kEpoch = 7;
constexpr float kByteScale = 255.0f;
constexpr int kByteTolerance = 2;
constexpr int kVignetteTolerance = 3;
// OpenGL and the GPU backend run the same chain with separately rounded RGBA8 intermediates.
constexpr int kParityTolerance = 4;
// The measured brightness averages bytes over six RGBA8 passes, and drivers round the many exact halves up or down.
// That shifts the gain by up to 0.041 EV between Apple's GPU and SwiftShader, so the search replays the oracle with the
// exposure shifted by up to nine steps either way. The tighter limit still tells half the grain from all of it.
constexpr int kSearchTolerance = 3;
constexpr int kExposureSteps = 9;
constexpr float kExposureStep = 0.005f;
// The grain hash turns the last bit of a sum into a different noise value, and no shading language fixes how its dot
// product is evaluated. A few pixels per frame may therefore differ on drivers other than Metal: at most one in 512,
// which is 24 in a full frame. A wrong seed changes most of them.
constexpr int kGrainPixelsPerOutlier = 512;
constexpr int kDarkByte = 13;
constexpr int kBrightByte = 51;
// 240 * 0.2126 lands within 0.02 of byte 51, so this red has the luminance of the bright grey.
constexpr int kRedByte = 240;
constexpr int kWhiteByte = 255;
constexpr float kBrightenStep = 0.25f;
constexpr float kDarkenStep = 0.5f;
constexpr nv::FadeLight kWhiteFade{1.0f, 0.8f};
constexpr nv::FadeLight kModerateFade{1.0f, 0.3f};
constexpr int kSquareSize = 16;
constexpr int kNearHaloDistance = 6;
constexpr int kFarHaloDistance = 48;
constexpr int kGrainBlock = 32;
constexpr float kGrainMinimumDeviation = 1.0f;
constexpr float kOtherGrainSeed = 517.0f;
constexpr int kRectX = 16;
constexpr int kRectY = 16;
constexpr int kRectWidth = 64;
constexpr int kRectHeight = 48;
constexpr int kSmallWidth = 64;
constexpr int kSmallHeight = 48;
constexpr unsigned kSingleSample = 1;
constexpr unsigned kMultisample = 4;
constexpr float kPixelCenter = 0.5f;

using Pixel = std::array<int, 3>;
using Image = std::vector<unsigned char>;

// A solid color in GL window coordinates (bottom-left origin); scenes are drawn as ordered scissored clears.
struct Fill {
    int x;
    int y;
    int width;
    int height;
    int red;
    int green;
    int blue;
};
using Scene = std::vector<Fill>;

void Require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string Describe(const Pixel& pixel) {
    return "(" + std::to_string(pixel[0]) + ", " + std::to_string(pixel[1]) + ", " + std::to_string(pixel[2]) + ")";
}

void RequireNear(const Pixel& actual, const Pixel& expected, int tolerance, const std::string& message) {
    for (std::size_t channel = 0; channel < actual.size(); ++channel) {
        if (std::abs(actual[channel] - expected[channel]) > tolerance) {
            throw std::runtime_error(message + ": got " + Describe(actual) + ", expected " + Describe(expected));
        }
    }
}

float Unit(int byte) {
    return static_cast<float>(byte) / kByteScale;
}

int ToByte(float value) {
    return static_cast<int>(std::lround((std::min)((std::max)(value, 0.0f), 1.0f) * kByteScale));
}

Pixel Bytes(nv::Rgb color, float scale = 1.0f) {
    return {ToByte(color.r * scale), ToByte(color.g * scale), ToByte(color.b * scale)};
}

// Color of a scene of luminance `scene` after adapting to `adapted`, before the vignette.
nv::Rgb Expected(nv::Style style, float adapted, float scene) {
    return nv::Ramp(style, nv::ToneCurve(nv::Gain(adapted, 0.0f) * scene));
}

Pixel Oracle(nv::Style style, float luminance) {
    return Bytes(Expected(style, luminance, luminance));
}

float PixelVignette(int x, int y, int width, int height) {
    return nv::Vignette((x + kPixelCenter) / width, (y + kPixelCenter) / height);
}

nv::Frame TestFrame(nv::Style style = nv::Style::GreenPhosphor) {
    nv::Frame frame{};
    frame.style = style;
    frame.exposureEv = 0.0f;
    frame.brightenWeight = 1.0f;
    frame.darkenWeight = 1.0f;
    frame.resetAdaptation = true;
    frame.fadeLuminance = 0.0f;
    frame.fadeOpacity = 0.0f;
    frame.grainSeed = 0.0f;
    frame.grainScale = 0.0f;
    return frame;
}

Scene Solid(int red, int green, int blue) {
    return {{0, 0, kWidth, kHeight, red, green, blue}};
}

Scene Grey(int value) {
    return Solid(value, value, value);
}

// Black scene with a white square in the middle.
Scene SquareScene() {
    Scene scene = Grey(0);
    scene.push_back({(kWidth - kSquareSize) / 2, (kHeight - kSquareSize) / 2, kSquareSize, kSquareSize, kWhiteByte,
        kWhiteByte, kWhiteByte});
    return scene;
}

Pixel At(const Image& pixels, int x, int y) {
    const std::size_t offset = (static_cast<std::size_t>(y) * kWidth + x) * kChannels;
    return {pixels[offset], pixels[offset + 1], pixels[offset + 2]};
}

Pixel Center(const Image& pixels) {
    return At(pixels, kWidth / 2, kHeight / 2);
}

// One GPU session at the fixture size and the effect owner under test.
class GpuFixture {
public:
    explicit GpuFixture(unsigned samples = kSingleSample) {
        std::string error;
        Require(fixture::OpenSession(session_, nullptr, error), error);
        Require(session_.Resize(kWidth, kHeight, samples, error), error);
        Recreate();
    }

    // Destroys the effect owner and its targets, as a renderer restart does, and makes a new one.
    void Recreate() {
        effects_.reset();
        effects_ = std::make_unique<RadarRendererGpu>(session_, kEpoch);
    }

    void Render(const Scene& scene) {
        FrameSnapshot frame;
        frame.info.width = kWidth;
        frame.info.height = kHeight;
        for (const Fill& fill : scene) {
            FrameEvent clear;
            clear.kind = FrameEventKind::Clear;
            clear.clear.mask = kClearColor;
            clear.clear.color = {{Unit(fill.red), Unit(fill.green), Unit(fill.blue), 1.0f}};
            clear.clear.scissorEnabled = true;
            clear.clear.scissor = {{fill.x, fill.y, fill.width, fill.height}};
            frame.events.push_back(clear);
        }
        std::string error;
        Require(session_.Render(frame, error), error);
    }

    void Apply(const nv::Frame& frame, int x, int y, int width, int height) {
        Require(effects_->DrawNightVision(frame, x, y, width, height), "DrawNightVision failed");
    }

    void ApplyFull(const nv::Frame& frame) {
        Apply(frame, 0, 0, kWidth, kHeight);
    }

    // Rows are bottom-up, as glReadPixels returns them.
    Image Read() {
        Image pixels(static_cast<std::size_t>(kWidth) * kHeight * kChannels);
        std::string error;
        Require(session_.ReadPixels(0, 0, kWidth, kHeight, kChannels, 1, pixels.data(), error), error);
        return pixels;
    }

    Pixel RenderApplyCenter(const Scene& scene, const nv::Frame& frame) {
        Render(scene);
        ApplyFull(frame);
        return Center(Read());
    }

    void Finish() {
        std::string error;
        Require(session_.Finish(error), error);
    }

    SDL_GPUDevice* Device() {
        return session_.EffectAccess().device;
    }

private:
    GpuSession session_;
    std::unique_ptr<RadarRendererGpu> effects_;
};

void TestUniform(nv::Style style) {
    GpuFixture gpu;
    gpu.Render(Grey(kDarkByte));
    gpu.ApplyFull(TestFrame(style));
    const Image pixels = gpu.Read();
    RequireNear(Center(pixels), Oracle(style, Unit(kDarkByte)), kByteTolerance, "Center pixel");
    const nv::Rgb centerColor = Expected(style, Unit(kDarkByte), Unit(kDarkByte));
    RequireNear(At(pixels, 0, 0), Bytes(centerColor, PixelVignette(0, 0, kWidth, kHeight)), kVignetteTolerance,
        "Corner pixel");
}

void TestMonochrome() {
    GpuFixture gpu;
    const nv::Frame frame = TestFrame();
    const Pixel grey = gpu.RenderApplyCenter(Grey(kBrightByte), frame);
    const Pixel red = gpu.RenderApplyCenter(Solid(kRedByte, 0, 0), frame);
    RequireNear(red, grey, kByteTolerance, "Red and grey of equal luminance");
}

void TestAdaptation() {
    GpuFixture gpu;
    nv::Frame frame = TestFrame();
    gpu.RenderApplyCenter(Grey(kDarkByte), frame);
    frame.resetAdaptation = false;
    frame.brightenWeight = kBrightenStep;
    frame.darkenWeight = kDarkenStep;
    const Pixel center = gpu.RenderApplyCenter(Grey(kBrightByte), frame);
    const float dark = Unit(kDarkByte);
    const float bright = Unit(kBrightByte);
    const float adapted = dark + (bright - dark) * kBrightenStep;
    RequireNear(center, Bytes(Expected(frame.style, adapted, bright)), kByteTolerance, "Partially adapted frame");
}

void TestFade() {
    GpuFixture gpu;
    nv::Frame frame = TestFrame();
    const Pixel plain = gpu.RenderApplyCenter(Grey(kDarkByte), frame);
    frame.fadeLuminance = kWhiteFade.luminance;
    frame.fadeOpacity = kWhiteFade.opacity;
    const Pixel faded = gpu.RenderApplyCenter(Grey(kDarkByte), frame);
    const float dark = Unit(kDarkByte);
    const float adapted = nv::MeasuredWithFade(dark, kWhiteFade);
    RequireNear(faded, Bytes(Expected(frame.style, adapted, nv::LitLuminance(dark, kWhiteFade))), kByteTolerance,
        "A bright fade lowers the gain and its light enters the tube");
    Require(faded[1] > plain[1], "A bright fade must glare through the tube");
}

// A bright fade, then the same fade at a lower opacity: adaptation holds at the flash instead of darkening, and
// darkens again once the fade is gone.
void TestFadeHold() {
    GpuFixture gpu;
    nv::Frame frame = TestFrame();
    frame.fadeLuminance = kWhiteFade.luminance;
    frame.fadeOpacity = kWhiteFade.opacity;
    frame.holdFade = true;
    gpu.RenderApplyCenter(Grey(kDarkByte), frame);
    frame.resetAdaptation = false;
    frame.fadeOpacity = kModerateFade.opacity;
    const Pixel held = gpu.RenderApplyCenter(Grey(kDarkByte), frame);
    const float dark = Unit(kDarkByte);
    const float peak = nv::MeasuredWithFade(dark, kWhiteFade);
    RequireNear(held, Bytes(Expected(frame.style, peak, nv::LitLuminance(dark, kModerateFade))), kByteTolerance,
        "Adaptation must hold while the fade fades");
    frame.fadeOpacity = 0.0f;
    RequireNear(gpu.RenderApplyCenter(Grey(kDarkByte), frame), Oracle(frame.style, dark), kByteTolerance,
        "Adaptation must darken once the fade is gone");
}

// Without the hold (a stay-out fade, or a fade past the hold cap) adaptation darkens under a bright fade.
void TestFadeRelease() {
    GpuFixture gpu;
    nv::Frame frame = TestFrame();
    frame.fadeLuminance = kWhiteFade.luminance;
    frame.fadeOpacity = kWhiteFade.opacity;
    gpu.RenderApplyCenter(Grey(kDarkByte), frame);
    frame.resetAdaptation = false;
    frame.fadeOpacity = kModerateFade.opacity;
    const float dark = Unit(kDarkByte);
    const float measured = nv::MeasuredWithFade(dark, kModerateFade);
    RequireNear(gpu.RenderApplyCenter(Grey(kDarkByte), frame),
        Bytes(Expected(frame.style, measured, nv::LitLuminance(dark, kModerateFade))), kByteTolerance,
        "Adaptation must darken under a fade that does not hold");
}

// A dark scene adapted to full gain, then a moderate bright fade before adaptation moves: the glare saturates.
void TestGlare(nv::Style style) {
    GpuFixture gpu;
    nv::Frame frame = TestFrame(style);
    const Pixel plain = gpu.RenderApplyCenter(Grey(kDarkByte), frame);
    frame.resetAdaptation = false;
    frame.brightenWeight = 0.0f;
    frame.darkenWeight = 0.0f;
    frame.fadeLuminance = kModerateFade.luminance;
    frame.fadeOpacity = kModerateFade.opacity;
    const Pixel glare = gpu.RenderApplyCenter(Grey(kDarkByte), frame);
    const float dark = Unit(kDarkByte);
    RequireNear(glare, Bytes(Expected(style, dark, nv::LitLuminance(dark, kModerateFade))), kByteTolerance,
        "Glare under a moderate fade");
    const Pixel high = Bytes(nv::Ramp(style, 1.0f));
    const Pixel mid = Bytes(nv::Ramp(style, nv::kRampMidpoint));
    for (std::size_t channel = 0; channel < glare.size(); ++channel) {
        Require(std::abs(glare[channel] - high[channel]) < std::abs(plain[channel] - high[channel]),
            "The glare must sit closer to the ramp highlight than the plain scene");
        Require(std::abs(glare[channel] - high[channel]) <= std::abs(mid[channel] - high[channel]) / 4,
            "The glare must saturate toward the ramp highlight: got " + Describe(glare));
    }
}

void TestHalo() {
    GpuFixture gpu;
    gpu.Render(SquareScene());
    gpu.ApplyFull(TestFrame());
    const Image pixels = gpu.Read();
    const int squareRight = (kWidth + kSquareSize) / 2;
    const int row = kHeight / 2;
    const Pixel nearPixel = At(pixels, squareRight + kNearHaloDistance, row);
    const Pixel farPixel = At(pixels, squareRight + kFarHaloDistance, row);
    Require(nearPixel[1] > farPixel[1], "Halo must fall off with distance");
    const nv::Rgb shadow = nv::Ramp(nv::Style::GreenPhosphor, 0.0f);
    const Pixel nearShadow = Bytes(shadow, PixelVignette(squareRight + kNearHaloDistance, row, kWidth, kHeight));
    Require(nearPixel[1] > nearShadow[1] + kVignetteTolerance, "Halo must glow beyond the square: got " +
        Describe(nearPixel) + ", shadow " + Describe(nearShadow));
    const float vignette = PixelVignette(squareRight + kFarHaloDistance, row, kWidth, kHeight);
    RequireNear(farPixel, Bytes(shadow, vignette), kVignetteTolerance,
        "Far from the square only the shadow color remains");
}

double Deviation(const Image& pixels) {
    const int left = (kWidth - kGrainBlock) / 2;
    const int bottom = (kHeight - kGrainBlock) / 2;
    double sum = 0.0;
    double squares = 0.0;
    for (int y = bottom; y < bottom + kGrainBlock; ++y) {
        for (int x = left; x < left + kGrainBlock; ++x) {
            const double value = At(pixels, x, y)[1];
            sum += value;
            squares += value * value;
        }
    }
    const double count = static_cast<double>(kGrainBlock) * kGrainBlock;
    const double mean = sum / count;
    return std::sqrt((std::max)(squares / count - mean * mean, 0.0));
}

void TestGrain() {
    GpuFixture gpu;
    nv::Frame frame = TestFrame();
    frame.grainScale = 1.0f;
    gpu.Render(Grey(kDarkByte));
    gpu.ApplyFull(frame);
    const Image first = gpu.Read();
    Require(Deviation(first) > kGrainMinimumDeviation, "Grain must vary per pixel");
    frame.grainSeed = kOtherGrainSeed;
    gpu.Render(Grey(kDarkByte));
    gpu.ApplyFull(frame);
    Require(first != gpu.Read(), "A different grain seed must change the pattern");
}

// Applies to a dark grey frame and checks the rectangle's center and corner and that nothing outside it changed.
// The frame never requests a reset and never moves the adaptation, so first use, every size change and re-creation
// must restart adaptation from the current measurement by themselves.
void RequireRectangle(GpuFixture& gpu, int left, int bottom, int width, int height, const std::string& label) {
    nv::Frame frame = TestFrame();
    frame.resetAdaptation = false;
    frame.brightenWeight = 0.0f;
    frame.darkenWeight = 0.0f;
    gpu.Render(Grey(kDarkByte));
    gpu.Apply(frame, left, bottom, width, height);
    const Image pixels = gpu.Read();
    const Pixel untouched{kDarkByte, kDarkByte, kDarkByte};
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            const bool inside = x >= left && x < left + width && y >= bottom && y < bottom + height;
            if (!inside) {
                RequireNear(At(pixels, x, y), untouched, 0, label + ": pixel outside the rectangle changed");
            }
        }
    }
    const nv::Rgb centerColor = Expected(nv::Style::GreenPhosphor, Unit(kDarkByte), Unit(kDarkByte));
    RequireNear(At(pixels, left + width / 2, bottom + height / 2), Bytes(centerColor), kByteTolerance,
        label + ": rectangle center");
    RequireNear(At(pixels, left, bottom), Bytes(centerColor, PixelVignette(0, 0, width, height)),
        kVignetteTolerance, label + ": vignette follows the rectangle");
}

void TestSubRectangle() {
    GpuFixture gpu;
    RequireRectangle(gpu, kRectX, kRectY, kRectWidth, kRectHeight, "Sub-rectangle");
}

void TestResize() {
    GpuFixture gpu;
    RequireRectangle(gpu, 0, 0, kWidth, kHeight, "Full size");
    RequireRectangle(gpu, 0, 0, kSmallWidth, kSmallHeight, "Shrunk");
    RequireRectangle(gpu, 0, 0, kWidth, kHeight, "Grown");
    gpu.Recreate();
    RequireRectangle(gpu, 0, 0, kWidth, kHeight, "After re-creation");
}

std::array<Pixel, 2> ApplySquare(unsigned samples) {
    GpuFixture gpu(samples);
    gpu.Render(SquareScene());
    gpu.ApplyFull(TestFrame());
    const Image pixels = gpu.Read();
    const int haloX = (kWidth + kSquareSize) / 2 + kNearHaloDistance;
    return {Center(pixels), At(pixels, haloX, kHeight / 2)};
}

void TestSamples() {
    const auto single = ApplySquare(kSingleSample);
    const auto multi = ApplySquare(kMultisample);
    RequireNear(multi[0], single[0], kByteTolerance, "Multisampled center");
    RequireNear(multi[1], single[1], kByteTolerance, "Multisampled halo");
}

// At 1000 fps each frame moves the adaptation by a sixth of a percent of the remaining difference. The stored
// value must keep following it instead of stalling once a step falls below the storage precision.
void TestFastAdaptation() {
    constexpr int kStartByte = 102;
    constexpr int kTargetByte = 64;
    constexpr float kFrameSeconds = 0.001f;
    constexpr int kFrames = 1200;
    GpuFixture gpu;
    nv::Frame frame = TestFrame();
    gpu.RenderApplyCenter(Grey(kStartByte), frame);
    frame.resetAdaptation = false;
    frame.brightenWeight = nv::AdaptationWeight(kFrameSeconds, nv::kBrightenSeconds);
    frame.darkenWeight = nv::AdaptationWeight(kFrameSeconds, nv::kDarkenSeconds);
    const float target = Unit(kTargetByte);
    float adapted = Unit(kStartByte);
    for (int step = 0; step < kFrames; ++step) {
        // The composite overwrote the scene; restore it for every frame.
        gpu.Render(Grey(kTargetByte));
        gpu.ApplyFull(frame);
        // One submission per frame, as presentation does in the engine.
        gpu.Finish();
        adapted += (target - adapted) * frame.darkenWeight;
    }
    const Pixel center = gpu.RenderApplyCenter(Grey(kTargetByte), frame);
    adapted += (target - adapted) * frame.darkenWeight;
    RequireNear(center, Bytes(Expected(frame.style, adapted, target)), kByteTolerance,
        "Slow adaptation must keep moving at high frame rates");
}

// Dark horizontal and vertical gradients, colored bars and a white square: the dark background raises the gain so
// the bars and the square cross the halo threshold, and every stage of the chain has detail.
Scene ParityScene(bool extraBand) {
    constexpr int kGradientDivisor = 4;
    constexpr int kBandHeight = 24;
    constexpr int kBandRedStep = 3;
    constexpr int kBandGreenStep = 2;
    constexpr int kBandBlue = 72;
    constexpr int kBarBottom = 64;
    constexpr int kBarHeight = 16;
    constexpr int kBarCount = 4;
    constexpr std::array<std::array<int, 3>, kBarCount> kBarColors{{
        {{220, 30, 30}}, {{30, 200, 40}}, {{40, 60, 230}}, {{230, 210, 20}}}};
    constexpr int kExtraBandBottom = 40;
    constexpr int kExtraBandHeight = 8;
    Scene scene;
    for (int x = 0; x < kWidth; ++x) {
        const int value = x / kGradientDivisor;
        scene.push_back({x, 0, 1, kHeight, value, value, value});
    }
    for (int y = 0; y < kBandHeight; ++y) {
        scene.push_back({0, y, kWidth, 1, y * kBandRedStep, y * kBandGreenStep, kBandBlue - y * kBandRedStep});
    }
    const int barWidth = kWidth / kBarCount;
    for (int bar = 0; bar < kBarCount; ++bar) {
        const auto& color = kBarColors[bar];
        scene.push_back({bar * barWidth, kBarBottom, barWidth, kBarHeight, color[0], color[1], color[2]});
    }
    scene.push_back({(kWidth - kSquareSize) / 2, (kHeight - kSquareSize) / 2, kSquareSize, kSquareSize, kWhiteByte,
        kWhiteByte, kWhiteByte});
    if (extraBand) {
        scene.push_back({0, kExtraBandBottom, kWidth, kExtraBandHeight, kWhiteByte, kWhiteByte, kWhiteByte});
    }
    return scene;
}

// The OpenGL oracle: a hidden window's context drawing into an RGBA8 framebuffer object.
class GlFixture {
public:
    GlFixture() {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
        window_ = SDL_CreateWindow("Night vision parity", kWidth, kHeight, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        Require(window_ != nullptr, SDL_GetError());
        context_ = SDL_GL_CreateContext(window_);
        Require(context_ != nullptr, SDL_GetError());
        fixture::LoadGlOracle();
        renderer_ = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        fixture::SkipUnusableOracle(renderer_);
        glGenFramebuffersEXT(1, &framebuffer_);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, framebuffer_);
        glGenRenderbuffersEXT(1, &color_);
        glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, color_);
        glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_RGBA8, kWidth, kHeight);
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_RENDERBUFFER_EXT, color_);
        Require(glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT, "GL framebuffer");
        glDrawBuffer(GL_COLOR_ATTACHMENT0_EXT);
        glReadBuffer(GL_COLOR_ATTACHMENT0_EXT);
        glViewport(0, 0, kWidth, kHeight);
        glDisable(GL_DITHER);
    }

    ~GlFixture() {
        vision_.Shutdown();
        glDeleteRenderbuffersEXT(1, &color_);
        glDeleteFramebuffersEXT(1, &framebuffer_);
        SDL_GL_DestroyContext(context_);
        SDL_DestroyWindow(window_);
    }

    GlFixture(const GlFixture&) = delete;
    GlFixture& operator=(const GlFixture&) = delete;

    void Render(const Scene& scene) {
        glEnable(GL_SCISSOR_TEST);
        for (const Fill& fill : scene) {
            glScissor(fill.x, fill.y, fill.width, fill.height);
            glClearColor(Unit(fill.red), Unit(fill.green), Unit(fill.blue), 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        glDisable(GL_SCISSOR_TEST);
    }

    void Apply(const nv::Frame& frame, int x, int y, int width, int height) {
        Require(vision_.Apply(frame, x, y, width, height), "NightVisionGl::Apply failed: " + vision_.LastError());
    }

    Image Read() {
        Image pixels(static_cast<std::size_t>(kWidth) * kHeight * kChannels);
        glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        Require(glGetError() == GL_NO_ERROR, "GL error");
        return pixels;
    }

    const std::string& Renderer() const {
        return renderer_;
    }

private:
    std::string renderer_;
    SDL_Window* window_ = nullptr;
    SDL_GLContext context_ = nullptr;
    GLuint framebuffer_ = 0;
    GLuint color_ = 0;
    NightVisionGl vision_;
};

struct Rectangle {
    int x;
    int y;
    int width;
    int height;
};

constexpr Rectangle kFullRectangle{0, 0, kWidth, kHeight};
constexpr Rectangle kPartialRectangle{kRectX, kRectY, kRectWidth, kRectHeight};

struct ParityStep {
    nv::Frame frame;
    bool extraBand;
    Rectangle rectangle;
    const char* label;
};

// A reset frame, then a partial adaptation step with exposure compensation, then the same step with grain (the hash
// must be keyed on the same pixels on both backends), then grain in a sub-rectangle, whose size change restarts
// adaptation and whose capture must come from the same rows, then a bright fade, a weaker held one, and the white ramp.
std::vector<ParityStep> ParitySteps() {
    constexpr float kStepExposure = 0.5f;
    constexpr float kParityGrainSeed = 37.0f;
    std::vector<ParityStep> steps;
    nv::Frame frame = TestFrame();
    steps.push_back({frame, false, kFullRectangle, "reset"});
    frame.resetAdaptation = false;
    frame.brightenWeight = kBrightenStep;
    frame.darkenWeight = kDarkenStep;
    frame.exposureEv = kStepExposure;
    steps.push_back({frame, true, kFullRectangle, "step"});
    frame.grainScale = 1.0f;
    frame.grainSeed = kParityGrainSeed;
    steps.push_back({frame, true, kFullRectangle, "grain"});
    steps.push_back({frame, true, kPartialRectangle, "sub-rectangle"});
    frame.fadeLuminance = kModerateFade.luminance;
    frame.fadeOpacity = kModerateFade.opacity;
    steps.push_back({frame, true, kPartialRectangle, "fade"});
    // The last frame moved adaptation a kBrightenStep share toward the fade; half of that opacity measures below it
    // but above the scene, so both backends take the hold branch.
    frame.holdFade = true;
    frame.fadeOpacity = kModerateFade.opacity * kBrightenStep / 2.0f;
    steps.push_back({frame, true, kPartialRectangle, "fade-hold"});
    frame.style = nv::Style::WhitePhosphor;
    steps.push_back({frame, true, kPartialRectangle, "white"});
    return steps;
}

// Runs the whole sequence, since each frame adapts from the one before it.
template<typename Fixture>
std::vector<Image> Replay(Fixture& fixture, const std::vector<ParityStep>& steps, float exposureShift) {
    std::vector<Image> images;
    for (const ParityStep& step : steps) {
        nv::Frame frame = step.frame;
        frame.exposureEv += exposureShift;
        fixture.Render(ParityScene(step.extraBand));
        fixture.Apply(frame, step.rectangle.x, step.rectangle.y, step.rectangle.width, step.rectangle.height);
        images.push_back(fixture.Read());
    }
    return images;
}

struct Difference {
    int maximum = 0;
    // Pixels with a component above the tolerance.
    int outliers = 0;
    int worstPixel = 0;
    float exposureShift = 0.0f;
};

Difference Measure(const Image& reference, const Image& actual, int tolerance, float exposureShift) {
    Difference difference;
    difference.exposureShift = exposureShift;
    for (int pixel = 0; pixel < kWidth * kHeight; ++pixel) {
        int maximum = 0;
        for (int channel = 0; channel < kChannels; ++channel) {
            const std::size_t index = static_cast<std::size_t>(pixel) * kChannels + channel;
            maximum = (std::max)(maximum, std::abs(int(actual[index]) - int(reference[index])));
        }
        difference.outliers += maximum > tolerance;
        if (maximum > difference.maximum) {
            difference.maximum = maximum;
            difference.worstPixel = pixel;
        }
    }
    return difference;
}

bool Closer(const Difference& left, const Difference& right) {
    if (left.outliers != right.outliers) {
        return left.outliers < right.outliers;
    }
    return left.maximum < right.maximum;
}

std::string Describe(const Difference& difference) {
    char text[128];
    std::snprintf(text, sizeof(text), "max component delta %d at (%d, %d), %d pixels over the limit, exposure %+.3f EV",
        difference.maximum, difference.worstPixel % kWidth, difference.worstPixel / kWidth, difference.outliers,
        difference.exposureShift);
    return text;
}

// Compares every frame, so that one mismatch does not hide the frames after it.
void TestGlParity() {
    GlFixture gl;
    GpuFixture gpu;
    const bool search = fixture::SelectParityMode(gl.Renderer(), gpu.Device()) == fixture::ParityMode::Search;
    const int tolerance = search ? kSearchTolerance : kParityTolerance;
    const std::vector<ParityStep> steps = ParitySteps();
    const std::vector<Image> actual = Replay(gpu, steps, 0.0f);
    const std::vector<Image> reference = Replay(gl, steps, 0.0f);
    std::vector<Difference> unshifted;
    std::vector<int> allowed;
    bool matches = true;
    for (std::size_t index = 0; index < steps.size(); ++index) {
        const bool grain = steps[index].frame.grainScale > 0.0f && fixture::TestBackend() != Backend::Metal;
        const Rectangle& rectangle = steps[index].rectangle;
        allowed.push_back(grain ? rectangle.width * rectangle.height / kGrainPixelsPerOutlier : 0);
        unshifted.push_back(Measure(reference[index], actual[index], tolerance, 0.0f));
        matches = matches && unshifted[index].outliers <= allowed[index];
    }
    std::vector<Difference> best = unshifted;
    // Strict mode searches as well, but only to report which shift would have explained a failure.
    const int searchSteps = search || !matches ? kExposureSteps : 0;
    for (int step = -searchSteps; step <= searchSteps; ++step) {
        if (step == 0) {
            continue;
        }
        const float shift = static_cast<float>(step) * kExposureStep;
        const std::vector<Image> shifted = Replay(gl, steps, shift);
        for (std::size_t index = 0; index < steps.size(); ++index) {
            const Difference difference = Measure(shifted[index], actual[index], tolerance, shift);
            if (Closer(difference, best[index])) {
                best[index] = difference;
            }
        }
    }
    std::string mismatches;
    for (std::size_t index = 0; index < steps.size(); ++index) {
        const Difference& judged = search ? best[index] : unshifted[index];
        std::printf("%s: %s; allowed %d\n", steps[index].label, Describe(judged).c_str(), allowed[index]);
        if (judged.outliers > allowed[index]) {
            mismatches += std::string("\n  ") + steps[index].label + ": " + Describe(unshifted[index]) + "; closest " +
                Describe(best[index]);
        }
    }
    Require(mismatches.empty(), "the GPU image differs from OpenGL by more than " + std::to_string(tolerance) + " in:" +
        mismatches);
}

void RunCase(const std::string& name) {
    if (name == "uniform-green") {
        TestUniform(nv::Style::GreenPhosphor);
    } else if (name == "uniform-white") {
        TestUniform(nv::Style::WhitePhosphor);
    } else if (name == "monochrome") {
        TestMonochrome();
    } else if (name == "adaptation") {
        TestAdaptation();
    } else if (name == "fade") {
        TestFade();
    } else if (name == "fade-hold") {
        TestFadeHold();
    } else if (name == "fade-release") {
        TestFadeRelease();
    } else if (name == "glare-green") {
        TestGlare(nv::Style::GreenPhosphor);
    } else if (name == "glare-white") {
        TestGlare(nv::Style::WhitePhosphor);
    } else if (name == "halo") {
        TestHalo();
    } else if (name == "grain") {
        TestGrain();
    } else if (name == "sub-rectangle") {
        TestSubRectangle();
    } else if (name == "resize") {
        TestResize();
    } else if (name == "samples") {
        TestSamples();
    } else if (name == "fast-adaptation") {
        TestFastAdaptation();
    } else if (name == "gl-parity") {
        TestGlParity();
    } else {
        throw std::runtime_error("Unknown case " + name);
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: gpu_night_vision_tests <case>\n");
        return 1;
    }
    const std::string name = argv[1];
    try {
        Require(SDL_Init(SDL_INIT_VIDEO), SDL_GetError());
        RunCase(name);
        SDL_Quit();
        std::printf("night-vision-%s passed\n", name.c_str());
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "night-vision-%s: %s\n", name.c_str(), error.what());
        return 1;
    }
}
