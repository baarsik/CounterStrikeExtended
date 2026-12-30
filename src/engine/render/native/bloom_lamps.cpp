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

Seen See(const Place& place, const render::EffectView& view) {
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

class LampCutter {
public:
    LampCutter(const render::EffectView& view, const LampGrid& grid, LampTriangles& triangles) : view_(view),
        grid_(grid), triangles_(triangles), width_(view.viewport.width), height_(view.viewport.height) {
        triangles_.left = std::numeric_limits<double>::infinity();
        triangles_.top = triangles_.left;
        triangles_.right = -triangles_.left;
        triangles_.bottom = -triangles_.left;
    }

    void Add(const BloomLamps& lamps, const BloomLamp& lamp) {
        if (lamp.firstCorner > lamps.corners.size() || lamp.corners > lamps.corners.size() - lamp.firstCorner) {
            return;
        }
        const Place* corners = lamps.corners.data() + lamp.firstCorner;
        const bool isUsable = lamp.radius > 0.0f ? lamp.corners == 1 && SeeDisc(corners[0], lamp.radius) :
            SeePolygon(corners, lamp.corners);
        if (isUsable && FindEdges()) {
            CutPieces(lamp);
        }
    }

private:
    bool SeeDisc(const Place& middle, double radius) {
        const Seen seen = See(middle, view_);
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
            const Seen seen = See(corners[index], view_);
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
    bool FindEdges() {
        RemoveStraightCorners(points_);
        if (points_.size() < 3 || !(AreaOf(points_) > kSmallestArea)) {
            return false;
        }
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
        return true;
    }

    void CutPieces(const BloomLamp& lamp) {
        const double share = std::clamp((halfWidth_ - kNarrowest) / kNarrowRange, 0.0, 1.0);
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
            triangles_.left = std::min(triangles_.left, point.x);
            triangles_.top = std::min(triangles_.top, point.y);
            triangles_.right = std::max(triangles_.right, point.x);
            triangles_.bottom = std::max(triangles_.bottom, point.y);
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
                    triangles_.vertices.push_back(VertexOf(point, edges_[index], share, lamp));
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
    LampTriangles& triangles_;
    double width_;
    double height_;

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
    LampTriangles triangles;
    LampCutter cutter(view, grid, triangles);
    for (const bool isLate : {false, true}) {
        for (const BloomLamp& lamp : lamps.lamps) {
            if (lamp.isLate == isLate) {
                cutter.Add(lamps, lamp);
            }
        }
        if (!isLate) {
            triangles.earlyVertices = triangles.vertices.size();
        }
    }
    return triangles;
}

} // namespace bloom
} // namespace cse
