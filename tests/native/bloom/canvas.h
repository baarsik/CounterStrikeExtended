#pragma once

// Pictures of even shapes for the tests of bloom.

#include "bloom_reference.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bloom_test {

// Shapes may lie between two pixels: a pixel mixes its colors as a scene with 16 samples does.
class Canvas {
public:
    Canvas(int width, int height, const Color& background) : width_(width), height_(height),
        colors_(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), background),
        through_(colors_.size(), 1.0) {
    }

    int Width() const {
        return width_;
    }
    int Height() const {
        return height_;
    }
    Color& At(int x, int y) {
        return colors_[static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(x)];
    }

    // inside(x, y) tells whether a place belongs to the shape, which lies completely in the rectangle. Stores how much
    // of each pixel it covers, 0 to 255, if the caller wants to know.
    template<typename Inside>
    void Fill(double left, double top, double right, double bottom, const Color& color, const Inside& inside,
        std::vector<std::uint8_t>* coverage = nullptr) {
        constexpr int kSamples = 4; // In each direction.
        constexpr double kFull = 255.0;
        for (int y = std::max(0, static_cast<int>(std::floor(top))); y < std::min<double>(height_, bottom); ++y) {
            for (int x = std::max(0, static_cast<int>(std::floor(left))); x < std::min<double>(width_, right); ++x) {
                int count = 0;
                for (int sample = 0; sample < kSamples * kSamples; ++sample) {
                    const double sampleX = x + (sample % kSamples + 0.5) / kSamples;
                    const double sampleY = y + (sample / kSamples + 0.5) / kSamples;
                    count += sampleX >= left && sampleX < right && sampleY >= top && sampleY < bottom &&
                        inside(sampleX, sampleY);
                }
                const double share = static_cast<double>(count) / (kSamples * kSamples);
                Color& pixel = At(x, y);
                for (std::size_t channel = 0; channel < pixel.size(); ++channel) {
                    pixel[channel] += (color[channel] - pixel[channel]) * share;
                }
                if (coverage) {
                    std::uint8_t& covered = (*coverage)[static_cast<std::size_t>(y) * width_ + x];
                    covered = static_cast<std::uint8_t>(std::max<double>(covered, std::lround(share * kFull)));
                }
            }
        }
    }

    void FillRectangle(double left, double top, double width, double height, const Color& color,
        std::vector<std::uint8_t>* coverage = nullptr) {
        Fill(left, top, left + width, top + height, color, [](double, double) { return true; }, coverage);
    }

    void FillCircle(double x, double y, double radius, const Color& color,
        std::vector<std::uint8_t>* coverage = nullptr) {
        Fill(x - radius, y - radius, x + radius, y + radius, color, [=](double sampleX, double sampleY) {
            return (sampleX - x) * (sampleX - x) + (sampleY - y) * (sampleY - y) < radius * radius;
        }, coverage);
    }

    // Smoke of this color over everything, which hides this share of what is behind it.
    void AddSmoke(const Color& color, double amount) {
        for (std::size_t pixel = 0; pixel < colors_.size(); ++pixel) {
            for (std::size_t channel = 0; channel < color.size(); ++channel) {
                colors_[pixel][channel] += (color[channel] - colors_[pixel][channel]) * amount;
            }
            through_[pixel] *= 1 - amount;
        }
    }

    Picture Shown() const {
        constexpr double kWhite = 255.0;
        Picture picture;
        picture.width = width_;
        picture.height = height_;
        picture.bytes.resize(colors_.size() * Picture::kChannels);
        for (std::size_t pixel = 0; pixel < colors_.size(); ++pixel) {
            for (std::size_t channel = 0; channel < colors_[pixel].size(); ++channel) {
                picture.bytes[pixel * Picture::kChannels + channel] =
                    static_cast<unsigned char>(std::lround(std::clamp(colors_[pixel][channel], 0.0, 1.0) * kWhite));
            }
            picture.bytes[pixel * Picture::kChannels + Picture::kChannels - 1] =
                static_cast<unsigned char>(std::lround(through_[pixel] * kWhite));
        }
        return picture;
    }

private:
    int width_;
    int height_;
    std::vector<Color> colors_;
    std::vector<double> through_; // Share of the light that smoke lets through.
};

} // namespace bloom_test
