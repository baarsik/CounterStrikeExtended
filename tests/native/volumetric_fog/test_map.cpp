#include "test_map.h"

#include <algorithm>

namespace fog_test {
namespace {

constexpr double Outside = 1.0e5; // Beyond every ray.
constexpr double Vec::*const Coordinates[] = {&Vec::x, &Vec::y, &Vec::z};

bool Contains(const Box& box, Vec point) {
    for (const auto axis : Coordinates) {
        if (point.*axis < box.mins.*axis || point.*axis >= box.maxs.*axis) {
            return false;
        }
    }
    return true;
}

Box Moved(const Box& box, Vec by) {
    return {box.mins + by, box.maxs + by};
}

void Store(Vec from, float (&to)[3]) {
    to[0] = static_cast<float>(from.x);
    to[1] = static_cast<float>(from.y);
    to[2] = static_cast<float>(from.z);
}

void AddCrossings(const Box& box, Vec point, Vec direction, std::vector<double>& crossings) {
    for (const auto axis : Coordinates) {
        if (direction.*axis != 0.0) {
            crossings.push_back((box.mins.*axis - point.*axis) / direction.*axis);
            crossings.push_back((box.maxs.*axis - point.*axis) / direction.*axis);
        }
    }
}

} // namespace

void TestMap::Paint(Box box, int contents) {
    parts.push_back({box, false, {}, 0.0, contents, contents});
}

void TestMap::PaintSloped(Box box, Vec normal, double distance, int front, int back) {
    parts.push_back({box, true, normal, distance, front, back});
}

void TestMap::AddBrush(Box box, Vec origin) {
    brushes.push_back({box, origin});
}

int TestMap::Split(cse::volfog::MapCopy& map, const std::vector<Part>& list, Box region, int outside) const {
    const auto add = [&map](Vec normal, double distance) {
        cse::volfog::MapNode node = {};
        Store(normal, node.normal);
        node.distance = static_cast<float>(distance);
        map.nodes.push_back(node);
        return map.nodes.size() - 1;
    };
    for (auto part = list.rbegin(); part != list.rend(); ++part) {
        bool apart = false;
        for (const auto axis : Coordinates) {
            apart = apart || region.maxs.*axis <= part->box.mins.*axis || region.mins.*axis >= part->box.maxs.*axis;
        }
        if (apart) {
            continue;
        }
        for (const auto axis : Coordinates) {
            for (const double face : {part->box.mins.*axis, part->box.maxs.*axis}) {
                if (face <= region.mins.*axis || face >= region.maxs.*axis) {
                    continue;
                }
                // Planes of a map can look either way.
                const bool turned = map.nodes.size() % 2 == 1;
                Vec normal;
                normal.*axis = turned ? -1.0 : 1.0;
                const std::size_t node = add(normal, turned ? -face : face);
                Box high = region;
                Box low = region;
                high.mins.*axis = face;
                low.maxs.*axis = face;
                const int highChild = Split(map, list, high, outside);
                const int lowChild = Split(map, list, low, outside);
                map.nodes[node].children[turned ? 1 : 0] = highChild;
                map.nodes[node].children[turned ? 0 : 1] = lowChild;
                return static_cast<int>(node);
            }
        }
        if (!part->sloped) {
            return part->front;
        }
        const std::size_t node = add(part->normal, part->distance);
        map.nodes[node].children[0] = part->front;
        map.nodes[node].children[1] = part->back;
        return static_cast<int>(node);
    }
    return outside;
}

cse::volfog::MapCopy TestMap::Copy(Box open) const {
    const Box everything = {{-Outside, -Outside, -Outside}, {Outside, Outside, Outside}};
    cse::volfog::MapCopy map;
    for (const Brush& brush : brushes) {
        cse::volfog::BrushEntity entity = {};
        const std::vector<Part> list = {
            {brush.box, false, {}, 0.0, cse::volfog::SolidContents, cse::volfog::SolidContents}};
        entity.headNode = Split(map, list, everything, OpenContents);
        Store(brush.origin, entity.origin);
        Store(brush.box.mins, entity.mins);
        Store(brush.box.maxs, entity.maxs);
        map.brushes.push_back(entity);
    }
    map.headNode = Split(map, parts, everything, cse::volfog::SolidContents);
    Store(open.mins, map.mins);
    Store(open.maxs, map.maxs);
    return map;
}

int TestMap::ContentsAt(Vec point) const {
    int contents = cse::volfog::SolidContents;
    for (const Part& part : parts) {
        if (Contains(part.box, point)) {
            contents = !part.sloped || Dot(part.normal, point) >= part.distance ? part.front : part.back;
        }
    }
    return contents;
}

bool TestMap::IsWall(Vec point) const {
    for (const Brush& brush : brushes) {
        if (Contains(Moved(brush.box, brush.origin), point)) {
            return true;
        }
    }
    return ContentsAt(point) == cse::volfog::SolidContents;
}

bool TestMap::SeesSky(Vec point, Vec direction, bool withBrushes) const {
    std::vector<double> crossings = {0.0, Outside};
    for (const Part& part : parts) {
        AddCrossings(part.box, point, direction, crossings);
        if (part.sloped && Dot(part.normal, direction) != 0.0) {
            crossings.push_back((part.distance - Dot(part.normal, point)) / Dot(part.normal, direction));
        }
    }
    if (withBrushes) {
        for (const Brush& brush : brushes) {
            AddCrossings(Moved(brush.box, brush.origin), point, direction, crossings);
        }
    }
    std::sort(crossings.begin(), crossings.end());
    for (std::size_t index = 1; index < crossings.size(); ++index) {
        const double middle = (crossings[index - 1] + crossings[index]) / 2.0;
        if (crossings[index - 1] < 0.0 || crossings[index] <= crossings[index - 1]) {
            continue;
        }
        const Vec place = point + direction * middle;
        if (withBrushes ? IsWall(place) : ContentsAt(place) == cse::volfog::SolidContents) {
            return false;
        }
        if (ContentsAt(place) == cse::volfog::SkyContents) {
            return true;
        }
    }
    return false;
}

} // namespace fog_test
