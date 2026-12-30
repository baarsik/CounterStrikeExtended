#include "scene.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace occlusion_test {

using smoke_test::Dot;

Brush MakeBox(Vec low, Vec high) {
    Brush brush;
    brush.low = low;
    brush.high = high;
    return brush;
}

Brush MakeCutBox(Vec low, Vec high, Vec normal, Vec place) {
    Brush brush = MakeBox(low, high);
    brush.isCut = true;
    brush.cut.normal = smoke_test::Normalized(normal);
    brush.cut.distance = Dot(brush.cut.normal, place);
    return brush;
}

Hit Solids::Trace(Vec from, Vec direction) const {
    Hit nearest;
    for (std::size_t index = 0; index < brushes.size(); ++index) {
        const Brush& brush = brushes[index];
        double enter = 0.0;
        double leave = nearest.distance;
        Vec normal;
        const auto clip = [&](double start, double speed, double low, double high, Vec axis) {
            if (speed == 0.0) {
                if (start <= low || start >= high) {
                    leave = -1.0;
                }
                return;
            }
            const double first = ((speed > 0.0 ? low : high) - start) / speed;
            const double second = ((speed > 0.0 ? high : low) - start) / speed;
            if (first > enter) {
                enter = first;
                normal = axis * (speed > 0.0 ? -1.0 : 1.0);
            }
            leave = std::min(leave, second);
        };
        clip(from.x, direction.x, brush.low.x, brush.high.x, {1.0, 0.0, 0.0});
        clip(from.y, direction.y, brush.low.y, brush.high.y, {0.0, 1.0, 0.0});
        clip(from.z, direction.z, brush.low.z, brush.high.z, {0.0, 0.0, 1.0});
        if (brush.isCut && enter < leave) {
            const double height = Dot(brush.cut.normal, from) - brush.cut.distance;
            const double speed = Dot(brush.cut.normal, direction);
            if (speed == 0.0) {
                leave = height >= 0.0 ? -1.0 : leave;
            } else if (speed > 0.0) {
                leave = std::min(leave, -height / speed);
            } else if (-height / speed > enter) {
                enter = -height / speed;
                normal = brush.cut.normal;
            }
        }
        if (enter > 0.0 && enter < leave) {
            nearest = {enter, static_cast<int>(index), normal};
        }
    }
    return nearest;
}

bool Solids::IsFree(Vec low, Vec high) const {
    // A cut box counts as a whole one.
    return std::none_of(brushes.begin(), brushes.end(), [&](const Brush& brush) {
        return low.x < brush.high.x && high.x > brush.low.x && low.y < brush.high.y && high.y > brush.low.y &&
            low.z < brush.high.z && high.z > brush.low.z;
    });
}

bool Solids::Sees(Vec from, Vec to) const {
    return Trace(from, to - from).distance >= 1.0;
}

Vec Camera::Direction(double x, double y) const {
    const double across = (x / view.width * 2.0 - 1.0) * view.tanHalfWidth;
    const double down = (y / view.height * 2.0 - 1.0) * view.tanHalfHeight;
    return axes.forward + axes.right * across - axes.up * down;
}

SamplePlace PlaceOf(int sample, int samples) {
    // The usual places of four samples, which Direct3D, Metal and Vulkan share.
    constexpr SamplePlace Four[] = {{0.375, 0.125}, {0.875, 0.375}, {0.125, 0.625}, {0.625, 0.875}};
    return samples == 4 ? Four[sample] : SamplePlace{0.5, 0.5};
}

Camera Look(Vec eye, Vec target, int width, int height, double fieldOfView, int samples) {
    constexpr double UsualShape = 4.0 / 3.0;
    Camera camera;
    camera.eye = eye;
    camera.axes = smoke_test::AxesOf(smoke_test::AnglesTo(eye, target));
    camera.view.width = width;
    camera.view.height = height;
    camera.view.samples = samples;
    camera.view.tanHalfHeight = std::tan(fieldOfView / 2.0 * smoke_test::DegreesToRadians) / UsualShape;
    camera.view.tanHalfWidth = camera.view.tanHalfHeight * width / height;
    return camera;
}

double StoredDepth(double depth) {
    constexpr double NearPlane = 4.0;
    const double stored = FarPlane * (depth - NearPlane) / (depth * (FarPlane - NearPlane));
    const double held = std::clamp(static_cast<double>(static_cast<float>(stored)), 0.0, 1.0);
    return FarPlane * NearPlane / (FarPlane * (1.0 - held) + NearPlane * held);
}

SceneDepth DepthOf(const Solids& solids, const Camera& camera, bool exact) {
    return [&solids, camera, exact](int x, int y, int sample) {
        const SamplePlace place = PlaceOf(sample, camera.view.samples);
        const double depth = solids.Trace(camera.eye, camera.Direction(x + place.x, y + place.y)).distance;
        return exact ? depth : StoredDepth(depth);
    };
}

} // namespace occlusion_test
