// Smoked glass composite on the GPU device: the anti-aliased outline, the flat material, and the liquid optics'
// measured exposure, rim light and colour dispersion.
#include "radar_renderer_gpu.h"
#include "gpu_session.h"
#include "test_support.h"
#include "../../../src/public/vgui_glass_optics.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <string>
#include <vector>

using namespace cse::render;
namespace {
constexpr int kSide = 256;
constexpr unsigned kEpoch = 11;
constexpr int kTolerance = 2;
constexpr int kChannels = 4;
constexpr float kByteMaximum = 255.0f;

void Require(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

// A rectangle of the scene in surface coordinates (y down) and its colour.
struct Patch {
    int x;
    int y;
    int width;
    int height;
    std::array<float, 3> rgb;
};

FrameSnapshot Scene(std::initializer_list<Patch> patches) {
    FrameSnapshot frame;
    frame.info.width = kSide;
    frame.info.height = kSide;
    for (const Patch& patch : patches) {
        FrameEvent clear;
        clear.kind = FrameEventKind::Clear;
        clear.clear.mask = kClearColor;
        clear.clear.color = {{patch.rgb[0], patch.rgb[1], patch.rgb[2], 1}};
        clear.clear.scissorEnabled = true;
        // Scissor rectangles count from the bottom-left corner.
        clear.clear.scissor = {{patch.x, kSide - patch.y - patch.height, patch.width, patch.height}};
        frame.events.push_back(clear);
    }
    return frame;
}

class Image {
public:
    explicit Image(std::vector<unsigned char> bytes) : bytes_(std::move(bytes)) {}

    // Readback rows run bottom-up, as glReadPixels; x and y are surface coordinates.
    int At(int x, int y, int channel) const {
        return bytes_[((kSide - 1 - y) * kSide + x) * kChannels + channel];
    }

    int Gray(int x, int y) const {
        return (At(x, y, 0) + At(x, y, 1) + At(x, y, 2)) / 3;
    }

    bool operator==(const Image& other) const {
        return bytes_ == other.bytes_;
    }

private:
    std::vector<unsigned char> bytes_;
};

struct Harness {
    GpuSession session;
    std::unique_ptr<RadarRendererGpu> effects;
    RasterState raster;

    Image Composite(const FrameSnapshot& scene, const cse::ui::BackdropRect& panel, const cse::ui::BackdropStyle& style,
        float radius, float ceiling, const cse::ui::GlassMaterial* material) {
        std::string error;
        Require(session.Render(scene, error), error);
        effects->BeginSmokedFrame();
        Require(!effects->DrawSmoked(panel, panel, kSide, kSide, style, radius, raster, ceiling, material),
            "the first draw requests the capture");
        Require(effects->CaptureSmoked(0, 0, kSide, kSide), "capture");
        Require(effects->DrawSmoked(panel, panel, kSide, kSide, style, radius, raster, ceiling, material), "draw");
        std::vector<unsigned char> bytes(kSide * kSide * kChannels);
        Require(session.ReadPixels(0, 0, kSide, kSide, kChannels, 1, bytes.data(), error), error);
        return Image(std::move(bytes));
    }
};

constexpr std::array<float, 3> kWhite{{1, 1, 1}};
constexpr std::array<float, 3> kBlack{{0, 0, 0}};

cse::ui::GlassMaterial Liquid(const cse::ui::BackdropRect& panel) {
    return cse::ui::GlassMaterialFor(true, float(panel.width), float(panel.height), kSide);
}

// A black surface over a white scene: the arc of each corner blends, straight edges stay crisp.
void Outline(Harness& harness) {
    const cse::ui::BackdropRect panel{64, 64, 128, 128};
    const cse::ui::BackdropStyle black{1, 1, 1};
    constexpr float kRadius = 32;
    const auto flat = cse::ui::GlassMaterialFor(false, 128, 128, kSide);
    const Image image = harness.Composite(Scene({{0, 0, kSide, kSide, kWhite}}), panel, black, kRadius, 0, &flat);
    Require(image.Gray(128, 128) <= kTolerance, "the face is opaque");
    Require(image.Gray(64, 64) >= 255 - kTolerance, "the corner outside the arc keeps the scene");
    Require(image.Gray(128, 64) <= kTolerance && image.Gray(128, 63) >= 255 - kTolerance, "straight edges are crisp");
    int blended = 0;
    for (int y = 64; y < 96; ++y) {
        for (int x = 64; x < 96; ++x) {
            const int gray = image.Gray(x, y);
            blended += gray > 16 && gray < 239;
        }
    }
    std::cout << "outline blended corner pixels " << blended << '\n';
    constexpr int kMinimumBlended = 20;
    Require(blended >= kMinimumBlended, "the corner arc must be anti-aliased");
    const Image unspecified = harness.Composite(Scene({{0, 0, kSide, kSide, kWhite}}), panel, black, kRadius, 0,
        nullptr);
    Require(unspecified == image, "no material draws the flat material");
}

// Over a bright, textured scene the flat ceiling clips every channel, while the measured exposure keeps the texture.
void Exposure(Harness& harness) {
    constexpr std::array<float, 3> kGray{{0.5f, 0.5f, 0.5f}};
    const auto scene = Scene({{0, 0, kSide / 2, kSide, kWhite}, {kSide / 2, 0, kSide / 2, kSide, kGray}});
    const cse::ui::BackdropRect panel{0, 0, kSide, kSide};
    const cse::ui::BackdropStyle clear{1, 1, 0};
    constexpr int kCeilingByte = 64;
    constexpr float kCeiling = kCeilingByte / kByteMaximum;
    const auto flat = cse::ui::GlassMaterialFor(false, kSide, kSide, kSide);
    const Image clipped = harness.Composite(scene, panel, clear, 0, kCeiling, &flat);
    constexpr int kWhiteFace = 40;
    constexpr int kGrayFace = 216;
    constexpr int kRow = 128;
    std::cout << "flat faces " << clipped.Gray(kWhiteFace, kRow) << ' ' << clipped.Gray(kGrayFace, kRow) << '\n';
    Require(std::abs(clipped.Gray(kWhiteFace, kRow) - kCeilingByte) <= kTolerance &&
        std::abs(clipped.Gray(kGrayFace, kRow) - kCeilingByte) <= kTolerance, "the flat ceiling clips both halves");
    const auto liquid = Liquid(panel);
    const Image exposed = harness.Composite(scene, panel, clear, 0, kCeiling, &liquid);
    const int white = exposed.Gray(kWhiteFace, kRow);
    const int gray = exposed.Gray(kGrayFace, kRow);
    std::cout << "liquid faces " << white << ' ' << gray << '\n';
    constexpr int kMinimumContrast = 8;
    Require(white <= kCeilingByte + kTolerance && gray <= kCeilingByte + kTolerance,
        "the face stays under the ceiling");
    Require(white - gray >= kMinimumContrast, "the measured exposure keeps the backdrop's texture");
}

// A bright, warm scene keeps its hue through liquid glass, where the flat ceiling clips it to gray.
void Hue(Harness& harness) {
    constexpr std::array<float, 3> kSand{{0.85f, 0.7f, 0.45f}};
    const auto scene = Scene({{0, 0, kSide, kSide, kSand}});
    const cse::ui::BackdropRect panel{0, 0, kSide, kSide};
    const cse::ui::BackdropStyle clear{1, 1, 0};
    constexpr int kCeilingByte = 64;
    constexpr float kCeiling = kCeilingByte / kByteMaximum;
    constexpr int kCenter = kSide / 2;
    const auto flat = cse::ui::GlassMaterialFor(false, kSide, kSide, kSide);
    const Image clipped = harness.Composite(scene, panel, clear, 0, kCeiling, &flat);
    Require(std::abs(clipped.At(kCenter, kCenter, 0) - clipped.At(kCenter, kCenter, 2)) <= kTolerance,
        "the flat ceiling clips a bright scene to gray");
    const auto liquid = Liquid(panel);
    const Image image = harness.Composite(scene, panel, clear, 0, kCeiling, &liquid);
    const int red = image.At(kCenter, kCenter, 0);
    const int green = image.At(kCenter, kCenter, 1);
    const int blue = image.At(kCenter, kCenter, 2);
    std::cout << "hue " << red << ' ' << green << ' ' << blue << '\n';
    Require(red <= kCeilingByte + kTolerance, "no channel passes the ceiling");
    Require(red > green && green > blue && blue * kSand[0] < red * kSand[2] * 1.1f,
        "the face keeps the scene's hue at least as saturated");
}

// The rim light comes from the upper left: the top rim is brighter than the face and than the bottom rim.
void Rim(Harness& harness) {
    const auto scene = Scene({{0, 0, kSide, kSide, {{0.25f, 0.25f, 0.25f}}}});
    const cse::ui::BackdropRect panel{32, 32, 192, 192};
    const auto liquid = Liquid(panel);
    constexpr float kRadius = 24;
    const Image image = harness.Composite(scene, panel, cse::ui::SmokedBackdrop, kRadius,
        cse::ui::SmokedBackdropCeiling, &liquid);
    const int top = image.Gray(128, 32);
    const int bottom = image.Gray(128, 223);
    const int face = image.Gray(128, 128);
    std::cout << "rim top " << top << " bottom " << bottom << " face " << face << '\n';
    constexpr int kMinimumLift = 15;
    Require(top >= face + kMinimumLift, "the lit rim is brighter than the face");
    Require(top > bottom, "the rim facing the light is brighter than the one facing away");
    const int ceiling = int(cse::ui::SmokedBackdropCeiling * kByteMaximum + 0.5f);
    Require(face <= ceiling + kTolerance, "the face keeps the Smoked contrast ceiling");
}

// Across a dark-to-bright step just inside the left rim, red is pulled further inwards than blue.
void Dispersion(Harness& harness) {
    const auto scene = Scene({{0, 0, kSide, kSide, kBlack}, {58, 0, kSide - 58, kSide, kWhite}});
    const cse::ui::BackdropRect panel{48, 48, 160, 160};
    const auto liquid = Liquid(panel);
    const cse::ui::BackdropStyle clear{1, 1, 0};
    const Image image = harness.Composite(scene, panel, clear, 0, 0, &liquid);
    constexpr int kRimX = 49;
    constexpr int kRow = 128;
    const int red = image.At(kRimX, kRow, 0);
    const int blue = image.At(kRimX, kRow, 2);
    std::cout << "dispersion red " << red << " blue " << blue << '\n';
    constexpr int kMinimumSplit = 3;
    Require(red - blue >= kMinimumSplit, "red bends further than blue");
    const auto flat = cse::ui::GlassMaterialFor(false, 160, 160, kSide);
    const Image straight = harness.Composite(scene, panel, clear, 0, 0, &flat);
    Require(std::abs(straight.At(kRimX, kRow, 0) - straight.At(kRimX, kRow, 2)) <= kTolerance,
        "the flat material does not disperse");
}
} // namespace

int main() {
    Require(SDL_Init(SDL_INIT_VIDEO), "SDL init");
    std::string error;
    Harness harness;
    Require(fixture::OpenSession(harness.session, nullptr, error), error);
    Require(harness.session.Resize(kSide, kSide, 1, error), error);
    harness.effects = std::make_unique<RadarRendererGpu>(harness.session, kEpoch);
    harness.raster.viewport = {{0, 0, kSide, kSide}};
    Outline(harness);
    Exposure(harness);
    Hue(harness);
    Rim(harness);
    Dispersion(harness);
    harness.effects.reset();
    std::cout << "glass composite checks passed\n";
}
