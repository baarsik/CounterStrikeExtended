#pragma once

#include "../public/vgui_backdrop.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace cse {
namespace ui {

inline bool Overlap(const BackdropRect& a, const BackdropRect& b) {
    using Coordinate = std::int64_t;
    return a.width > 0 && a.height > 0 && b.width > 0 && b.height > 0 &&
        a.x < Coordinate{b.x} + b.width && b.x < Coordinate{a.x} + a.width &&
        a.y < Coordinate{b.y} + b.height && b.y < Coordinate{a.y} + a.height;
}

// The smallest rectangle around both, within the range of int.
inline BackdropRect Enclosing(const BackdropRect& a, const BackdropRect& b) {
    using Coordinate = std::int64_t;
    constexpr Coordinate MaximumLength = (std::numeric_limits<int>::max)();
    const int left = (std::min)(a.x, b.x);
    const int top = (std::min)(a.y, b.y);
    const Coordinate right = (std::max)(Coordinate{a.x} + a.width, Coordinate{b.x} + b.width);
    const Coordinate bottom = (std::max)(Coordinate{a.y} + a.height, Coordinate{b.y} + b.height);
    return {left, top, static_cast<int>((std::min)(right - left, MaximumLength)),
        static_cast<int>((std::min)(bottom - top, MaximumLength))};
}

// The floating surfaces painted in this frame that the captured backdrop does not show yet.
class UncapturedSurfaces {
public:
    static constexpr std::size_t Capacity = 16;

    struct List {
        std::array<BackdropRect, Capacity> rects{};
        std::size_t count = 0;
    };

    void Clear() {
        list_.count = 0;
    }

    // When full, the surface joins the recorded one that grows least. A capture then also copies what lies between
    // the two, but never misses a surface.
    void Add(const BackdropRect& surface) {
        if (surface.width <= 0 || surface.height <= 0) {
            return;
        }
        if (list_.count < Capacity) {
            list_.rects[list_.count++] = surface;
            return;
        }
        BackdropRect* best = nullptr;
        double leastGrowth = 0.0;
        for (BackdropRect& rect : list_.rects) {
            const double growth = Area(Enclosing(rect, surface)) - Area(rect);
            if (!best || growth < leastGrowth) {
                best = &rect;
                leastGrowth = growth;
            }
        }
        *best = Enclosing(*best, surface);
    }

    // Removes and returns the surfaces that lie beneath these bounds, in the order in which they were added.
    List TakeBeneath(const BackdropRect& bounds) {
        List beneath;
        std::size_t kept = 0;
        for (std::size_t index = 0; index < list_.count; ++index) {
            const BackdropRect rect = list_.rects[index];
            if (Overlap(rect, bounds)) {
                beneath.rects[beneath.count++] = rect;
            } else {
                list_.rects[kept++] = rect;
            }
        }
        list_.count = kept;
        return beneath;
    }

private:
    static double Area(const BackdropRect& rect) {
        return static_cast<double>(rect.width) * rect.height;
    }

    List list_;
};

// Pixels along one axis: from the first to before the second.
struct PixelSpan {
    int begin;
    int end;
};

// Clips a span of screen pixels and scales it to the captured image. Only pixels that it covers completely remain, so
// that a copy never takes any of its surroundings.
inline PixelSpan CapturedSpan(int position, int length, int screenLength, int captureLength) {
    using Coordinate = std::int64_t;
    if (length <= 0 || screenLength <= 0 || captureLength <= 0) {
        return {0, 0};
    }
    const Coordinate begin = (std::clamp)(Coordinate{position}, Coordinate{0}, Coordinate{screenLength});
    const Coordinate end = (std::clamp)(Coordinate{position} + length, Coordinate{0}, Coordinate{screenLength});
    const Coordinate first = (begin * captureLength + screenLength - 1) / screenLength;
    const Coordinate last = end * captureLength / screenLength;
    return {static_cast<int>(first), static_cast<int>((std::max)(first, last))};
}

// A copy of one part of the captured image into a reduced one. Both count from the top left corner.
struct ReducedCopy {
    BackdropRect source;
    BackdropRect destination;
};

// The texels of a reduced image that a surface covers completely, and the captured pixels which a reduction of the
// whole image puts there. When a texel is a whole number of pixels, the copy samples exactly as that reduction does;
// otherwise it is off by at most half a pixel. Empty if the surface covers no texel.
inline ReducedCopy ReducedCopyFor(const BackdropRect& surface, int screenWidth, int screenHeight, int captureWidth,
    int captureHeight, int reducedWidth, int reducedHeight) {
    const PixelSpan columns = CapturedSpan(surface.x, surface.width, screenWidth, captureWidth);
    const PixelSpan rows = CapturedSpan(surface.y, surface.height, screenHeight, captureHeight);
    const PixelSpan texelColumns = CapturedSpan(columns.begin, columns.end - columns.begin, captureWidth, reducedWidth);
    const PixelSpan texelRows = CapturedSpan(rows.begin, rows.end - rows.begin, captureHeight, reducedHeight);
    if (texelColumns.begin >= texelColumns.end || texelRows.begin >= texelRows.end) {
        return {};
    }
    const auto pixel = [](int texel, int captured, int reduced) {
        return static_cast<int>((std::int64_t{texel} * captured * 2 + reduced) / (std::int64_t{reduced} * 2));
    };
    const int left = pixel(texelColumns.begin, captureWidth, reducedWidth);
    const int top = pixel(texelRows.begin, captureHeight, reducedHeight);
    return {{left, top, pixel(texelColumns.end, captureWidth, reducedWidth) - left,
        pixel(texelRows.end, captureHeight, reducedHeight) - top},
        {texelColumns.begin, texelRows.begin, texelColumns.end - texelColumns.begin,
        texelRows.end - texelRows.begin}};
}

// The four sides, in texels of a reduced image, of an edge just inside a surface: above, below, left and right. They
// are not clipped, so a surface that reaches off the screen shows no edge there. Empty if the surface is too small.
inline std::array<BackdropRect, 4> EdgesInside(const BackdropRect& surface, int screenWidth, int screenHeight,
    int reducedWidth, int reducedHeight, int thickness) {
    if (surface.width <= 0 || surface.height <= 0 || screenWidth <= 0 || screenHeight <= 0) {
        return {};
    }
    const auto first = [](int position, int screen, int reduced) {
        return static_cast<int>(std::ceil(static_cast<double>(position) * reduced / screen));
    };
    const auto last = [](int position, int length, int screen, int reduced) {
        return static_cast<int>(std::floor((static_cast<double>(position) + length) * reduced / screen));
    };
    const int left = first(surface.x, screenWidth, reducedWidth);
    const int top = first(surface.y, screenHeight, reducedHeight);
    const int width = last(surface.x, surface.width, screenWidth, reducedWidth) - left;
    const int height = last(surface.y, surface.height, screenHeight, reducedHeight) - top;
    const int inner = height - 2 * thickness;
    if (width <= 2 * thickness || inner <= 0) {
        return {};
    }
    return {{{left, top, width, thickness}, {left, top + height - thickness, width, thickness},
        {left, top + thickness, thickness, inner}, {left + width - thickness, top + thickness, thickness, inner}}};
}

} // namespace ui
} // namespace cse
