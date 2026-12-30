#include "bloom_reference.h"

#include <algorithm>
#include <cmath>

namespace bloom_test {
namespace {

constexpr double kWhite = 255.0;

Color operator+(const Color& a, const Color& b) {
    return {{a[0] + b[0], a[1] + b[1], a[2] + b[2]}};
}

Color operator*(const Color& a, double scale) {
    return {{a[0] * scale, a[1] * scale, a[2] * scale}};
}

double Strongest(const Color& color) {
    return std::max({color[0], color[1], color[2]});
}

// The mean of the four values around a place whose middle of the first value lies at 0.
template<typename Get>
Color Between(double x, double y, int columns, int rows, const Get& get) {
    const double left = std::floor(x);
    const double top = std::floor(y);
    const double right = x - left;
    const double below = y - top;
    const auto at = [&](double column, double row) {
        return get(std::clamp(static_cast<int>(column), 0, columns - 1),
            std::clamp(static_cast<int>(row), 0, rows - 1));
    };
    return (at(left, top) * (1 - right) + at(left + 1, top) * right) * (1 - below) +
        (at(left, top + 1) * (1 - right) + at(left + 1, top + 1) * right) * below;
}

Light Halved(const Light& light) {
    Light half((light.Columns() + 1) / 2, (light.Rows() + 1) / 2);
    for (int row = 0; row < half.Rows(); ++row) {
        for (int column = 0; column < half.Columns(); ++column) {
            half.At(column, row) = light.Tent((column + 0.5) / half.Columns(), (row + 0.5) / half.Rows());
        }
    }
    return half;
}

// Adds a smaller picture to one of its own size.
Light Mixed(const Light& smaller, double smallerShare, const Light& same, double sameShare) {
    Light mixed(same.Columns(), same.Rows());
    for (int row = 0; row < mixed.Rows(); ++row) {
        for (int column = 0; column < mixed.Columns(); ++column) {
            mixed.At(column, row) = smaller.Smooth((column + 0.5) / mixed.Columns(), (row + 0.5) / mixed.Rows()) *
                smallerShare + same.At(column, row) * sameShare;
        }
    }
    return mixed;
}

} // namespace

double Brightness(const Color& color) {
    return 0.299 * color[0] + 0.587 * color[1] + 0.114 * color[2];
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
    return Between(x * columns_ - 0.5, y * rows_ - 0.5, columns_, rows_, [&](int column, int row) {
        return At(column, row);
    });
}

Color Light::Tent(double x, double y) const {
    const double across = 0.5 / columns_;
    const double along = 0.5 / rows_;
    return (Read(x - across, y - along) + Read(x + across, y - along) + Read(x - across, y + along) +
        Read(x + across, y + along)) * 0.25;
}

Color Light::Smooth(double x, double y) const {
    constexpr int kTexels = 4; // In each direction.
    const auto weightOf = [](double distance) {
        const double size = std::fabs(distance);
        return size >= 2 ? 0.0 : size >= 1 ? (2 - size) * (2 - size) * (2 - size) / 6 :
            2.0 / 3 - size * size * (1 - size / 2);
    };
    const double across = x * columns_ - 0.5;
    const double along = y * rows_ - 0.5;
    const int left = static_cast<int>(std::floor(across)) - 1;
    const int top = static_cast<int>(std::floor(along)) - 1;
    Color sum{};
    for (int row = top; row < top + kTexels; ++row) {
        for (int column = left; column < left + kTexels; ++column) {
            sum = sum + At(std::clamp(column, 0, columns_ - 1), std::clamp(row, 0, rows_ - 1)) *
                (weightOf(across - column) * weightOf(along - row));
        }
    }
    return sum;
}

template<typename Select>
Color Bloom::ReadScene(const Picture& scene, int column, int row, const Select& select) const {
    const Light& target = levels_[0];
    Color sum{};
    for (int y = 0; y < reads_; ++y) {
        for (int x = 0; x < reads_; ++x) {
            // In pixels of the view. The middle of the first pixel lies at a half.
            const double across = (column + (x + 0.5) / reads_) * view_.width / target.Columns();
            const double along = (row + (y + 0.5) / reads_) * view_.height / target.Rows();
            sum = sum + select(Between(across - 0.5, along - 0.5, view_.width, view_.height, [&](int left, int top) {
                const unsigned char* pixel = &scene.bytes[scene.At(view_.left + left, view_.top + top)];
                return Color{{pixel[0] / kWhite, pixel[1] / kWhite, pixel[2] / kWhite}};
            }));
        }
    }
    return sum * (1.0 / (reads_ * reads_));
}

Bloom::Bloom(const Picture& world, const Picture& finished, const View& view, const Constants& constants) :
    finished_(finished), view_(view), constants_(constants) {
    // A texel of the first level covers so many whole pixels in each direction.
    const int pixels = std::max(1, static_cast<int>(std::lround(double(view.height) / constants.rows)));
    const int rows = static_cast<int>(std::lround(double(view.height) / pixels));
    const int columns = std::max(1, static_cast<int>(std::lround(double(rows) * view.width / view.height)));
    reads_ = pixels <= 6 ? pixels : (pixels + 1) / 2;

    levels_[0] = Light(columns, rows);
    const auto lamp = [&](const Color& color) {
        const double share = std::clamp((Brightness(color) - constants.lampStart) / constants.lampRange, 0.0, 1.0);
        return color * (share * share);
    };
    const auto visible = [&](const Color& color) {
        return color * std::clamp((Brightness(color) - constants.visibleStart) / constants.visibleRange, 0.0, 1.0);
    };
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const Color before = ReadScene(world, column, row, lamp);
            if (Strongest(before) == 0) {
                continue;
            }
            const Color now = ReadScene(finished, column, row, visible);
            for (std::size_t channel = 0; channel < before.size(); ++channel) {
                levels_[0].At(column, row)[channel] = std::min(before[channel], now[channel]);
            }
        }
    }
    for (std::size_t level = 1; level < levels_.size(); ++level) {
        levels_[level] = Halved(levels_[level - 1]);
    }

    const Light two = Mixed(levels_[3], constants.shares[2], levels_[2], constants.shares[1]);
    const Light one = Mixed(two, 1, levels_[1], constants.shares[0]);
    glow_ = Light(columns, rows);
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const double x = (column + 0.5) / columns;
            const double y = (row + 0.5) / rows;
            const Color wide = levels_[4].Smooth(x, y);
            const double alone = std::clamp(1 - constants.crowd * Strongest(wide), 0.0, 1.0);
            const Color glow = (one.Smooth(x, y) + wide * constants.shares[3]) * (constants.gain * alone);
            glow_.At(column, row) = glow * (constants.strength / (1 + Strongest(glow) / constants.most));
        }
    }
}

Color Bloom::GlowAt(int column, int row) const {
    return glow_.Read((column + 0.5) / view_.width, (row + 0.5) / view_.height);
}

Picture Bloom::Draw() const {
    Picture drawn = finished_;
    for (int row = 0; row < view_.height; ++row) {
        for (int column = 0; column < view_.width; ++column) {
            const Color glow = GlowAt(column, row);
            if (Strongest(glow) < constants_.least) {
                continue;
            }
            const int x = view_.left + column;
            const int y = view_.top + row;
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
