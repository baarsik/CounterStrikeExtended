#include "bloom_reference.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace bloom_test {

// A lamp as the view shows it. Places are pixels of the view.
struct Bloom::Shape {
    struct Edge {
        double x; // Unit vector to the inside
        double y;
        double away; // Of the origin
    };
    std::vector<Edge> edges;
    double left = 0;
    double top = 0;
    double right = 0;
    double bottom = 0;
    double halfWidth = 0;
    // 1 / the depth of its plane at the origin, and the change for a pixel to the right and down.
    std::array<double, 3> inverse{};
    bool isLate = false;
    Color most{};

    double InverseDepth(double x, double y) const {
        return inverse[0] + inverse[1] * x + inverse[2] * y;
    }
};

// What a texel sees of a lamp.
struct Bloom::Sight {
    double coverage = 0;
    double shown = 0; // Share of the samples in which nothing hides the lamp.
    Color color{};
    double through = 0; // Share of the light that the smoke before it lets through.
    double depth = 0;
};

namespace {

constexpr double kWhite = 255.0;
constexpr double kPi = 3.14159265358979323846;

Color operator+(const Color& a, const Color& b) {
    return {{a[0] + b[0], a[1] + b[1], a[2] + b[2]}};
}

Color operator*(const Color& a, double scale) {
    return {{a[0] * scale, a[1] * scale, a[2] * scale}};
}

struct Vector {
    double x;
    double y;
    double z;
};

Vector Cross(const Vector& a, const Vector& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vector operator-(const Vector& a, const Vector& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

// To the right, up and along the view direction.
Vector ToEye(const cse::bloom::Place& place, const EffectView& view) {
    const auto along = [&](const float* direction) {
        double sum = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            sum += (static_cast<double>(place[axis]) - view.eye[axis]) * direction[axis];
        }
        return sum;
    };
    return {along(view.right), along(view.up), along(view.forward)};
}

// The part of a polygon beyond the near plane.
std::vector<Vector> BeforeEye(const std::vector<Vector>& polygon, double nearPlane) {
    std::vector<Vector> kept;
    for (std::size_t index = 0; index < polygon.size(); ++index) {
        const Vector& a = polygon[index];
        const Vector& b = polygon[(index + 1) % polygon.size()];
        if (a.z >= nearPlane) {
            kept.push_back(a);
        }
        if ((a.z >= nearPlane) != (b.z >= nearPlane)) {
            const double share = (nearPlane - a.z) / (b.z - a.z);
            kept.push_back({a.x + (b.x - a.x) * share, a.y + (b.y - a.y) * share, nearPlane});
        }
    }
    return kept;
}

// An 8-bit target.
double Stored(double value) {
    return std::floor(std::clamp(value, 0.0, 1.0) * kWhite + 0.5) / kWhite;
}

// The color and what smoke lets through there.
std::array<double, Picture::kChannels> ReadPicture(const Picture& picture, double x, double y) {
    const double left = std::floor(x - 0.5);
    const double top = std::floor(y - 0.5);
    const double right = x - 0.5 - left;
    const double below = y - 0.5 - top;
    std::array<double, Picture::kChannels> sum{};
    for (int corner = 0; corner < 4; ++corner) {
        const int column = std::clamp(static_cast<int>(left) + corner % 2, 0, picture.width - 1);
        const int row = std::clamp(static_cast<int>(top) + corner / 2, 0, picture.height - 1);
        const double weight = (corner % 2 ? right : 1 - right) * (corner / 2 ? below : 1 - below);
        const unsigned char* pixel = &picture.bytes[picture.At(column, row)];
        for (std::size_t channel = 0; channel < sum.size(); ++channel) {
            sum[channel] += weight * pixel[channel] / kWhite;
        }
    }
    return sum;
}

Light Halved(const Light& light, double spread) {
    Light half((light.Columns() + 1) / 2, (light.Rows() + 1) / 2);
    for (int row = 0; row < half.Rows(); ++row) {
        for (int column = 0; column < half.Columns(); ++column) {
            const double x = 2.0 * column + 1;
            const double y = 2.0 * row + 1;
            half.At(column, row) = (light.Read(x - spread, y - spread) + light.Read(x + spread, y - spread) +
                light.Read(x - spread, y + spread) + light.Read(x + spread, y + spread)) * 0.25;
        }
    }
    return half;
}

// The light of a lamp of this color. What the fog adds does not glow.
Color LightOf(const Color& color, const Haze& haze, const Constants& constants) {
    if (haze.share <= constants.thickHaze) {
        return {};
    }
    Color behind{};
    Color own{};
    for (std::size_t channel = 0; channel < color.size(); ++channel) {
        behind[channel] = std::max(0.0, color[channel] - haze.light[channel]);
        own[channel] = std::min(1.0, behind[channel] / haze.share);
        behind[channel] = std::min(1.0, behind[channel]);
    }
    return behind * std::clamp((Brightness(own) - constants.lampStart) / constants.lampRange, 0.0, 1.0);
}

} // namespace

double Brightness(const Color& color) {
    return 0.299 * color[0] + 0.587 * color[1] + 0.114 * color[2];
}

double Strongest(const Color& color) {
    return std::max({color[0], color[1], color[2]});
}

double ColorNoise(double x, double y) {
    const auto fraction = [](double value) {
        return value - std::floor(value);
    };
    return 2 * fraction(52.9829189 * fraction(0.06711056 * x + 0.00583715 * y)) - 1;
}

Light::Light(int columns, int rows) : columns_(columns), rows_(rows),
    colors_(static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows)) {
}

Color& Light::At(int column, int row) {
    return colors_[static_cast<std::size_t>(row) * static_cast<std::size_t>(columns_) +
        static_cast<std::size_t>(column)];
}

const Color& Light::At(int column, int row) const {
    return colors_[static_cast<std::size_t>(row) * static_cast<std::size_t>(columns_) +
        static_cast<std::size_t>(column)];
}

Color Light::Read(double x, double y) const {
    const int left = static_cast<int>(std::floor(x - 0.5));
    const int top = static_cast<int>(std::floor(y - 0.5));
    Color sum{};
    for (int row = std::max(top, 0); row < std::min(top + 2, rows_); ++row) {
        for (int column = std::max(left, 0); column < std::min(left + 2, columns_); ++column) {
            sum = sum + At(column, row) *
                ((1 - std::fabs(x - 0.5 - column)) * (1 - std::fabs(y - 0.5 - row)));
        }
    }
    return sum;
}

Color Light::Smooth(double x, double y) const {
    const auto weightOf = [](double distance) {
        const double size = std::fabs(distance);
        return size >= 2 ? 0.0 : size >= 1 ? (2 - size) * (2 - size) * (2 - size) / 6 :
            2.0 / 3 - size * size * (1 - size / 2);
    };
    const int left = static_cast<int>(std::floor(x - 0.5)) - 1;
    const int top = static_cast<int>(std::floor(y - 0.5)) - 1;
    Color sum{};
    for (int row = std::max(top, 0); row < std::min(top + 4, rows_); ++row) {
        for (int column = std::max(left, 0); column < std::min(left + 4, columns_); ++column) {
            sum = sum + At(column, row) * (weightOf(x - 0.5 - column) * weightOf(y - 0.5 - row));
        }
    }
    return sum;
}

std::vector<Bloom::Shape> Bloom::ShapesOf(const BloomLamps& lamps) const {
    constexpr int kDiscCorners = 12;
    const double width = view_.viewport.width;
    const double height = view_.viewport.height;
    std::vector<Shape> shapes;
    for (const BloomLamp& lamp : lamps.lamps) {
        Shape shape;
        shape.isLate = lamp.isLate;
        shape.most = {{lamp.most[0], lamp.most[1], lamp.most[2]}};
        std::vector<Vector> corners;
        for (std::size_t index = 0; index < lamp.corners; ++index) {
            corners.push_back(ToEye(lamps.corners[lamp.firstCorner + index], view_));
        }
        if (lamp.radius > 0) {
            const Vector middle = corners[0];
            if (middle.z <= view_.nearPlane) {
                continue;
            }
            corners.clear();
            for (int index = 0; index < kDiscCorners; ++index) {
                const double angle = 2 * kPi * index / kDiscCorners;
                corners.push_back({middle.x + lamp.radius * std::sin(angle), middle.y + lamp.radius * std::cos(angle),
                    middle.z});
            }
            shape.inverse = {{1 / std::max(middle.z - lamp.radius, middle.z / 2), 0, 0}};
        } else {
            // The largest triangle from the first corner tells the plane best.
            Vector normal{0, 0, 0};
            const auto size = [](const Vector& vector) {
                return vector.x * vector.x + vector.y * vector.y + vector.z * vector.z;
            };
            for (std::size_t a = 1; a < corners.size(); ++a) {
                for (std::size_t b = a + 1; b < corners.size(); ++b) {
                    const Vector candidate = Cross(corners[a] - corners[0], corners[b] - corners[0]);
                    normal = size(candidate) > size(normal) ? candidate : normal;
                }
            }
            const double away = normal.x * corners[0].x + normal.y * corners[0].y + normal.z * corners[0].z;
            if (away == 0) {
                continue;
            }
            const double across = normal.x * view_.tanHalfWidth / away;
            const double up = normal.y * view_.tanHalfHeight / away;
            shape.inverse = {{normal.z / away - across + up, 2 * across / width, -2 * up / height}};
            corners = BeforeEye(corners, view_.nearPlane);
        }

        struct Corner {
            double x;
            double y;
        };
        std::vector<Corner> places;
        double twiceArea = 0;
        for (const Vector& corner : corners) {
            places.push_back({width / 2 * (1 + corner.x / corner.z / view_.tanHalfWidth),
                height / 2 * (1 - corner.y / corner.z / view_.tanHalfHeight)});
        }
        shape.halfWidth = std::numeric_limits<double>::infinity();
        shape.left = shape.top = shape.halfWidth;
        shape.right = shape.bottom = -shape.halfWidth;
        for (std::size_t index = 0; index < places.size(); ++index) {
            const Corner& a = places[index];
            const Corner& b = places[(index + 1) % places.size()];
            twiceArea += a.x * b.y - b.x * a.y;
            shape.left = std::min(shape.left, a.x);
            shape.right = std::max(shape.right, a.x);
            shape.top = std::min(shape.top, a.y);
            shape.bottom = std::max(shape.bottom, a.y);
            const double length = std::hypot(b.x - a.x, b.y - a.y);
            if (length < 0.01) {
                continue;
            }
            const Shape::Edge edge{(a.y - b.y) / length, (b.x - a.x) / length,
                -((a.y - b.y) * a.x + (b.x - a.x) * a.y) / length};
            double farthest = 0;
            for (const Corner& corner : places) {
                farthest = std::max(farthest, edge.x * corner.x + edge.y * corner.y + edge.away);
            }
            shape.halfWidth = std::min(shape.halfWidth, farthest / 2);
            shape.edges.push_back(edge);
        }
        // Seen from behind, the corners run the other way round.
        if (shape.edges.size() >= 3 && twiceArea > 2.0e-4) {
            shapes.push_back(shape);
        }
    }
    return shapes;
}

Bloom::Sight Bloom::Look(const Scene& scene, const Shape& shape, int column, int row) const {
    // The middle of the texel, in pixels of the view.
    const double x = (column + 0.5) * pixels_;
    const double y = (row + 0.5) * pixels_;
    const Shape::Edge* nearest = nullptr;
    double inside = std::numeric_limits<double>::infinity();
    for (const Shape::Edge& edge : shape.edges) {
        const double distance = edge.x * x + edge.y * y + edge.away;
        if (distance < inside) {
            inside = distance;
            nearest = &edge;
        }
    }
    Sight sight;
    sight.coverage = std::clamp(inside / pixels_ + 0.5, 0.0, 1.0);
    if (sight.coverage <= 0) {
        return sight;
    }
    const double usualReach = 1 + pixels_ / 2;
    const double reach = std::min(usualReach, shape.halfWidth);
    const double step = std::max(0.0, reach - inside);
    // In a narrow lamp only the pixel under the place shows nothing beside it.
    const double evenness = std::clamp((reach - 1) / (usualReach - 1), 0.0, 1.0);
    const double middleX = x + nearest->x * step;
    const double middleY = y + nearest->y * step;
    const double inverse = shape.InverseDepth(middleX, middleY);
    const double nearestShown = 1 / (inverse + std::hypot(shape.inverse[1], shape.inverse[2]) +
        constants_.tolerance * inverse * inverse);
    sight.depth = 1 / inverse;
    const auto& viewport = view_.viewport;
    int weights = 0;
    int shown = 0;
    const bool isDeep = inside >= constants_.deep * pixels_;
    const int samples = isDeep ? 1 : scene.depths.samples; // Of each read.
    for (int read = 0; read < 4; ++read) {
        const auto placeOf = [&](double middle, bool isSecond, int size) {
            const double pixel = std::floor(middle) + 0.5;
            const double beside = (isSecond ? 0.25 : -0.25) * pixels_;
            return std::clamp(pixel + (middle + beside - pixel) * evenness, 0.5, size - 0.5);
        };
        const double placeX = viewport.x + placeOf(middleX, read % 2 != 0, viewport.width);
        const double placeY = viewport.y + placeOf(middleY, read / 2 != 0, viewport.height);
        const float* depths = scene.depths.At(static_cast<int>(placeX), static_cast<int>(placeY)) +
            (isDeep ? read % scene.depths.samples : 0);
        const int count = static_cast<int>(std::count_if(depths, depths + samples, [&](float depth) {
            return depth >= nearestShown;
        }));
        if (count > 0) {
            shown += count;
            // A pixel at the edge of something else also shows that.
            weights += count * count;
            const auto pixel = ReadPicture(scene.picture, placeX, placeY);
            sight.color = sight.color + Color{{pixel[0], pixel[1], pixel[2]}} * (count * count);
            sight.through += pixel[3] * (count * count);
        }
    }
    if (shown > 0) {
        sight.color = sight.color * (1.0 / weights);
        sight.through /= weights;
    }
    sight.shown = shown / (4.0 * samples);
    return sight;
}

void Bloom::AddLamp(const Scene& world, const Scene& finished, const std::vector<Shape>& shapes, const HazeAt& haze) {
    // The color of the lamps before anything is drawn over them, times the share of a texel that shows them.
    Light early(lamps_.Columns(), lamps_.Rows());
    std::vector<double> earlyShares(static_cast<std::size_t>(early.Columns()) * early.Rows());
    const auto forTexels = [&](const Shape& shape, const auto& use) {
        const auto from = [&](double pixel) {
            return std::max(0, static_cast<int>(std::floor(pixel / pixels_)) - 1);
        };
        const auto to = [&](double pixel, int count) {
            return std::min<double>(count, std::ceil(pixel / pixels_) + 1);
        };
        for (int row = from(shape.top); row < to(shape.bottom, lamps_.Rows()); ++row) {
            for (int column = from(shape.left); column < to(shape.right, lamps_.Columns()); ++column) {
                use(column, row);
            }
        }
    };
    for (const Shape& shape : shapes) {
        if (shape.isLate || shape.halfWidth <= constants_.narrowest) {
            continue;
        }
        forTexels(shape, [&](int column, int row) {
            const Sight sight = Look(world, shape, column, row);
            const double share = sight.coverage * sight.shown;
            for (std::size_t channel = 0; channel < sight.color.size(); ++channel) {
                double& stored = early.At(column, row)[channel];
                stored = Stored(stored + sight.color[channel] * share);
            }
            double& stored = earlyShares[static_cast<std::size_t>(row) * early.Columns() + column];
            stored = Stored(stored + share);
        });
    }
    for (const Shape& shape : shapes) {
        const double wide = std::clamp((shape.halfWidth - constants_.narrowest) / constants_.narrowRange, 0.0, 1.0);
        if (wide <= 0) {
            continue;
        }
        forTexels(shape, [&](int column, int row) {
            const Sight sight = Look(finished, shape, column, row);
            if (sight.shown <= 0) {
                return;
            }
            Color color{};
            double clear = 1;
            if (shape.isLate) {
                for (std::size_t channel = 0; channel < color.size(); ++channel) {
                    color[channel] = std::min(sight.color[channel], shape.most[channel]);
                }
            } else {
                const double share = earlyShares[static_cast<std::size_t>(row) * early.Columns() + column];
                if (share <= 0) {
                    return;
                }
                color = early.At(column, row) * (1 / share);
                clear = std::clamp((Strongest(sight.color) / std::max(Strongest(color), constants_.least) -
                    constants_.hiddenShare) / constants_.clearRange, 0.0, 1.0);
            }
            const double x = (column + 0.5) * pixels_;
            const double y = (row + 0.5) * pixels_;
            const Haze before = haze ? haze(view_.viewport.x + x, view_.viewport.y + y, sight.depth) : Haze{};
            const double toEdge = std::min({x, y, view_.viewport.width - x, view_.viewport.height - y});
            const double inView = std::clamp(toEdge / (constants_.border * pixels_), 0.0, 1.0);
            const double through = std::clamp((sight.through - constants_.smokedShare) /
                (1 - constants_.smokedShare), 0.0, 1.0);
            const Color light = LightOf(color, before, constants_) *
                (clear * std::pow(through, 3) * sight.shown * sight.coverage * inView * wide);
            for (std::size_t channel = 0; channel < light.size(); ++channel) {
                double& stored = lamps_.At(column, row)[channel];
                stored = Stored(stored + light[channel]);
            }
        });
    }
}

Bloom::Bloom(const Scene& world, const Scene& finished, const BloomLamps& lamps, const EffectView& view,
    const HazeAt& haze, const Constants& constants) : finished_(finished), view_(view), constants_(constants) {
    const auto& viewport = view.viewport;
    pixels_ = std::max(double(viewport.height) / constants.rows, double(viewport.width) / constants.mostColumns);
    const auto texels = [&](int pixels) {
        return std::max(1, static_cast<int>(std::ceil(pixels / pixels_ - 1.0e-9)));
    };
    lamps_ = Light(texels(viewport.width), texels(viewport.height));
    AddLamp(world, finished, ShapesOf(lamps), haze);

    const Light* larger = &lamps_;
    for (Light& level : levels_) {
        level = Halved(*larger, constants.spread);
        larger = &level;
    }
    mixed_ = levels_.back();
    double share = constants.shares.back();
    for (std::size_t index = levels_.size() - 1; index-- > 1;) {
        Light mixed = levels_[index];
        for (int row = 0; row < mixed.Rows(); ++row) {
            for (int column = 0; column < mixed.Columns(); ++column) {
                mixed.At(column, row) = mixed.At(column, row) * constants.shares[index - 1] +
                    mixed_.Smooth((column + 0.5) / 2, (row + 0.5) / 2) * share;
            }
        }
        mixed_ = mixed;
        share = 1;
    }
}

Color Bloom::GlowAt(int column, int row) const {
    // The mixed picture has the size of level 1, whose texels are four of the picture of the lamps wide.
    const Color light = mixed_.Smooth((column + 0.5) / (4 * pixels_), (row + 0.5) / (4 * pixels_));
    const double strongest = Strongest(light);
    if (strongest <= 0) {
        return {};
    }
    const double glow = constants_.gain * strongest;
    const double shown = constants_.strength * glow / (1 + glow / constants_.most);
    const auto squared = [&](double channel) {
        return channel / strongest * (channel / strongest) * shown;
    };
    return {{squared(light[0]), squared(light[1]), squared(light[2])}};
}

Picture Bloom::Draw() const {
    Picture drawn = finished_.picture;
    for (int row = 0; row < view_.viewport.height; ++row) {
        for (int column = 0; column < view_.viewport.width; ++column) {
            const Color glow = GlowAt(column, row);
            if (Strongest(glow) < constants_.least) {
                continue;
            }
            const int x = view_.viewport.x + column;
            const int y = view_.viewport.y + row;
            const double noise = ColorNoise(x + 0.5, y + 0.5);
            unsigned char* pixel = &drawn.bytes[drawn.At(x, y)];
            for (std::size_t channel = 0; channel < glow.size(); ++channel) {
                const double light = glow[channel] + std::min(glow[channel], constants_.noise) * noise;
                pixel[channel] = static_cast<unsigned char>(std::lround(light * kWhite + pixel[channel] * (1 - light)));
            }
        }
    }
    return drawn;
}

} // namespace bloom_test
