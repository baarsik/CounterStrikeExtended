// The record of floating surfaces that the captured backdrop lacks, and the arithmetic of copying them, without a GPU.
#include "vgui_backdrop_regions.h"
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <limits>

namespace {
using cse::ui::BackdropRect;
using cse::ui::UncapturedSurfaces;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}

bool Same(const BackdropRect& a, const BackdropRect& b) {
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

bool Contains(const BackdropRect& outer, const BackdropRect& inner) {
    return Same(cse::ui::Enclosing(outer, inner), outer);
}

bool Holds(const UncapturedSurfaces::List& list, std::initializer_list<BackdropRect> expected) {
    if (list.count != expected.size()) {
        return false;
    }
    std::size_t index = 0;
    for (const BackdropRect& rect : expected) {
        if (!Same(list.rects[index++], rect)) {
            return false;
        }
    }
    return true;
}

void Record() {
    constexpr BackdropRect First{0, 0, 100, 100};
    constexpr BackdropRect Second{200, 0, 100, 100};
    constexpr BackdropRect Third{0, 200, 100, 100};
    constexpr BackdropRect Everything{0, 0, 1000, 1000};
    UncapturedSurfaces surfaces;
    Require(surfaces.TakeBeneath(Everything).count == 0, "Nothing lies beneath the first surface");
    surfaces.Add(First);
    surfaces.Add(Second);
    surfaces.Add(Third);
    Require(surfaces.TakeBeneath({100, 0, 100, 100}).count == 0, "Surfaces that only touch do not overlap");
    Require(surfaces.TakeBeneath({400, 400, 10, 10}).count == 0, "A distant surface has nothing beneath it");
    Require(surfaces.TakeBeneath({50, 50, 0, 10}).count == 0, "An empty surface has nothing beneath it");
    Require(Holds(surfaces.TakeBeneath({99, 0, 102, 1}), {First, Second}), "Overlapping surfaces are taken in order");
    Require(surfaces.TakeBeneath({99, 0, 102, 1}).count == 0, "Surfaces are taken once");
    Require(Holds(surfaces.TakeBeneath(Everything), {Third}), "Surfaces elsewhere stay recorded");
    surfaces.Add({10, 10, 0, 50});
    surfaces.Add({10, 10, 50, -1});
    Require(surfaces.TakeBeneath(Everything).count == 0, "Empty surfaces are not recorded");
    surfaces.Add(First);
    surfaces.Clear();
    Require(surfaces.TakeBeneath(Everything).count == 0, "Clearing forgets every surface");
    constexpr int Maximum = (std::numeric_limits<int>::max)();
    constexpr BackdropRect Far{Maximum - 1, Maximum - 1, Maximum, Maximum};
    surfaces.Add(Far);
    Require(Holds(surfaces.TakeBeneath({Maximum - 1, Maximum - 1, Maximum, Maximum}), {Far}),
        "The end of a surface may exceed the coordinates");
}

void Overflow() {
    constexpr int Side = 10;
    constexpr int Step = 100;
    UncapturedSurfaces surfaces;
    for (int index = 0; index < static_cast<int>(UncapturedSurfaces::Capacity); ++index) {
        surfaces.Add({index * Step, 0, Side, Side});
    }
    // Next to the fourth surface, which grows least.
    constexpr int Neighbor = 3;
    constexpr BackdropRect Extra{Neighbor * Step + 2 * Side, 0, Side, Side};
    surfaces.Add(Extra);
    Require(Holds(surfaces.TakeBeneath(Extra), {{Neighbor * Step, 0, 3 * Side, Side}}),
        "When full, a surface joins the nearest one");
    for (int index = 0; index < 3 * static_cast<int>(UncapturedSurfaces::Capacity); ++index) {
        const BackdropRect surface{index * Step, index * Step, Side, Side};
        surfaces.Add(surface);
        UncapturedSurfaces copy = surfaces;
        const auto beneath = copy.TakeBeneath(surface);
        bool covered = false;
        for (std::size_t taken = 0; taken < beneath.count; ++taken) {
            covered = covered || Contains(beneath.rects[taken], surface);
        }
        Require(covered, "No surface is lost when full");
    }
}

void Copies() {
    using cse::ui::CapturedSpan;
    using cse::ui::ReducedCopyFor;
    const auto span = [](cse::ui::PixelSpan actual, int begin, int end) {
        return actual.begin == begin && actual.end == end;
    };
    Require(span(CapturedSpan(-20, 50, 100, 100), 0, 30) && span(CapturedSpan(90, 50, 100, 100), 90, 100),
        "Surfaces are clipped to the screen");
    Require(CapturedSpan(-20, 10, 100, 100).end == 0 && CapturedSpan(100, 10, 100, 100).begin == 100 &&
        CapturedSpan(100, 10, 100, 100).end == 100, "Surfaces outside the screen are empty");
    Require(span(CapturedSpan(1, 3, 10, 20), 2, 8) && span(CapturedSpan(1, 5, 20, 10), 1, 3),
        "Scaled spans keep only whole pixels");

    // 100 by 80 pixels in texels of 4 by 4.
    const auto aligned = ReducedCopyFor({8, 4, 40, 20}, 100, 80, 100, 80, 25, 20);
    Require(Same(aligned.source, {8, 4, 40, 20}) && Same(aligned.destination, {2, 1, 10, 5}), "Aligned copy");
    const auto inner = ReducedCopyFor({7, 3, 42, 22}, 100, 80, 100, 80, 25, 20);
    Require(Same(inner.source, aligned.source) && Same(inner.destination, aligned.destination),
        "A copy leaves out texels that show the surroundings");
    Require(ReducedCopyFor({9, 9, 6, 6}, 100, 80, 100, 80, 25, 20).destination.width == 0,
        "A surface inside one texel copies nothing");
    Require(ReducedCopyFor({200, 0, 40, 40}, 100, 80, 100, 80, 25, 20).destination.width == 0,
        "A surface outside the screen copies nothing");

    // Sizes that are no multiple of a texel, over every position of a surface.
    constexpr int Factor = 4;
    constexpr int Length = 29;
    for (const int size : {250, 251, 253, 255, 256}) {
        const int reduced = (size + Factor - 1) / Factor;
        const auto whole = ReducedCopyFor({0, 0, size, size}, size, size, size, size, reduced, reduced);
        Require(Same(whole.source, {0, 0, size, size}) && Same(whole.destination, {0, 0, reduced, reduced}),
            "The whole screen copies as a capture does");
        for (int position = -Length; position < size; ++position) {
            const auto copy = ReducedCopyFor({position, 0, Length, size}, size, size, size, size, reduced, reduced);
            if (copy.destination.width == 0) {
                continue;
            }
            const int sourceEnd = copy.source.x + copy.source.width;
            const int texelEnd = copy.destination.x + copy.destination.width;
            Require(copy.source.x >= (std::max)(position, 0) && sourceEnd <= (std::min)(position + Length, size),
                "A copy reads only the surface");
            Require(copy.destination.x >= 0 && texelEnd <= reduced, "A copy stays inside the reduced image");
            const double scale = static_cast<double>(size) / reduced;
            constexpr double HalfPixel = 0.5;
            Require(std::abs(copy.source.x - copy.destination.x * scale) <= HalfPixel &&
                std::abs(sourceEnd - texelEnd * scale) <= HalfPixel, "A copy lines up with the whole reduction");
        }
    }
}

void Edges() {
    using cse::ui::EdgesInside;
    constexpr int Thickness = 2;
    const auto edges = EdgesInside({7, 4, 42, 40}, 100, 80, 25, 20, Thickness);
    Require(Same(edges[0], {2, 1, 10, 2}) && Same(edges[1], {2, 9, 10, 2}) && Same(edges[2], {2, 3, 2, 6}) &&
        Same(edges[3], {10, 3, 2, 6}), "An edge covers whole texels just inside the surface");
    const auto partly = EdgesInside({-20, 8, 60, 40}, 100, 80, 25, 20, Thickness);
    Require(partly[2].x + partly[2].width <= 0 && partly[3].x == 8, "A side beyond the screen has no edge on it");
    for (const auto& edge : EdgesInside({0, 0, 16, 40}, 100, 80, 25, 20, Thickness)) {
        Require(edge.width == 0 && edge.height == 0, "A surface that is all edge gets none");
    }
}
} // namespace

int main() {
    Record();
    Overflow();
    Copies();
    Edges();
    std::puts("Uncaptured surfaces, overflow, copy alignment and edges passed");
    return 0;
}
