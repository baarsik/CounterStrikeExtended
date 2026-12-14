#define GL_SILENCE_DEPRECATION
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>
#include "night_vision_gl.h"
#include "night_vision_policy.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace nv = cse::nightvision;
using cse::render::NightVisionGl;

constexpr int Width = 128;
constexpr int Height = 96;
constexpr int Channels = 4;
constexpr float ByteScale = 255.0f;
constexpr int ByteTolerance = 2;
constexpr int VignetteTolerance = 3;
constexpr int DarkByte = 13;
constexpr int BrightByte = 51;
// 240 * 0.2126 lands within 0.02 of byte 51, so this red has the luminance of the bright grey.
constexpr int RedByte = 240;
constexpr int WhiteByte = 255;
constexpr float BrightenStep = 0.25f;
constexpr float DarkenStep = 0.5f;
constexpr nv::FadeLight WhiteFade{1.0f, 0.8f};
constexpr nv::FadeLight ModerateFade{1.0f, 0.3f};
constexpr int SquareSize = 16;
constexpr int NearHaloDistance = 6;
constexpr int FarHaloDistance = 48;
constexpr int GrainBlock = 32;
constexpr float GrainMinimumDeviation = 1.0f;
constexpr float OtherGrainSeed = 517.0f;
constexpr int RectX = 16;
constexpr int RectY = 16;
constexpr int RectWidth = 64;
constexpr int RectHeight = 48;
constexpr int SmallWidth = 64;
constexpr int SmallHeight = 48;
constexpr int Samples = 4;
constexpr float PixelCenter = 0.5f;

using Pixel = std::array<int, 3>;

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
    return static_cast<float>(byte) / ByteScale;
}

int ToByte(float value) {
    return static_cast<int>(std::lround((std::min)((std::max)(value, 0.0f), 1.0f) * ByteScale));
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
    return nv::Vignette((x + PixelCenter) / width, (y + PixelCenter) / height);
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

void Fill(int red, int green, int blue) {
    glDisable(GL_SCISSOR_TEST);
    glClearColor(Unit(red), Unit(green), Unit(blue), 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

void FillGrey(int value) {
    Fill(value, value, value);
}

// Clears a rectangle given in GL window coordinates (bottom-left origin).
void FillRect(int x, int y, int width, int height, int value) {
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, width, height);
    glClearColor(Unit(value), Unit(value), Unit(value), 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}

std::vector<unsigned char> ReadAll() {
    std::vector<unsigned char> pixels(static_cast<std::size_t>(Width) * Height * Channels);
    glReadPixels(0, 0, Width, Height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    return pixels;
}

Pixel At(const std::vector<unsigned char>& pixels, int x, int y) {
    const std::size_t offset = (static_cast<std::size_t>(y) * Width + x) * Channels;
    return {pixels[offset], pixels[offset + 1], pixels[offset + 2]};
}

Pixel ReadPixel(int x, int y) {
    std::array<unsigned char, Channels> pixel{};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
    return {pixel[0], pixel[1], pixel[2]};
}

void RequireApply(NightVisionGl& vision, const nv::Frame& frame, int x, int y, int width, int height) {
    Require(vision.Apply(frame, x, y, width, height), "Apply failed: " + vision.LastError());
}

void RequireNoGlError() {
    const GLenum error = glGetError();
    Require(error == GL_NO_ERROR, "GL error " + std::to_string(error));
}

Pixel ApplyGrey(NightVisionGl& vision, const nv::Frame& frame, int grey) {
    FillGrey(grey);
    RequireApply(vision, frame, 0, 0, Width, Height);
    return ReadPixel(Width / 2, Height / 2);
}

void TestNoContext() {
    NightVisionGl vision;
    Require(!vision.Supported(), "Supported must be false without a context");
    Require(!vision.LastError().empty(), "A missing context must explain itself");
    Require(!vision.Apply(TestFrame(), 0, 0, Width, Height), "Apply must fail without a context");
}

void TestUniform(nv::Style style) {
    NightVisionGl vision;
    Require(vision.Supported(), "Supported failed: " + vision.LastError());
    FillGrey(DarkByte);
    RequireApply(vision, TestFrame(style), 0, 0, Width, Height);
    const Pixel center = ReadPixel(Width / 2, Height / 2);
    RequireNear(center, Oracle(style, Unit(DarkByte)), ByteTolerance, "Center pixel");
    const nv::Rgb centerColor = Expected(style, Unit(DarkByte), Unit(DarkByte));
    RequireNear(ReadPixel(0, 0), Bytes(centerColor, PixelVignette(0, 0, Width, Height)), VignetteTolerance,
        "Corner pixel");
    RequireNoGlError();
    vision.Shutdown();
}

void TestMonochrome() {
    NightVisionGl vision;
    FillGrey(BrightByte);
    const nv::Frame frame = TestFrame();
    RequireApply(vision, frame, 0, 0, Width, Height);
    const Pixel grey = ReadPixel(Width / 2, Height / 2);
    Fill(RedByte, 0, 0);
    RequireApply(vision, frame, 0, 0, Width, Height);
    RequireNear(ReadPixel(Width / 2, Height / 2), grey, ByteTolerance, "Red and grey of equal luminance");
    RequireNoGlError();
    vision.Shutdown();
}

void TestAdaptation() {
    NightVisionGl vision;
    nv::Frame frame = TestFrame();
    ApplyGrey(vision, frame, DarkByte);
    frame.resetAdaptation = false;
    frame.brightenWeight = BrightenStep;
    frame.darkenWeight = DarkenStep;
    const Pixel center = ApplyGrey(vision, frame, BrightByte);
    const float dark = Unit(DarkByte);
    const float bright = Unit(BrightByte);
    const float adapted = dark + (bright - dark) * BrightenStep;
    RequireNear(center, Bytes(Expected(frame.style, adapted, bright)), ByteTolerance, "Partially adapted frame");
    RequireNoGlError();
    vision.Shutdown();
}

void TestFade() {
    NightVisionGl vision;
    nv::Frame frame = TestFrame();
    const Pixel plain = ApplyGrey(vision, frame, DarkByte);
    frame.fadeLuminance = WhiteFade.luminance;
    frame.fadeOpacity = WhiteFade.opacity;
    const Pixel faded = ApplyGrey(vision, frame, DarkByte);
    const float dark = Unit(DarkByte);
    const float adapted = nv::MeasuredWithFade(dark, WhiteFade);
    RequireNear(faded, Bytes(Expected(frame.style, adapted, nv::LitLuminance(dark, WhiteFade))), ByteTolerance,
        "A bright fade lowers the gain and its light enters the tube");
    Require(faded[1] > plain[1], "A bright fade must glare through the tube");
    RequireNoGlError();
    vision.Shutdown();
}

// A bright fade, then the same fade at a lower opacity: adaptation holds at the flash instead of darkening, and
// darkens again once the fade is gone.
void TestFadeHold() {
    NightVisionGl vision;
    nv::Frame frame = TestFrame();
    frame.fadeLuminance = WhiteFade.luminance;
    frame.fadeOpacity = WhiteFade.opacity;
    frame.holdFade = true;
    ApplyGrey(vision, frame, DarkByte);
    frame.resetAdaptation = false;
    frame.fadeOpacity = ModerateFade.opacity;
    const Pixel held = ApplyGrey(vision, frame, DarkByte);
    const float dark = Unit(DarkByte);
    const float peak = nv::MeasuredWithFade(dark, WhiteFade);
    RequireNear(held, Bytes(Expected(frame.style, peak, nv::LitLuminance(dark, ModerateFade))), ByteTolerance,
        "Adaptation must hold while the fade fades");
    frame.fadeOpacity = 0.0f;
    RequireNear(ApplyGrey(vision, frame, DarkByte), Oracle(frame.style, dark), ByteTolerance,
        "Adaptation must darken once the fade is gone");
    RequireNoGlError();
    vision.Shutdown();
}

// Without the hold (a stay-out fade, or a fade past the hold cap) adaptation darkens under a bright fade.
void TestFadeRelease() {
    NightVisionGl vision;
    nv::Frame frame = TestFrame();
    frame.fadeLuminance = WhiteFade.luminance;
    frame.fadeOpacity = WhiteFade.opacity;
    ApplyGrey(vision, frame, DarkByte);
    frame.resetAdaptation = false;
    frame.fadeOpacity = ModerateFade.opacity;
    const float dark = Unit(DarkByte);
    const float measured = nv::MeasuredWithFade(dark, ModerateFade);
    RequireNear(ApplyGrey(vision, frame, DarkByte),
        Bytes(Expected(frame.style, measured, nv::LitLuminance(dark, ModerateFade))), ByteTolerance,
        "Adaptation must darken under a fade that does not hold");
    RequireNoGlError();
    vision.Shutdown();
}

// A dark scene adapted to full gain, then a moderate bright fade before adaptation moves: the glare saturates.
void TestGlare(nv::Style style) {
    NightVisionGl vision;
    nv::Frame frame = TestFrame(style);
    const Pixel plain = ApplyGrey(vision, frame, DarkByte);
    frame.resetAdaptation = false;
    frame.brightenWeight = 0.0f;
    frame.darkenWeight = 0.0f;
    frame.fadeLuminance = ModerateFade.luminance;
    frame.fadeOpacity = ModerateFade.opacity;
    const Pixel glare = ApplyGrey(vision, frame, DarkByte);
    const float dark = Unit(DarkByte);
    RequireNear(glare, Bytes(Expected(style, dark, nv::LitLuminance(dark, ModerateFade))), ByteTolerance,
        "Glare under a moderate fade");
    const Pixel high = Bytes(nv::Ramp(style, 1.0f));
    const Pixel mid = Bytes(nv::Ramp(style, nv::kRampMidpoint));
    for (std::size_t channel = 0; channel < glare.size(); ++channel) {
        Require(std::abs(glare[channel] - high[channel]) < std::abs(plain[channel] - high[channel]),
            "The glare must sit closer to the ramp highlight than the plain scene");
        Require(std::abs(glare[channel] - high[channel]) <= std::abs(mid[channel] - high[channel]) / 4,
            "The glare must saturate toward the ramp highlight: got " + Describe(glare));
    }
    RequireNoGlError();
    vision.Shutdown();
}

// Black scene with a white square in the middle.
void DrawSquareScene() {
    FillGrey(0);
    FillRect((Width - SquareSize) / 2, (Height - SquareSize) / 2, SquareSize, SquareSize, WhiteByte);
}

void TestHalo() {
    NightVisionGl vision;
    DrawSquareScene();
    RequireApply(vision, TestFrame(), 0, 0, Width, Height);
    const int squareRight = (Width + SquareSize) / 2;
    const int row = Height / 2;
    const Pixel nearPixel = ReadPixel(squareRight + NearHaloDistance, row);
    const Pixel farPixel = ReadPixel(squareRight + FarHaloDistance, row);
    Require(nearPixel[1] > farPixel[1], "Halo must fall off with distance");
    const nv::Rgb shadow = nv::Ramp(nv::Style::GreenPhosphor, 0.0f);
    const Pixel nearShadow = Bytes(shadow, PixelVignette(squareRight + NearHaloDistance, row, Width, Height));
    Require(nearPixel[1] > nearShadow[1] + VignetteTolerance, "Halo must glow beyond the square: got " +
        Describe(nearPixel) + ", shadow " + Describe(nearShadow));
    const float vignette = PixelVignette(squareRight + FarHaloDistance, row, Width, Height);
    RequireNear(farPixel, Bytes(shadow, vignette), VignetteTolerance,
        "Far from the square only the shadow color remains");
    RequireNoGlError();
    vision.Shutdown();
}

double Deviation(const std::vector<unsigned char>& pixels) {
    const int left = (Width - GrainBlock) / 2;
    const int bottom = (Height - GrainBlock) / 2;
    double sum = 0.0;
    double squares = 0.0;
    for (int y = bottom; y < bottom + GrainBlock; ++y) {
        for (int x = left; x < left + GrainBlock; ++x) {
            const double value = At(pixels, x, y)[1];
            sum += value;
            squares += value * value;
        }
    }
    const double count = static_cast<double>(GrainBlock) * GrainBlock;
    const double mean = sum / count;
    return std::sqrt((std::max)(squares / count - mean * mean, 0.0));
}

void TestGrain() {
    NightVisionGl vision;
    nv::Frame frame = TestFrame();
    frame.grainScale = 1.0f;
    FillGrey(DarkByte);
    RequireApply(vision, frame, 0, 0, Width, Height);
    const auto first = ReadAll();
    Require(Deviation(first) > GrainMinimumDeviation, "Grain must vary per pixel");
    frame.grainSeed = OtherGrainSeed;
    FillGrey(DarkByte);
    RequireApply(vision, frame, 0, 0, Width, Height);
    const auto second = ReadAll();
    Require(first != second, "A different grain seed must change the pattern");
    RequireNoGlError();
    vision.Shutdown();
}

// Applies to a dark grey frame and checks the rectangle's center and corner and that nothing outside it changed.
void RequireRectangle(NightVisionGl& vision, int left, int bottom, int width, int height, const std::string& label) {
    FillGrey(DarkByte);
    RequireApply(vision, TestFrame(), left, bottom, width, height);
    const auto pixels = ReadAll();
    const Pixel untouched{DarkByte, DarkByte, DarkByte};
    for (int y = 0; y < Height; ++y) {
        for (int x = 0; x < Width; ++x) {
            const bool inside = x >= left && x < left + width && y >= bottom && y < bottom + height;
            if (!inside) {
                RequireNear(At(pixels, x, y), untouched, 0, label + ": pixel outside the rectangle changed");
            }
        }
    }
    const nv::Rgb centerColor = Expected(nv::Style::GreenPhosphor, Unit(DarkByte), Unit(DarkByte));
    RequireNear(At(pixels, left + width / 2, bottom + height / 2), Bytes(centerColor), ByteTolerance,
        label + ": rectangle center");
    RequireNear(At(pixels, left, bottom), Bytes(centerColor, PixelVignette(0, 0, width, height)),
        VignetteTolerance, label + ": vignette follows the rectangle");
    RequireNoGlError();
}

void TestSubRectangle() {
    NightVisionGl vision;
    RequireRectangle(vision, RectX, RectY, RectWidth, RectHeight, "Sub-rectangle");
    vision.Shutdown();
}

template<typename Function>
Function Load(const char* name) {
    const auto function = reinterpret_cast<Function>(SDL_GL_GetProcAddress(name));
    Require(function != nullptr, std::string("Missing GL entry point ") + name);
    return function;
}

struct FramebufferApi {
    PFNGLGENFRAMEBUFFERSPROC genFramebuffers = Load<PFNGLGENFRAMEBUFFERSPROC>("glGenFramebuffersEXT");
    PFNGLBINDFRAMEBUFFERPROC bindFramebuffer = Load<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebufferEXT");
    PFNGLDELETEFRAMEBUFFERSPROC deleteFramebuffers = Load<PFNGLDELETEFRAMEBUFFERSPROC>("glDeleteFramebuffersEXT");
    PFNGLGENRENDERBUFFERSPROC genRenderbuffers = Load<PFNGLGENRENDERBUFFERSPROC>("glGenRenderbuffersEXT");
    PFNGLBINDRENDERBUFFERPROC bindRenderbuffer = Load<PFNGLBINDRENDERBUFFERPROC>("glBindRenderbufferEXT");
    PFNGLRENDERBUFFERSTORAGEPROC storage = Load<PFNGLRENDERBUFFERSTORAGEPROC>("glRenderbufferStorageEXT");
    PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC storageMultisample =
        Load<PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC>("glRenderbufferStorageMultisampleEXT");
    PFNGLFRAMEBUFFERRENDERBUFFERPROC attach =
        Load<PFNGLFRAMEBUFFERRENDERBUFFERPROC>("glFramebufferRenderbufferEXT");
    PFNGLDELETERENDERBUFFERSPROC deleteRenderbuffers =
        Load<PFNGLDELETERENDERBUFFERSPROC>("glDeleteRenderbuffersEXT");
    PFNGLCHECKFRAMEBUFFERSTATUSPROC check = Load<PFNGLCHECKFRAMEBUFFERSTATUSPROC>("glCheckFramebufferStatusEXT");
    PFNGLBLITFRAMEBUFFERPROC blit = Load<PFNGLBLITFRAMEBUFFERPROC>("glBlitFramebufferEXT");
};

// An offscreen RGBA8 color target, optionally multisampled.
struct Offscreen {
    const FramebufferApi& api;
    GLuint framebuffer = 0;
    GLuint renderbuffer = 0;

    Offscreen(const FramebufferApi& functions, int samples) : api(functions) {
        api.genFramebuffers(1, &framebuffer);
        api.genRenderbuffers(1, &renderbuffer);
        api.bindRenderbuffer(GL_RENDERBUFFER, renderbuffer);
        if (samples > 0) {
            api.storageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, Width, Height);
        } else {
            api.storage(GL_RENDERBUFFER, GL_RGBA8, Width, Height);
        }
        api.bindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        api.attach(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, renderbuffer);
        Require(api.check(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Offscreen target incomplete");
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        api.bindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    ~Offscreen() {
        api.deleteFramebuffers(1, &framebuffer);
        api.deleteRenderbuffers(1, &renderbuffer);
    }

    Offscreen(const Offscreen&) = delete;
    Offscreen& operator=(const Offscreen&) = delete;
};

GLuint TrivialProgram() {
    const auto createShader = Load<PFNGLCREATESHADERPROC>("glCreateShader");
    const auto shaderSource = Load<PFNGLSHADERSOURCEPROC>("glShaderSource");
    const auto compileShader = Load<PFNGLCOMPILESHADERPROC>("glCompileShader");
    const auto createProgram = Load<PFNGLCREATEPROGRAMPROC>("glCreateProgram");
    const auto attachShader = Load<PFNGLATTACHSHADERPROC>("glAttachShader");
    const auto linkProgram = Load<PFNGLLINKPROGRAMPROC>("glLinkProgram");
    const auto getProgram = Load<PFNGLGETPROGRAMIVPROC>("glGetProgramiv");
    const char* source = "#version 120\nvoid main() {\n    gl_FragColor = vec4(1.0);\n}\n";
    const GLuint shader = createShader(GL_FRAGMENT_SHADER);
    shaderSource(shader, 1, &source, nullptr);
    compileShader(shader);
    const GLuint program = createProgram();
    attachShader(program, shader);
    linkProgram(program);
    GLint linked = GL_FALSE;
    getProgram(program, GL_LINK_STATUS, &linked);
    Require(linked == GL_TRUE, "Trivial program must link");
    return program;
}

void TestState() {
    const FramebufferApi api;
    const auto activeTexture = Load<PFNGLACTIVETEXTUREPROC>("glActiveTexture");
    const auto blendEquation = Load<PFNGLBLENDEQUATIONPROC>("glBlendEquation");
    const auto useProgram = Load<PFNGLUSEPROGRAMPROC>("glUseProgram");
    const auto deleteProgram = Load<PFNGLDELETEPROGRAMPROC>("glDeleteProgram");
    constexpr int BoundUnits = 3;
    constexpr GLenum CallerUnit = GL_TEXTURE1;
    const Offscreen drawTarget(api, 0);
    const Offscreen readTarget(api, 0);
    std::array<GLuint, BoundUnits> textures{};
    glGenTextures(BoundUnits, textures.data());
    for (int unit = 0; unit < BoundUnits; ++unit) {
        activeTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, textures[unit]);
    }
    activeTexture(CallerUnit);
    blendEquation(GL_FUNC_REVERSE_SUBTRACT);
    api.bindFramebuffer(GL_DRAW_FRAMEBUFFER, drawTarget.framebuffer);
    FillGrey(DarkByte);
    api.bindFramebuffer(GL_READ_FRAMEBUFFER, readTarget.framebuffer);
    glMatrixMode(GL_TEXTURE);
    useProgram(0);

    NightVisionGl vision;
    RequireApply(vision, TestFrame(), 0, 0, Width, Height);
    GLint value = 0;
    glGetIntegerv(GL_BLEND_EQUATION, &value);
    Require(value == GL_FUNC_REVERSE_SUBTRACT, "Blend equation must be restored");
    glGetIntegerv(GL_MATRIX_MODE, &value);
    Require(value == GL_TEXTURE, "Matrix mode must be restored");
    glGetIntegerv(GL_CURRENT_PROGRAM, &value);
    Require(value == 0, "Program 0 must stay bound");
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &value);
    Require(value == static_cast<GLint>(readTarget.framebuffer), "Read framebuffer must be restored");
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &value);
    Require(value == static_cast<GLint>(drawTarget.framebuffer), "Draw framebuffer must be restored");
    glGetIntegerv(GL_ACTIVE_TEXTURE, &value);
    Require(value == static_cast<GLint>(CallerUnit), "Active texture unit must be restored");
    for (int unit = 0; unit < BoundUnits; ++unit) {
        activeTexture(GL_TEXTURE0 + unit);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &value);
        Require(value == static_cast<GLint>(textures[unit]), "Texture binding must be restored on every unit");
    }
    activeTexture(GL_TEXTURE0);
    glMatrixMode(GL_MODELVIEW);

    const GLuint program = TrivialProgram();
    FillGrey(DarkByte);
    useProgram(program);
    RequireApply(vision, TestFrame(), 0, 0, Width, Height);
    glGetIntegerv(GL_CURRENT_PROGRAM, &value);
    Require(value == static_cast<GLint>(program), "A bound program must be restored");
    useProgram(0);
    deleteProgram(program);

    api.bindFramebuffer(GL_READ_FRAMEBUFFER, drawTarget.framebuffer);
    RequireNear(ReadPixel(Width / 2, Height / 2), Oracle(nv::Style::GreenPhosphor, Unit(DarkByte)), ByteTolerance,
        "The draw framebuffer must receive the result");
    api.bindFramebuffer(GL_FRAMEBUFFER, 0);
    blendEquation(GL_FUNC_ADD);
    vision.Shutdown();
    glDeleteTextures(BoundUnits, textures.data());
    RequireNoGlError();
}

std::array<Pixel, 2> ApplyOffscreen(const FramebufferApi& api, int samples) {
    const Offscreen target(api, samples);
    const Offscreen resolved(api, 0);
    api.bindFramebuffer(GL_FRAMEBUFFER, target.framebuffer);
    DrawSquareScene();
    NightVisionGl vision;
    RequireApply(vision, TestFrame(), 0, 0, Width, Height);
    vision.Shutdown();
    api.bindFramebuffer(GL_READ_FRAMEBUFFER, target.framebuffer);
    api.bindFramebuffer(GL_DRAW_FRAMEBUFFER, resolved.framebuffer);
    api.blit(0, 0, Width, Height, 0, 0, Width, Height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    api.bindFramebuffer(GL_READ_FRAMEBUFFER, resolved.framebuffer);
    const int haloX = (Width + SquareSize) / 2 + NearHaloDistance;
    const std::array<Pixel, 2> result{ReadPixel(Width / 2, Height / 2), ReadPixel(haloX, Height / 2)};
    api.bindFramebuffer(GL_FRAMEBUFFER, 0);
    return result;
}

void TestMultisample() {
    GLint maximumSamples = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &maximumSamples);
    Require(maximumSamples >= Samples, "The context must support 4-sample framebuffers");
    const FramebufferApi api;
    const auto single = ApplyOffscreen(api, 0);
    const auto multi = ApplyOffscreen(api, Samples);
    RequireNear(multi[0], single[0], ByteTolerance, "Multisampled center");
    RequireNear(multi[1], single[1], ByteTolerance, "Multisampled halo");
    RequireNoGlError();
}

void TestResize() {
    NightVisionGl vision;
    RequireRectangle(vision, 0, 0, Width, Height, "Full size");
    RequireRectangle(vision, 0, 0, SmallWidth, SmallHeight, "Shrunk");
    RequireRectangle(vision, 0, 0, Width, Height, "Grown");
    vision.Shutdown();
    RequireRectangle(vision, 0, 0, Width, Height, "After shutdown");
    vision.Shutdown();
}

// At 1000 fps each frame moves the adaptation by a sixth of a percent of the remaining difference. The stored
// value must keep following it instead of stalling once a step falls below the storage precision.
void TestFastAdaptation() {
    constexpr int StartByte = 102;
    constexpr int TargetByte = 64;
    constexpr float FrameSeconds = 0.001f;
    constexpr int Frames = 1200;
    NightVisionGl vision;
    nv::Frame frame = TestFrame();
    ApplyGrey(vision, frame, StartByte);
    frame.resetAdaptation = false;
    frame.brightenWeight = nv::AdaptationWeight(FrameSeconds, nv::kBrightenSeconds);
    frame.darkenWeight = nv::AdaptationWeight(FrameSeconds, nv::kDarkenSeconds);
    const float target = Unit(TargetByte);
    float adapted = Unit(StartByte);
    FillGrey(TargetByte);
    for (int step = 0; step < Frames; ++step) {
        RequireApply(vision, frame, 0, 0, Width, Height);
        // The composite overwrote the scene; restore it for the next frame.
        FillGrey(TargetByte);
        adapted += (target - adapted) * frame.darkenWeight;
    }
    RequireApply(vision, frame, 0, 0, Width, Height);
    adapted += (target - adapted) * frame.darkenWeight;
    RequireNear(ReadPixel(Width / 2, Height / 2), Bytes(Expected(frame.style, adapted, target)), ByteTolerance,
        "Slow adaptation must keep moving at high frame rates");
    RequireNoGlError();
    vision.Shutdown();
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
    } else if (name == "state") {
        TestState();
    } else if (name == "multisample") {
        TestMultisample();
    } else if (name == "resize") {
        TestResize();
    } else if (name == "fast-adaptation") {
        TestFastAdaptation();
    } else {
        throw std::runtime_error("Unknown case " + name);
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: night_vision_gl_tests <case>\n");
        return 1;
    }
    const std::string name = argv[1];
    try {
        if (name == "no-context") {
            TestNoContext();
            std::printf("night-vision-gl-%s passed\n", name.c_str());
            return 0;
        }
        Require(SDL_Init(SDL_INIT_VIDEO), SDL_GetError());
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
        SDL_Window* window = SDL_CreateWindow("Night vision fixture", Width, Height,
            SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        Require(window != nullptr, SDL_GetError());
        SDL_GLContext context = SDL_GL_CreateContext(window);
        Require(context != nullptr, SDL_GetError());
        glViewport(0, 0, Width, Height);
        RunCase(name);
        SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(window);
        SDL_Quit();
        std::printf("night-vision-gl-%s passed\n", name.c_str());
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "night-vision-gl-%s: %s\n", name.c_str(), error.what());
        return 1;
    }
}
