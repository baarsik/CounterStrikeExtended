#include "bloom_lamps.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>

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
constexpr double kNearestShareOfDisc = 0.5; // Of its distance: a disc comes no nearer to the eye by its radius.
constexpr double kPi = 3.14159265358979323846;

constexpr int kPartColumns = 16; // The parts with lamps are put together from as many fields of the view.
constexpr int kPartRows = 9;
constexpr double kReadSpread = 0.25; // Texels, as kBloomReadSpread in shaders/shared/bloom.h.
constexpr double kReadBeyond = 2.0; // Pixels, because a read is moved to the middle of a pixel and mixes neighbors.

// What a view costs the graphics card is counted in small pictures whose texels all lie near the edge of a lamp. Deep
// inside a lamp a texel needs fewer depths and so less time.
constexpr double kDeep = 4.0;     // Texels from the edge, as kBloomDeep in shaders/shared/bloom.h.
constexpr double kDeepWork = 0.25;
constexpr double kUsualWork = 0.7;       // For lamps with all of their light. No view of a stock map needs as much.
constexpr double kMostWork = 10.0 / 3.0; // With those that fade.

constexpr double kNotInLastPicture = -1.0;
constexpr double kLightStep = 1.0 / 80.0; // From picture to picture. No pixel changes by more than 2.5 of 255 levels.
constexpr double kGlowBend = 2.5;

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
    double work = 0.0;
};

double LightInLastPicture(const LampLights& lights, std::uint64_t name) {
    const auto place = std::lower_bound(lights.lamps.begin(), lights.lamps.end(), name,
        [](const LampLights::Lamp& lamp, std::uint64_t other) {
            return lamp.name < other;
        });
    const bool isThere = place != lights.lamps.end() && place->name == name;
    return isThere ? place->light : kNotInLastPicture;
}

// The light of each lamp in this picture. The nearest lamps hide those behind them, so they get theirs first, until the
// usual work is used up. The others go dark and come back in small steps, for which there is some more work. A lamp
// that comes into the view has all of its light at once, or none if it is not among the first or no work is left.
std::vector<double> LightsOf(const std::vector<Outline>& outlines, LampLights& last) {
    std::vector<std::size_t> order(outlines.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    // Of lamps that are equally near always the same one comes first.
    std::sort(order.begin(), order.end(), [&outlines](std::size_t a, std::size_t b) {
        const Outline& first = outlines[a];
        const Outline& second = outlines[b];
        return first.nearness != second.nearness ? first.nearness > second.nearness :
            first.lamp->name < second.lamp->name;
    });

    std::vector<double> lights(outlines.size(), 0.0);
    std::vector<std::size_t> dark; // Lamps that shall get light.
    std::vector<std::size_t> fading;
    double wanted = 0.0;
    double work = 0.0;
    for (const std::size_t index : order) {
        const Outline& outline = outlines[index];
        wanted += outline.work;
        const double before = LightInLastPicture(last, outline.lamp->name);
        double& light = lights[index];
        if (wanted > kUsualWork) {
            light = std::max(before - kLightStep, 0.0);
            if (light > 0.0) {
                fading.push_back(index);
            }
        } else if (before > 0.0) {
            light = std::min(before + kLightStep, 1.0);
        } else {
            light = before;
            dark.push_back(index);
        }
        work += light > 0.0 ? outline.work : 0.0;
    }
    for (const std::size_t index : dark) {
        double& light = lights[index];
        const bool isNew = light == kNotInLastPicture;
        light = 0.0;
        if (work + outlines[index].work <= kMostWork) {
            work += outlines[index].work;
            light = isNew ? 1.0 : kLightStep;
        }
    }
    // Only many large lamps in one place that the eye comes close to can need so much before the others are dark. With
    // the most expensive ones first, as few lamps as possible lose their light at once.
    if (work > kMostWork) {
        std::stable_sort(fading.begin(), fading.end(), [&outlines](std::size_t a, std::size_t b) {
            return outlines[a].work > outlines[b].work;
        });
        for (auto lamp = fading.begin(); lamp != fading.end() && work > kMostWork; ++lamp) {
            work -= outlines[*lamp].work;
            lights[*lamp] = 0.0;
        }
    }

    last.lamps.clear();
    for (std::size_t index = 0; index < outlines.size(); ++index) {
        last.lamps.push_back({outlines[index].lamp->name, lights[index]});
    }
    std::sort(last.lamps.begin(), last.lamps.end(), [](const LampLights::Lamp& a, const LampLights::Lamp& b) {
        return a.name < b.name;
    });
    return lights;
}

// The glow is not even in the light that feeds it: a little light already gives much of the glow.
double ShareOf(double light) {
    return light / (1.0 + kGlowBend * (1.0 - light));
}

class LampCutter {
public:
    LampCutter(const render::EffectView& view, const LampGrid& grid) : view_(view), grid_(grid),
        width_(view.viewport.width), height_(view.viewport.height) {
    }

    void See(const BloomLamps& lamps, const BloomLamp& lamp) {
        if (FindShape(lamps, lamp)) {
            AddOutline(lamp);
        }
    }

    // Marks the fields that hold a pixel between the first and the last column and row of the lamp as it is drawn, or
    // one near them. At a sharp corner that reaches far beyond the lamp.
    void MarkFields(const BloomLamps& lamps, const BloomLamp& lamp,
        std::array<bool, kPartColumns * kPartRows>& fields) {
        if (!FindShape(lamps, lamp)) {
            return;
        }
        FindEdges();
        if (halfWidth_ <= kNarrowest) {
            return;
        }
        FindWhole();
        if (whole_.empty()) {
            return;
        }
        const auto byX = std::minmax_element(whole_.begin(), whole_.end(), [](const Point& a, const Point& b) {
            return a.x < b.x;
        });
        const auto byY = std::minmax_element(whole_.begin(), whole_.end(), [](const Point& a, const Point& b) {
            return a.y < b.y;
        });
        // From half a texel beyond the edge a texel reads as far inside as any other.
        const double inward = grid_.pixels / 2.0 + kReadInside + kReadInsideTexel * grid_.pixels;
        const double around = inward + kReadSpread * grid_.pixels + kReadBeyond;
        const double left = byX.first->x - around;
        const double right = byX.second->x + around;
        const double top = byY.first->y - around;
        const double bottom = byY.second->y + around;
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

    LampTriangles Cut(LampLights& last) {
        LampTriangles triangles;
        triangles.left = std::numeric_limits<double>::infinity();
        triangles.top = triangles.left;
        triangles.right = -triangles.left;
        triangles.bottom = -triangles.left;
        const std::vector<double> lights = LightsOf(outlines_, last);
        for (std::size_t index = 0; index < outlines_.size(); ++index) {
            const Outline& outline = outlines_[index];
            const double light = lights[index];
            triangles.work += light > 0.0 ? outline.work : 0.0;
            triangles.areAllLit = triangles.areAllLit && light >= 1.0;
            if (light > 0.0) {
                const auto first = outlinePoints_.begin() + static_cast<std::ptrdiff_t>(outline.firstPoint);
                points_.assign(first, first + static_cast<std::ptrdiff_t>(outline.points));
                inverseDepth_ = outline.inverseDepth;
                FindEdges();
                CutPieces(*outline.lamp, ShareOf(light), triangles);
            }
            if (!outline.lamp->isLate) {
                triangles.earlyVertices = triangles.vertices.size();
            }
        }
        return triangles;
    }

private:
    // The corners between the edges of the lamp in the view, or false for a lamp that is too small or cannot be drawn.
    bool FindShape(const BloomLamps& lamps, const BloomLamp& lamp) {
        if (!FindPoints(lamps, lamp)) {
            return false;
        }
        RemoveStraightCorners(points_);
        return points_.size() >= 3 && AreaOf(points_) > kSmallestArea;
    }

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
        const double inside = AreaOf(piece_);
        double area = inside + around * beyond;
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
        // Never more than what is deep inside, and the same without a jump for a lamp of any width.
        const double notNearEdge = std::max(inside - around * kDeep * grid_.pixels, 0.0);
        const double deep = notNearEdge > 0.0 ? notNearEdge * notNearEdge / inside : 0.0;
        const double picture = grid_.columns * grid_.pixels * grid_.rows * grid_.pixels;
        outlines_.push_back({&lamp, outlinePoints_.size(), points_.size(), inverseDepth_, nearness,
            (area - (1.0 - kDeepWork) * deep) / picture});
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

    // The part of the picture that is drawn for the lamp. A texel whose middle lies beyond the edge by less than half
    // a texel still belongs to the lamp.
    void FindWhole() {
        const double beyond = grid_.pixels / 2.0;
        whole_ = {{0.0, 0.0}, {grid_.columns * grid_.pixels, 0.0},
            {grid_.columns * grid_.pixels, grid_.rows * grid_.pixels}, {0.0, grid_.rows * grid_.pixels}};
        for (const Even& edge : edges_) {
            ClipEven(whole_, spare_, {edge.atOrigin + beyond, edge.x, edge.y});
        }
    }

    void CutPieces(const BloomLamp& lamp, double light, LampTriangles& triangles) {
        const double share = std::clamp((halfWidth_ - kNarrowest) / kNarrowRange, 0.0, 1.0) * light;
        if (share <= 0.0) {
            return;
        }
        FindWhole();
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

LampTriangles MakeLampTriangles(const BloomLamps& lamps, const render::EffectView& view, const LampGrid& grid,
    LampLights& lights) {
    LampCutter cutter(view, grid);
    for (const bool isLate : {false, true}) {
        for (const BloomLamp& lamp : lamps.lamps) {
            if (lamp.isLate == isLate) {
                cutter.See(lamps, lamp);
            }
        }
    }
    return cutter.Cut(lights);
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
