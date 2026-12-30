#include "bloom_lamps.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace cse {
namespace bloom {
namespace {

// The glow is calculated from as many rows for every view, so it has the same size in each. A view that is wider than
// six times its height gets fewer.
constexpr int kRows = 680;
constexpr int kMostColumns = 4096;
constexpr double kRounding = 1.0e-9;

constexpr double kReadInside = 1.0;         // Pixels from the edge of a lamp to where the scene shows it alone.
constexpr double kReadInsideTexel = 0.5;    // And the share of a texel, because its reads lie beside each other.
constexpr double kNearlyStraight = 0.01;    // Pixels. A corner that leaves the line of its neighbors by less is none.
constexpr double kSmallestArea = 1.0e-4;    // Square pixels
constexpr double kNarrowest = 0.9;          // Pixels of half the width of a lamp, which gives no light,
constexpr double kNarrowRange = 0.5;        // and how much more gives all of it. The scene shows less as a flicker.
constexpr std::size_t kDiscCorners = 12;
constexpr double kNearestShareOfDisc = 0.5; // Of its distance: a disc comes no nearer to the eye by its radius.
constexpr double kPi = 3.14159265358979323846;

constexpr int kPartColumns = 16; // The parts with lamps are put together from as many fields of the view.
constexpr int kPartRows = 9;
constexpr double kReadBeyond = 2.0; // Pixels, because a read is moved to the middle of a pixel and mixes neighbors.

// How much a view may cost with all the light of every lamp: a load of 1, which no view of a stock map reaches.
constexpr double kFullPictures = 2.5; // Texels of all lamps, as a multiple of those of the small picture.
constexpr double kFullCuts = 12288.0; // The sum of the squares of the corners of each lamp, for the processor.
// With a larger load the farthest lamps fade, and those that are drawn have at most this one.
constexpr double kMostLoad = 4.0 / 3.0;
// A lamp that is farther away by this factor does not count for a nearer one. In between it counts for a part, so that
// two lamps can change places without a jump.
constexpr double kSameNearness = 1.1;

struct Point {
    double x = 0.0;
    double y = 0.0;
};

// x to the right, y up and z along the view direction.
struct Seen {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

// A value that changes evenly over the view. y counts from the top.
struct Even {
    double atOrigin = 0.0;
    double x = 0.0;
    double y = 0.0;

    double At(const Point& point) const {
        return atOrigin + x * point.x + y * point.y;
    }
};

Even operator-(const Even& a, const Even& b) {
    return {a.atOrigin - b.atOrigin, a.x - b.x, a.y - b.y};
}

double Dot(const float* a, const double* b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Seen SeenFrom(const Place& place, const render::EffectView& view) {
    const double offset[3] = {static_cast<double>(place[0]) - view.eye[0], static_cast<double>(place[1]) - view.eye[1],
        static_cast<double>(place[2]) - view.eye[2]};
    return {Dot(view.right, offset), Dot(view.up, offset), Dot(view.forward, offset)};
}

// The part of a polygon where value is not negative.
template<typename Corner, typename Value, typename Between>
void Clip(std::vector<Corner>& polygon, std::vector<Corner>& spare, const Value& value, const Between& between) {
    spare.clear();
    for (std::size_t index = 0; index < polygon.size(); ++index) {
        const Corner& corner = polygon[index];
        const Corner& next = polygon[(index + 1) % polygon.size()];
        const double here = value(corner);
        const double there = value(next);
        if (here >= 0.0) {
            spare.push_back(corner);
        }
        if ((here >= 0.0) != (there >= 0.0)) {
            spare.push_back(between(corner, next, here / (here - there)));
        }
    }
    polygon.swap(spare);
}

void ClipEven(std::vector<Point>& polygon, std::vector<Point>& spare, const Even& value) {
    Clip(polygon, spare, [&](const Point& point) {
        return value.At(point);
    }, [](const Point& a, const Point& b, double share) {
        return Point{a.x + (b.x - a.x) * share, a.y + (b.y - a.y) * share};
    });
}

// Positive for corners that run clockwise in the view.
double AreaOf(const std::vector<Point>& polygon) {
    double sum = 0.0;
    for (std::size_t index = 0; index < polygon.size(); ++index) {
        const Point& a = polygon[index];
        const Point& b = polygon[(index + 1) % polygon.size()];
        sum += a.x * b.y - b.x * a.y;
    }
    return sum / 2.0;
}

double Length(const Point& a, const Point& b) {
    return std::hypot(b.x - a.x, b.y - a.y);
}

// Maps keep corners in the middle of straight edges, where another face ends. Two edges on one line are one here.
void RemoveStraightCorners(std::vector<Point>& polygon) {
    std::size_t index = 0;
    std::size_t unchanged = 0;
    while (polygon.size() >= 3 && unchanged < polygon.size()) {
        index %= polygon.size();
        const Point& corner = polygon[index];
        const Point& before = polygon[(index + polygon.size() - 1) % polygon.size()];
        const Point& after = polygon[(index + 1) % polygon.size()];
        const double length = Length(before, after);
        const double twiceArea = std::fabs((corner.x - before.x) * (after.y - before.y) -
            (corner.y - before.y) * (after.x - before.x));
        const double away = length > 0.0 ? twiceArea / length : 0.0;
        if (away < kNearlyStraight || Length(before, corner) < kNearlyStraight) {
            polygon.erase(polygon.begin() + static_cast<std::ptrdiff_t>(index));
            unchanged = 0;
        } else {
            ++index;
            ++unchanged;
        }
    }
}

// A lamp as the view shows it.
struct Outline {
    const BloomLamp* lamp = nullptr;
    // Of its corners in the list of all outlines.
    std::size_t firstPoint = 0;
    std::size_t points = 0;
    Even inverseDepth;
    double nearness = 0.0; // 1 / the depth of its nearest place in the view.
    double load = 0.0;     // Of the view, where 1 is the most with all the light of every lamp.
};

// The share of its light that each lamp keeps. Every lamp adds up the load of those that are as near as itself or
// nearer, because near lamps hide those behind them. The shares change evenly with the view, so no lamp comes or goes at
// once.
std::vector<double> LightsOf(const std::vector<Outline>& outlines) {
    struct Entry {
        std::size_t outline = 0;
        double nearness = 0.0; // Its logarithm.
    };
    std::vector<double> lights(outlines.size(), 1.0);
    double load = 0.0;
    std::vector<Entry> entries;
    entries.reserve(outlines.size());
    for (const Outline& outline : outlines) {
        load += outline.load;
        entries.push_back({entries.size(), std::log(outline.nearness)});
    }
    if (load <= 1.0) {
        return lights;
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.nearness > b.nearness;
    });

    const double range = std::log(kSameNearness);
    // Of the entries before end, and of those between them and partlyEnd, which count for a part.
    double nearLoad = 0.0;
    double partLoad = 0.0;
    double partMoment = 0.0; // Each load times its nearness.
    std::size_t end = 0;
    std::size_t partlyEnd = 0;
    for (const Entry& entry : entries) {
        const auto loadOf = [&](std::size_t index) {
            return outlines[entries[index].outline].load;
        };
        for (; partlyEnd < entries.size() && entries[partlyEnd].nearness > entry.nearness - range; ++partlyEnd) {
            partLoad += loadOf(partlyEnd);
            partMoment += loadOf(partlyEnd) * entries[partlyEnd].nearness;
        }
        for (; end < entries.size() && entries[end].nearness >= entry.nearness; ++end) {
            nearLoad += loadOf(end);
            partLoad -= loadOf(end);
            partMoment -= loadOf(end) * entries[end].nearness;
        }
        const double counted = nearLoad + partLoad * (1.0 - entry.nearness / range) + partMoment / range;
        lights[entry.outline] = std::clamp((kMostLoad - counted) / (kMostLoad - 1.0), 0.0, 1.0);
    }
    return lights;
}

class LampCutter {
public:
    LampCutter(const render::EffectView& view, const LampGrid& grid) : view_(view), grid_(grid),
        width_(view.viewport.width), height_(view.viewport.height) {
    }

    void See(const BloomLamps& lamps, const BloomLamp& lamp) {
        if (!FindPoints(lamps, lamp)) {
            return;
        }
        RemoveStraightCorners(points_);
        if (points_.size() >= 3 && AreaOf(points_) > kSmallestArea) {
            AddOutline(lamp);
        }
    }

    // Marks the fields that hold a pixel between the first and the last column and row of the lamp, or one near them.
    void MarkFields(const BloomLamps& lamps, const BloomLamp& lamp,
        std::array<bool, kPartColumns * kPartRows>& fields) {
        if (!FindPoints(lamps, lamp) || points_.empty() || AreaOf(points_) <= 0.0) {
            return;
        }
        const auto byX = std::minmax_element(points_.begin(), points_.end(), [](const Point& a, const Point& b) {
            return a.x < b.x;
        });
        const auto byY = std::minmax_element(points_.begin(), points_.end(), [](const Point& a, const Point& b) {
            return a.y < b.y;
        });
        const double around = grid_.pixels + kReadBeyond;
        const double left = byX.first->x - around;
        const double right = byX.second->x + around;
        const double top = byY.first->y - around;
        const double bottom = byY.second->y + around;
        if (!(right > 0.0 && left < width_ && bottom > 0.0 && top < height_)) {
            return;
        }
        const auto fieldOf = [](double pixel, double size, int count) {
            return static_cast<int>(std::clamp(std::floor(pixel * count / size), 0.0, count - 1.0));
        };
        for (int row = fieldOf(top, height_, kPartRows); row <= fieldOf(bottom, height_, kPartRows); ++row) {
            for (int column = fieldOf(left, width_, kPartColumns); column <= fieldOf(right, width_, kPartColumns);
                ++column) {
                fields[static_cast<std::size_t>(row * kPartColumns + column)] = true;
            }
        }
    }

    LampTriangles Cut() {
        LampTriangles triangles;
        triangles.left = std::numeric_limits<double>::infinity();
        triangles.top = triangles.left;
        triangles.right = -triangles.left;
        triangles.bottom = -triangles.left;
        const std::vector<double> lights = LightsOf(outlines_);
        for (std::size_t index = 0; index < outlines_.size(); ++index) {
            const Outline& outline = outlines_[index];
            const double light = lights[index];
            triangles.load += light > 0.0 ? outline.load : 0.0;
            triangles.areAllLit = triangles.areAllLit && light >= 1.0;
            if (light > 0.0) {
                const auto first = outlinePoints_.begin() + static_cast<std::ptrdiff_t>(outline.firstPoint);
                points_.assign(first, first + static_cast<std::ptrdiff_t>(outline.points));
                inverseDepth_ = outline.inverseDepth;
                FindEdges();
                CutPieces(*outline.lamp, light, triangles);
            }
            if (!outline.lamp->isLate) {
                triangles.earlyVertices = triangles.vertices.size();
            }
        }
        return triangles;
    }

private:
    // The corners of the lamp in the view, or false for a lamp that cannot be drawn.
    bool FindPoints(const BloomLamps& lamps, const BloomLamp& lamp) {
        if (lamp.firstCorner > lamps.corners.size() || lamp.corners > lamps.corners.size() - lamp.firstCorner) {
            return false;
        }
        const Place* corners = lamps.corners.data() + lamp.firstCorner;
        return lamp.radius > 0.0f ? lamp.corners == 1 && SeeDisc(corners[0], lamp.radius) :
            SeePolygon(corners, lamp.corners);
    }

    void AddOutline(const BloomLamp& lamp) {
        piece_ = points_;
        for (const Even& edge : {Even{0.0, 1.0, 0.0}, Even{0.0, 0.0, 1.0}, Even{width_, -1.0, 0.0},
            Even{height_, 0.0, -1.0}}) {
            ClipEven(piece_, spare_, edge);
        }
        // With half a texel around it, where a texel can belong to the lamp.
        const double beyond = grid_.pixels / 2.0;
        double around = 0.0;
        double nearness = 0.0;
        for (std::size_t index = 0; index < piece_.size(); ++index) {
            around += Length(piece_[index], piece_[(index + 1) % piece_.size()]);
            nearness = std::max(nearness, inverseDepth_.At(piece_[index]));
        }
        double area = AreaOf(piece_) + around * beyond;
        // A corner with a smaller angle belongs to a lamp that is too narrow to be drawn.
        const double sharpest = around / (2.0 * kNarrowest);
        for (std::size_t index = 0; index < piece_.size(); ++index) {
            const Point& before = piece_[(index + piece_.size() - 1) % piece_.size()];
            const Point& after = piece_[(index + 1) % piece_.size()];
            area += std::min(CornerBeyond(before, piece_[index], after), sharpest) * beyond * beyond;
        }
        if (!(nearness > 0.0) || !std::isfinite(area)) {
            return;
        }
        const double pictures = area / (grid_.columns * grid_.pixels * grid_.rows * grid_.pixels);
        const double cuts = static_cast<double>(points_.size() * points_.size());
        outlines_.push_back({&lamp, outlinePoints_.size(), points_.size(), inverseDepth_, nearness,
            std::max(pictures / kFullPictures, cuts / kFullCuts)});
        outlinePoints_.insert(outlinePoints_.end(), points_.begin(), points_.end());
    }

    // The area between the ends of two edges that both move away by 1.
    static double CornerBeyond(const Point& before, const Point& corner, const Point& after) {
        const Point in{corner.x - before.x, corner.y - before.y};
        const Point out{after.x - corner.x, after.y - corner.y};
        const double turn = in.x * out.y - in.y * out.x;
        const double ahead = std::hypot(in.x, in.y) * std::hypot(out.x, out.y) + in.x * out.x + in.y * out.y;
        return std::max(turn / std::max(ahead, std::numeric_limits<double>::min()), 0.0);
    }

    bool SeeDisc(const Place& middle, double radius) {
        const Seen seen = SeenFrom(middle, view_);
        // Written so that a value that is not a number fails, here and below.
        if (!(seen.z > view_.nearPlane) || !std::isfinite(seen.x) || !std::isfinite(seen.y)) {
            return false;
        }
        const double nearest = std::max(seen.z - radius, seen.z * kNearestShareOfDisc);
        if (!std::isfinite(nearest)) {
            return false;
        }
        points_.clear();
        for (std::size_t index = 0; index < kDiscCorners; ++index) {
            const double angle = 2.0 * kPi * static_cast<double>(index) / kDiscCorners;
            points_.push_back(PointOf({seen.x + radius * std::sin(angle), seen.y + radius * std::cos(angle), seen.z}));
        }
        inverseDepth_ = {1.0 / nearest, 0.0, 0.0};
        return true;
    }

    bool SeePolygon(const Place* corners, std::size_t count) {
        if (count < 3) {
            return false;
        }
        seen_.clear();
        for (std::size_t index = 0; index < count; ++index) {
            const Seen seen = SeenFrom(corners[index], view_);
            if (!std::isfinite(seen.x) || !std::isfinite(seen.y) || !std::isfinite(seen.z)) {
                return false;
            }
            seen_.push_back(seen);
        }
        Seen normal;
        for (std::size_t index = 0; index < count; ++index) {
            const Seen& a = seen_[index];
            const Seen& b = seen_[(index + 1) % count];
            normal.x += (a.y - b.y) * (a.z + b.z);
            normal.y += (a.z - b.z) * (a.x + b.x);
            normal.z += (a.x - b.x) * (a.y + b.y);
        }
        const double away = normal.x * seen_[0].x + normal.y * seen_[0].y + normal.z * seen_[0].z;
        if (away == 0.0) {
            return false;
        }
        // Along the ray through a pixel, 1 / the depth of the plane changes evenly over the view.
        const double across = normal.x * view_.tanHalfWidth / away;
        const double along = normal.y * view_.tanHalfHeight / away;
        inverseDepth_ = {normal.z / away - across + along, across * 2.0 / width_, -along * 2.0 / height_};

        Clip(seen_, spareSeen_, [this](const Seen& seen) {
            return seen.z - view_.nearPlane;
        }, [](const Seen& a, const Seen& b, double share) {
            return Seen{a.x + (b.x - a.x) * share, a.y + (b.y - a.y) * share, a.z + (b.z - a.z) * share};
        });
        points_.clear();
        for (const Seen& seen : seen_) {
            points_.push_back(PointOf(seen));
        }
        return true;
    }

    Point PointOf(const Seen& seen) const {
        return {width_ / 2.0 * (1.0 + seen.x / (seen.z * view_.tanHalfWidth)),
            height_ / 2.0 * (1.0 - seen.y / (seen.z * view_.tanHalfHeight))};
    }

    // The distance to each edge, positive inside, and half the width of the lamp where it is narrowest.
    void FindEdges() {
        edges_.clear();
        halfWidth_ = std::numeric_limits<double>::infinity();
        for (std::size_t index = 0; index < points_.size(); ++index) {
            const Point& a = points_[index];
            const Point& b = points_[(index + 1) % points_.size()];
            const double length = Length(a, b);
            Even edge{0.0, -(b.y - a.y) / length, (b.x - a.x) / length};
            edge.atOrigin = -edge.At(a);
            double farthest = 0.0;
            for (const Point& point : points_) {
                farthest = std::max(farthest, edge.At(point));
            }
            halfWidth_ = std::min(halfWidth_, farthest / 2.0);
            edges_.push_back(edge);
        }
    }

    void CutPieces(const BloomLamp& lamp, double light, LampTriangles& triangles) {
        const double share = std::clamp((halfWidth_ - kNarrowest) / kNarrowRange, 0.0, 1.0) * light;
        if (share <= 0.0) {
            return;
        }
        // A texel whose middle lies beyond the edge by less than half of it still belongs to the lamp.
        const double beyond = grid_.pixels / 2.0;
        whole_ = {{0.0, 0.0}, {grid_.columns * grid_.pixels, 0.0},
            {grid_.columns * grid_.pixels, grid_.rows * grid_.pixels}, {0.0, grid_.rows * grid_.pixels}};
        for (const Even& edge : edges_) {
            ClipEven(whole_, spare_, {edge.atOrigin + beyond, edge.x, edge.y});
        }
        for (const Point& point : whole_) {
            triangles.left = std::min(triangles.left, point.x);
            triangles.top = std::min(triangles.top, point.y);
            triangles.right = std::max(triangles.right, point.x);
            triangles.bottom = std::max(triangles.bottom, point.y);
        }
        for (std::size_t index = 0; index < edges_.size() && whole_.size() >= 3; ++index) {
            piece_ = whole_;
            for (std::size_t other = 0; other < edges_.size(); ++other) {
                if (other != index) {
                    ClipEven(piece_, spare_, edges_[other] - edges_[index]);
                }
            }
            for (std::size_t corner = 2; corner < piece_.size(); ++corner) {
                for (const Point& point : {piece_[0], piece_[corner - 1], piece_[corner]}) {
                    triangles.vertices.push_back(VertexOf(point, edges_[index], share, lamp));
                }
            }
        }
    }

    LampVertex VertexOf(const Point& point, const Even& edge, double share, const BloomLamp& lamp) const {
        const double inside = std::min(kReadInside + kReadInsideTexel * grid_.pixels, halfWidth_);
        const auto toFloat = [](double value) {
            return static_cast<float>(value);
        };
        return {{toFloat(2.0 * point.x / (grid_.columns * grid_.pixels) - 1.0),
                toFloat(1.0 - 2.0 * point.y / (grid_.rows * grid_.pixels))},
            {toFloat(edge.At(point)), toFloat(edge.x), toFloat(edge.y), toFloat(inside)},
            {toFloat(inverseDepth_.At(point)), toFloat(inverseDepth_.x * edge.x + inverseDepth_.y * edge.y),
                toFloat(std::hypot(inverseDepth_.x, inverseDepth_.y)), toFloat(share)},
            {lamp.most[0], lamp.most[1], lamp.most[2], lamp.isLate ? 1.0f : 0.0f}};
    }

    const render::EffectView& view_;
    const LampGrid& grid_;
    double width_;
    double height_;

    std::vector<Outline> outlines_;
    std::vector<Point> outlinePoints_;

    // Of the lamp at hand.
    std::vector<Seen> seen_;
    std::vector<Point> points_;
    std::vector<Even> edges_;
    Even inverseDepth_;
    double halfWidth_ = 0.0;

    std::vector<Point> whole_;
    std::vector<Point> piece_;
    std::vector<Seen> spareSeen_;
    std::vector<Point> spare_;
};

} // namespace

LampGrid GridOf(const render::EffectViewport& viewport) {
    LampGrid grid;
    grid.pixels = std::max(static_cast<double>(viewport.height) / kRows,
        static_cast<double>(viewport.width) / kMostColumns);
    const auto texels = [&](int pixels) {
        return std::max(1, static_cast<int>(std::ceil(pixels / grid.pixels - kRounding)));
    };
    grid.columns = texels(viewport.width);
    grid.rows = texels(viewport.height);
    return grid;
}

LampTriangles MakeLampTriangles(const BloomLamps& lamps, const render::EffectView& view, const LampGrid& grid) {
    LampCutter cutter(view, grid);
    for (const bool isLate : {false, true}) {
        for (const BloomLamp& lamp : lamps.lamps) {
            if (lamp.isLate == isLate) {
                cutter.See(lamps, lamp);
            }
        }
    }
    return cutter.Cut();
}

std::vector<render::EffectViewport> PartsWithLamps(const BloomLamps& lamps, const render::EffectView& view,
    const LampGrid& grid) {
    std::array<bool, kPartColumns * kPartRows> fields{};
    LampCutter cutter(view, grid);
    for (const BloomLamp& lamp : lamps.lamps) {
        cutter.MarkFields(lamps, lamp, fields);
    }
    const render::EffectViewport& viewport = view.viewport;
    std::vector<render::EffectViewport> parts;
    for (int row = 0; row < kPartRows; ++row) {
        const int top = viewport.height * row / kPartRows;
        const int bottom = viewport.height * (row + 1) / kPartRows;
        for (int column = 0; column < kPartColumns; ++column) {
            const int first = column;
            while (column < kPartColumns && fields[static_cast<std::size_t>(row * kPartColumns + column)]) {
                ++column;
            }
            const int left = viewport.width * first / kPartColumns;
            const int right = viewport.width * column / kPartColumns;
            if (right > left && bottom > top) {
                parts.push_back({viewport.x + left, viewport.y + top, right - left, bottom - top});
            }
        }
    }
    return parts;
}

} // namespace bloom
} // namespace cse
