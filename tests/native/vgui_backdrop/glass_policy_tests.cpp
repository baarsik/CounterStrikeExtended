// The liquid glass shape, bend and exposure helpers and the Smoked spring, without a GPU.
#include "vgui_glass_optics.h"
#include "vgui_spring.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace {
void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}

bool Close(float actual, float expected, float tolerance) {
    return std::fabs(actual - expected) <= tolerance;
}

// With circular corners the composite's outline is the outline VGUI paints the glaze and edge with.
void Shape() {
    using namespace cse::ui;
    constexpr float Width = 120.0f;
    constexpr float Height = 80.0f;
    constexpr float Radius = 14.0f;
    constexpr float Half = 0.5f;
    constexpr float Tolerance = 1.0e-3f;
    for (float y = Half; y < Radius; y += 1.0f) {
        const float inset = RoundedInset(Width, Height, Radius, y);
        const GlassField field = GlassSquircle(inset - Width * Half, y - Height * Half, Width * Half, Height * Half,
            Radius, GlassCornerExponent);
        Require(Close(field.distance, 0.0f, Tolerance), "the outline follows RoundedInset");
        Require(Close(std::hypot(field.normalX, field.normalY), 1.0f, Tolerance), "normals are unit length");
        Require(field.normalX < 0.0f && field.normalY < 0.0f, "top-left corner normals point up and left");
    }
    const GlassField edge = GlassSquircle(0.0f, -Height * Half + 3.0f, Width * Half, Height * Half, Radius,
        GlassCornerExponent);
    Require(Close(edge.distance, -3.0f, Tolerance) && edge.normalY == -1.0f, "straight edges are exact");
    // Larger exponents give continuous-curvature corners that sit outside the circle.
    const float diagonal = Radius * (1.0f - 1.0f / std::sqrt(2.0f));
    const float x = -Width * Half + diagonal;
    const float y = -Height * Half + diagonal;
    constexpr float SquircleExponent = 4.0f;
    Require(GlassSquircle(x, y, Width * Half, Height * Half, Radius, SquircleExponent).distance < -Tolerance,
        "a squircle corner covers the circle's diagonal point");
}

void Optics() {
    using namespace cse::ui;
    Require(GlassBend(0.0f) == 1.0f && GlassBend(1.0f) == 0.0f, "the bend runs from the outline to the face");
    float previous = GlassBend(0.0f);
    for (float face = 0.1f; face <= 1.0f; face += 0.1f) {
        const float bend = GlassBend(face);
        Require(bend <= previous, "the bend falls monotonically towards the face");
        previous = bend;
    }
    // The rim stays inside the window inset at every scale, so window text sits on the bounded face.
    Require(GlassBevel * MaximumPixelScale <= WindowInset, "the rim band must stay inside WindowInset");
    const GlassMaterial pill = GlassMaterialFor(true, 160.0f, 24.0f, 1080);
    constexpr float PillHalfHeight = 12.0f;
    Require(pill.bevel <= PillHalfHeight * GlassBevelShare + 1.0e-3f, "small surfaces keep a narrow rim");
    Require(Close(pill.refraction / pill.bevel, GlassRefraction / GlassBevel, 1.0e-4f), "the bend scales with the rim");
    for (const bool liquid : {false, true}) {
        const float tint = 1.0f - GlassBackdropFor(SmokedBackdrop, liquid).darkness;
        const float ceiling = GlassCeilingFor(liquid);
        for (float mean : {0.0f, 0.05f, 0.3f, 0.7f, 1.0f}) {
            for (float deviation : {0.0f, 0.1f, 0.3f}) {
                const GlassExposure exposure = GlassExposureFor(tint, ceiling, mean, deviation);
                const float gain = (std::min)(tint, ceiling / exposure.bright);
                Require(exposure.slope >= gain && exposure.slope <= tint,
                    "the face keeps at least the flat contrast and never more than the tinted scene's");
                float previous = 0.0f;
                for (float value = 0.0f; value <= 1.0f; value += 0.05f) {
                    const float face = GlassFace(value, tint, ceiling, exposure);
                    Require(face >= previous - 1.0e-6f, "the face keeps the order of the scene's brightness");
                    Require(face <= value * tint + 1.0e-6f && face <= ceiling,
                        "the face never brightens past the tint or the ceiling");
                    previous = face;
                }
                if (exposure.bright * tint > ceiling) {
                    Require(Close(GlassFace(exposure.bright, tint, ceiling, exposure), ceiling, 1.0e-4f),
                        "bright backdrops map their spread to the ceiling");
                } else {
                    Require(Close(GlassFace(exposure.bright, tint, ceiling, exposure), exposure.bright * tint,
                        1.0e-5f), "dark backdrops keep the tint");
                }
            }
        }
        Require(GlassFace(1.0f, tint, 0.0f, GlassExposureFor(tint, 0.0f, 1.0f, 0.0f)) == tint,
            "without a ceiling the tint applies");
    }
    // A bright, textured scene keeps more of its contrast than a flat scale into the ceiling would.
    constexpr float BrightMean = 0.6f;
    constexpr float BrightDeviation = 0.08f;
    const GlassExposure bright = GlassExposureFor(1.0f - LiquidGlassDarkness, LiquidGlassCeiling, BrightMean,
        BrightDeviation);
    Require(bright.slope > LiquidGlassCeiling / bright.bright * 1.5f, "bright scenes keep their texture");
    Require(GlassVibrancy > 1.0f, "liquid glass saturates the scene behind it");
    Require(GlassRimScale(0.0f) == GlassRimDarkScale && GlassRimScale(1.0f) == GlassRimBrightScale,
        "the rim weakens over bright scenes");
}

void Springs() {
    using cse::ui::Spring;
    Spring first;
    Require(!first.Step(5.0f, cse::ui::PressSpring, 0.016f) && first.Value() == 5.0f, "the first step snaps");
    const auto run = [](float seconds, int steps) {
        Spring spring(0.0f);
        for (int step = 0; step < steps; ++step) {
            spring.Step(1.0f, cse::ui::PressSpring, seconds);
        }
        return spring.Value();
    };
    constexpr int SlowSteps = 12;
    constexpr int FastSteps = 48;
    Require(Close(run(1.0f / 60.0f, SlowSteps), run(1.0f / 240.0f, FastSteps), 1.0e-3f),
        "springs move the same at any frame rate");
    const auto peak = [](cse::ui::SpringTuning tuning) {
        Spring spring(0.0f);
        float highest = 0.0f;
        constexpr int Steps = 400;
        for (int step = 0; step < Steps; ++step) {
            spring.Step(1.0f, tuning, 1.0f / 120.0f);
            highest = std::fmax(highest, spring.Value());
        }
        Require(spring.Value() == 1.0f && spring.Velocity() == 0.0f, "springs come to rest on the target");
        return highest;
    };
    Require(peak(cse::ui::PressSpring) > 1.02f, "an underdamped spring overshoots");
    Require(peak(cse::ui::SnapSpring) <= 1.0001f, "a critically damped spring does not");
    Spring stable(0.0f);
    constexpr float LongFrame = 10.0f;
    stable.Step(100.0f, cse::ui::SmoothSpring, LongFrame);
    Require(std::isfinite(stable.Value()) && Close(stable.Value(), 100.0f, 1.0e-3f), "long frames stay stable");
    stable.Step(NAN, cse::ui::SmoothSpring, 0.016f);
    Require(stable.Value() == 100.0f, "a non-finite target keeps the value");
}
} // namespace

int main() {
    Shape();
    Optics();
    Springs();
    std::puts("Glass shape, optics and spring policy passed");
    return 0;
}
