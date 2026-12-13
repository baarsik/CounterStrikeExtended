#define GL_GLEXT_PROTOTYPES
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include "metal_session.h"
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
// GL and Metal run the same chain with separately rounded RGBA8 intermediates.
constexpr int kParityTolerance = 4;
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

// One Metal session at the fixture size and the effect owner under test.
class MetalFixture {
public:
    explicit MetalFixture(unsigned samples = kSingleSample) {
        std::string error;
        Require(session_.Initialize(nullptr, true, error), error);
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

private:
    MetalSession session_;
    std::unique_ptr<RadarRendererGpu> effects_;
};

void TestUniform(nv::Style style) {
    MetalFixture metal;
    metal.Render(Grey(kDarkByte));
    metal.ApplyFull(TestFrame(style));
    const Image pixels = metal.Read();
    RequireNear(Center(pixels), Oracle(style, Unit(kDarkByte)), kByteTolerance, "Center pixel");
    const nv::Rgb centerColor = Expected(style, Unit(kDarkByte), Unit(kDarkByte));
    RequireNear(At(pixels, 0, 0), Bytes(centerColor, PixelVignette(0, 0, kWidth, kHeight)), kVignetteTolerance,
        "Corner pixel");
}

void TestMonochrome() {
    MetalFixture metal;
    const nv::Frame frame = TestFrame();
    const Pixel grey = metal.RenderApplyCenter(Grey(kBrightByte), frame);
    const Pixel red = metal.RenderApplyCenter(Solid(kRedByte, 0, 0), frame);
    RequireNear(red, grey, kByteTolerance, "Red and grey of equal luminance");
}

void TestAdaptation() {
    MetalFixture metal;
    nv::Frame frame = TestFrame();
    metal.RenderApplyCenter(Grey(kDarkByte), frame);
    frame.resetAdaptation = false;
    frame.brightenWeight = kBrightenStep;
    frame.darkenWeight = kDarkenStep;
    const Pixel center = metal.RenderApplyCenter(Grey(kBrightByte), frame);
    const float dark = Unit(kDarkByte);
    const float bright = Unit(kBrightByte);
    const float adapted = dark + (bright - dark) * kBrightenStep;
    RequireNear(center, Bytes(Expected(frame.style, adapted, bright)), kByteTolerance, "Partially adapted frame");
}

void TestFade() {
    MetalFixture metal;
    nv::Frame frame = TestFrame();
    const Pixel plain = metal.RenderApplyCenter(Grey(kDarkByte), frame);
    frame.fadeLuminance = kWhiteFade.luminance;
    frame.fadeOpacity = kWhiteFade.opacity;
    const Pixel faded = metal.RenderApplyCenter(Grey(kDarkByte), frame);
    const float dark = Unit(kDarkByte);
    const float adapted = nv::MeasuredWithFade(dark, kWhiteFade);
    RequireNear(faded, Bytes(Expected(frame.style, adapted, nv::LitLuminance(dark, kWhiteFade))), kByteTolerance,
        "A bright fade lowers the gain and its light enters the tube");
    Require(faded[1] > plain[1], "A bright fade must glare through the tube");
}

// A bright fade, then the same fade at a lower opacity: adaptation holds at the flash instead of darkening, and
// darkens again once the fade is gone.
void TestFadeHold() {
    MetalFixture metal;
    nv::Frame frame = TestFrame();
    frame.fadeLuminance = kWhiteFade.luminance;
    frame.fadeOpacity = kWhiteFade.opacity;
    frame.holdFade = true;
    metal.RenderApplyCenter(Grey(kDarkByte), frame);
    frame.resetAdaptation = false;
    frame.fadeOpacity = kModerateFade.opacity;
    const Pixel held = metal.RenderApplyCenter(Grey(kDarkByte), frame);
    const float dark = Unit(kDarkByte);
    const float peak = nv::MeasuredWithFade(dark, kWhiteFade);
    RequireNear(held, Bytes(Expected(frame.style, peak, nv::LitLuminance(dark, kModerateFade))), kByteTolerance,
        "Adaptation must hold while the fade fades");
    frame.fadeOpacity = 0.0f;
    RequireNear(metal.RenderApplyCenter(Grey(kDarkByte), frame), Oracle(frame.style, dark), kByteTolerance,
        "Adaptation must darken once the fade is gone");
}

// Without the hold (a stay-out fade, or a fade past the hold cap) adaptation darkens under a bright fade.
void TestFadeRelease() {
    MetalFixture metal;
    nv::Frame frame = TestFrame();
    frame.fadeLuminance = kWhiteFade.luminance;
    frame.fadeOpacity = kWhiteFade.opacity;
    metal.RenderApplyCenter(Grey(kDarkByte), frame);
    frame.resetAdaptation = false;
    frame.fadeOpacity = kModerateFade.opacity;
    const float dark = Unit(kDarkByte);
    const float measured = nv::MeasuredWithFade(dark, kModerateFade);
    RequireNear(metal.RenderApplyCenter(Grey(kDarkByte), frame),
        Bytes(Expected(frame.style, measured, nv::LitLuminance(dark, kModerateFade))), kByteTolerance,
        "Adaptation must darken under a fade that does not hold");
}

// A dark scene adapted to full gain, then a moderate bright fade before adaptation moves: the glare saturates.
void TestGlare(nv::Style style) {
    MetalFixture metal;
    nv::Frame frame = TestFrame(style);
    const Pixel plain = metal.RenderApplyCenter(Grey(kDarkByte), frame);
    frame.resetAdaptation = false;
    frame.brightenWeight = 0.0f;
    frame.darkenWeight = 0.0f;
    frame.fadeLuminance = kModerateFade.luminance;
    frame.fadeOpacity = kModerateFade.opacity;
    const Pixel glare = metal.RenderApplyCenter(Grey(kDarkByte), frame);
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
    MetalFixture metal;
    metal.Render(SquareScene());
    metal.ApplyFull(TestFrame());
    const Image pixels = metal.Read();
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
    MetalFixture metal;
    nv::Frame frame = TestFrame();
    frame.grainScale = 1.0f;
    metal.Render(Grey(kDarkByte));
    metal.ApplyFull(frame);
    const Image first = metal.Read();
    Require(Deviation(first) > kGrainMinimumDeviation, "Grain must vary per pixel");
    frame.grainSeed = kOtherGrainSeed;
    metal.Render(Grey(kDarkByte));
    metal.ApplyFull(frame);
    Require(first != metal.Read(), "A different grain seed must change the pattern");
}

// Applies to a dark grey frame and checks the rectangle's center and corner and that nothing outside it changed.
// The frame never requests a reset and never moves the adaptation, so first use, every size change and re-creation
// must restart adaptation from the current measurement by themselves.
void RequireRectangle(MetalFixture& metal, int left, int bottom, int width, int height, const std::string& label) {
    nv::Frame frame = TestFrame();
    frame.resetAdaptation = false;
    frame.brightenWeight = 0.0f;
    frame.darkenWeight = 0.0f;
    metal.Render(Grey(kDarkByte));
    metal.Apply(frame, left, bottom, width, height);
    const Image pixels = metal.Read();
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
    MetalFixture metal;
    RequireRectangle(metal, kRectX, kRectY, kRectWidth, kRectHeight, "Sub-rectangle");
}

void TestResize() {
    MetalFixture metal;
    RequireRectangle(metal, 0, 0, kWidth, kHeight, "Full size");
    RequireRectangle(metal, 0, 0, kSmallWidth, kSmallHeight, "Shrunk");
    RequireRectangle(metal, 0, 0, kWidth, kHeight, "Grown");
    metal.Recreate();
    RequireRectangle(metal, 0, 0, kWidth, kHeight, "After re-creation");
}

std::array<Pixel, 2> ApplySquare(unsigned samples) {
    MetalFixture metal(samples);
    metal.Render(SquareScene());
    metal.ApplyFull(TestFrame());
    const Image pixels = metal.Read();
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
    MetalFixture metal;
    nv::Frame frame = TestFrame();
    metal.RenderApplyCenter(Grey(kStartByte), frame);
    frame.resetAdaptation = false;
    frame.brightenWeight = nv::AdaptationWeight(kFrameSeconds, nv::kBrightenSeconds);
    frame.darkenWeight = nv::AdaptationWeight(kFrameSeconds, nv::kDarkenSeconds);
    const float target = Unit(kTargetByte);
    float adapted = Unit(kStartByte);
    for (int step = 0; step < kFrames; ++step) {
        // The composite overwrote the scene; restore it for every frame.
        metal.Render(Grey(kTargetByte));
        metal.ApplyFull(frame);
        // One submission per frame, as presentation does in the engine.
        metal.Finish();
        adapted += (target - adapted) * frame.darkenWeight;
    }
    const Pixel center = metal.RenderApplyCenter(Grey(kTargetByte), frame);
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

private:
    SDL_Window* window_ = nullptr;
    SDL_GLContext context_ = nullptr;
    GLuint framebuffer_ = 0;
    GLuint color_ = 0;
    NightVisionGl vision_;
};

void RequireParity(const Image& reference, const Image& actual, const std::string& label) {
    int maximum = 0;
    std::size_t worst = 0;
    for (std::size_t index = 0; index < actual.size(); ++index) {
        const int delta = std::abs(int(actual[index]) - int(reference[index]));
        if (delta > maximum) {
            maximum = delta;
            worst = index;
        }
    }
    const std::size_t pixel = worst / kChannels;
    std::printf("%s max component delta %d at (%zu, %zu) channel %zu\n", label.c_str(), maximum, pixel % kWidth,
        pixel / kWidth, worst % kChannels);
    Require(maximum <= kParityTolerance, label + ": Metal differs from OpenGL");
}

struct Rectangle {
    int x;
    int y;
    int width;
    int height;
};

constexpr Rectangle kFullRectangle{0, 0, kWidth, kHeight};

void RequireFrameParity(GlFixture& gl, MetalFixture& metal, const Scene& scene, const nv::Frame& frame,
    const Rectangle& rectangle, const std::string& label) {
    gl.Render(scene);
    gl.Apply(frame, rectangle.x, rectangle.y, rectangle.width, rectangle.height);
    metal.Render(scene);
    metal.Apply(frame, rectangle.x, rectangle.y, rectangle.width, rectangle.height);
    RequireParity(gl.Read(), metal.Read(), label);
}

// A reset frame, then a partial adaptation step with exposure compensation, then the same step with grain (the hash
// must be keyed on the same pixels on both backends), then grain in a sub-rectangle, whose size change restarts
// adaptation and whose capture must come from the same rows, then a bright fade, a weaker held one, and the white ramp.
void TestGlParity() {
    constexpr float kStepExposure = 0.5f;
    constexpr float kParityGrainSeed = 37.0f;
    GlFixture gl;
    MetalFixture metal;
    nv::Frame frame = TestFrame();
    RequireFrameParity(gl, metal, ParityScene(false), frame, kFullRectangle, "reset");
    frame.resetAdaptation = false;
    frame.brightenWeight = kBrightenStep;
    frame.darkenWeight = kDarkenStep;
    frame.exposureEv = kStepExposure;
    RequireFrameParity(gl, metal, ParityScene(true), frame, kFullRectangle, "step");
    frame.grainScale = 1.0f;
    frame.grainSeed = kParityGrainSeed;
    RequireFrameParity(gl, metal, ParityScene(true), frame, kFullRectangle, "grain");
    RequireFrameParity(gl, metal, ParityScene(true), frame, {kRectX, kRectY, kRectWidth, kRectHeight},
        "sub-rectangle");
    frame.fadeLuminance = kModerateFade.luminance;
    frame.fadeOpacity = kModerateFade.opacity;
    RequireFrameParity(gl, metal, ParityScene(true), frame, {kRectX, kRectY, kRectWidth, kRectHeight}, "fade");
    // The last frame moved adaptation a kBrightenStep share toward the fade; half of that opacity measures below it
    // but above the scene, so both backends take the hold branch.
    frame.holdFade = true;
    frame.fadeOpacity = kModerateFade.opacity * kBrightenStep / 2.0f;
    RequireFrameParity(gl, metal, ParityScene(true), frame, {kRectX, kRectY, kRectWidth, kRectHeight}, "fade-hold");
    frame.style = nv::Style::WhitePhosphor;
    RequireFrameParity(gl, metal, ParityScene(true), frame, {kRectX, kRectY, kRectWidth, kRectHeight}, "white");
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
        std::fprintf(stderr, "usage: metal_night_vision_tests <case>\n");
        return 1;
    }
    const std::string name = argv[1];
    try {
        Require(SDL_Init(SDL_INIT_VIDEO), SDL_GetError());
        RunCase(name);
        SDL_Quit();
        std::printf("metal-night-vision-%s passed\n", name.c_str());
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "metal-night-vision-%s: %s\n", name.c_str(), error.what());
        return 1;
    }
}
