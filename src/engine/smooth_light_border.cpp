#include "smooth_light_border.h"

#include "gl_model.h"
#include "glquake.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace cse {
namespace smoothlight {
namespace {

constexpr int LuxelSpacing = 16; // Units between two luxels.
constexpr int NoStyle = 255;
constexpr int Axes = 2; // Of a texture.
constexpr float SameAxis = 1e-4f; // Texels for each unit.
constexpr float SamePlace = 0.03f; // Luxels.
constexpr float FarthestShift = 1e5f; // Luxels. Only a damaged map has more.

// The game's own maps need at most 17 sources for a surface and 20000 for a map.
constexpr std::size_t MostSources = 60000;
constexpr std::size_t MostStyles = 60000;
constexpr std::size_t MostNeighbors = 64; // Of one surface.
constexpr std::ptrdiff_t MostCornerUsers = 256;

struct Grid {
    int first[Axes]; // Luxel.
    int size[Axes];
};

// A surface that shares corners with another one. Two shared corners make an edge.
struct Neighbor {
    int surface;
    int corners;
};

Grid GridOf(const msurface_t& surface) {
    Grid grid;
    for (int axis = 0; axis < Axes; ++axis) {
        grid.first[axis] = surface.texturemins[axis] / LuxelSpacing;
        grid.size[axis] = surface.extents[axis] / LuxelSpacing + 1;
    }
    return grid;
}

bool HasLight(const msurface_t& surface) {
    const bool special = (surface.flags & SURF_DRAWTILED) && (surface.texinfo->flags & TEX_SPECIAL);
    return surface.samples && surface.styles[0] != NoStyle && !special
        && !(surface.flags & (SURF_DRAWSKY | SURF_DRAWTURB));
}

bool InOnePlane(const msurface_t& first, const msurface_t& second) {
    return first.plane == second.plane && ((first.flags ^ second.flags) & SURF_PLANEBACK) == 0;
}

int FirstCorner(const model_t& map, int surfaceEdge) {
    const int edge = map.surfedges[surfaceEdge];
    return edge >= 0 ? map.edges[edge].v[0] : map.edges[-edge].v[1];
}

// 1 if both texture axes are the same, -1 if they are opposite, and 0 otherwise.
int Direction(const float* first, const float* second) {
    float same = 0.0f;
    float opposite = 0.0f;
    for (int index = 0; index < 3; ++index) {
        same = (std::max)(same, std::abs(first[index] - second[index]));
        opposite = (std::max)(opposite, std::abs(first[index] + second[index]));
    }
    if (same <= SameAxis) {
        return 1;
    }
    return opposite <= SameAxis ? -1 : 0;
}

// Finds where the luxels of a surface and its border lie in the light of another surface in its plane. Returns false if
// their grids differ or the other surface has none of them.
bool FindSource(const msurface_t& surface, const msurface_t& other, BorderSource& source) {
    const Grid grid = GridOf(surface);
    const Grid otherGrid = GridOf(other);
    const int strides[Axes] = {1, otherGrid.size[0]};
    int steps[Axes];
    int least[Axes];
    int most[Axes];
    source.firstLuxel = 0;
    for (int axis = 0; axis < Axes; ++axis) {
        const float* row = surface.texinfo->vecs[axis];
        int otherAxis = axis;
        int direction = Direction(row, other.texinfo->vecs[axis]);
        if (direction == 0) {
            // The texture can be turned by a quarter.
            otherAxis = 1 - axis;
            direction = Direction(row, other.texinfo->vecs[otherAxis]);
        }
        if (direction == 0) {
            return false;
        }
        const float shift = (other.texinfo->vecs[otherAxis][3] - direction * row[3]) / LuxelSpacing;
        const float wholeShift = std::round(shift);
        // Written so that a shift that is not a number is no match.
        if (!(std::abs(shift) < FarthestShift && std::abs(shift - wholeShift) <= SamePlace)) {
            return false;
        }
        const int start = direction * grid.first[axis] + static_cast<int>(wholeShift) - otherGrid.first[otherAxis];
        const int last = otherGrid.size[otherAxis] - 1;
        least[axis] = (std::max)(-1, direction > 0 ? -start : start - last);
        most[axis] = (std::min)(grid.size[axis], direction > 0 ? last - start : start);
        if (least[axis] > most[axis]) {
            return false;
        }
        steps[axis] = direction * strides[otherAxis];
        source.firstLuxel += start * strides[otherAxis];
    }
    source.columnStep = static_cast<short>(steps[0]);
    source.rowStep = static_cast<short>(steps[1]);
    source.left = static_cast<short>(least[0]);
    source.right = static_cast<short>(most[0]);
    source.top = static_cast<short>(least[1]);
    source.bottom = static_cast<short>(most[1]);
    return true;
}

// The lit surfaces at each corner of a map.
class CornerUsers {
public:
    explicit CornerUsers(const model_t& map) : firstUser(static_cast<std::size_t>(map.numvertexes) + 1) {
        for (int index = 0; index < map.numsurfaces; ++index) {
            const msurface_t& surface = map.surfaces[index];
            for (int side = 0; HasLight(surface) && side < surface.numedges; ++side) {
                ++firstUser[FirstCorner(map, surface.firstedge + side)];
            }
        }
        int sum = 0;
        for (int& first : firstUser) {
            sum += first;
            first = sum;
        }
        users.resize(static_cast<std::size_t>(sum));
        // Each list is filled from its end, which leaves its start in firstUser.
        for (int index = map.numsurfaces - 1; index >= 0; --index) {
            const msurface_t& surface = map.surfaces[index];
            for (int side = 0; HasLight(surface) && side < surface.numedges; ++side) {
                users[--firstUser[FirstCorner(map, surface.firstedge + side)]] = index;
            }
        }
    }

    const int* begin(int corner) const {
        return users.data() + firstUser[corner];
    }

    const int* end(int corner) const {
        const int* first = begin(corner);
        return first + (std::min)(MostCornerUsers, users.data() + firstUser[corner + 1] - first);
    }

private:
    std::vector<int> firstUser;
    std::vector<int> users;
};

class BorderFinder {
public:
    BorderFinder(const model_t& map, Borders& borders) : map(map), users(map), borders(borders) {
    }

    // The surfaces from first up to end belong to one model.
    void AddSurface(int index, int first, int end) {
        const msurface_t& surface = map.surfaces[index];
        FindNeighbors(index, first, end);
        const Grid grid = GridOf(surface);
        found.assign(static_cast<std::size_t>(grid.size[0] + 2) * (grid.size[1] + 2), false);
        const std::size_t firstStyle = borders.styles.size();
        for (const Neighbor& neighbor : neighbors) {
            const msurface_t& other = map.surfaces[neighbor.surface];
            BorderSource source;
            source.surface = neighbor.surface;
            if (FindSource(surface, other, source) && AddsLuxels(source, grid)) {
                borders.sources.push_back(source);
                AddStyles(index, other, firstStyle);
            }
        }
    }

    bool IsFull() const {
        return borders.sources.size() + MostNeighbors > MostSources
            || borders.styles.size() + MostNeighbors * MAXLIGHTMAPS > MostStyles;
    }

private:
    // Those that share an edge come first.
    void FindNeighbors(int index, int first, int end) {
        const msurface_t& surface = map.surfaces[index];
        neighbors.clear();
        for (int side = 0; side < surface.numedges; ++side) {
            const int corner = FirstCorner(map, surface.firstedge + side);
            for (const int* user = users.begin(corner); user != users.end(corner); ++user) {
                if (*user == index || *user < first || *user >= end || !InOnePlane(surface, map.surfaces[*user])) {
                    continue;
                }
                const auto known = std::find_if(neighbors.begin(), neighbors.end(),
                    [user](const Neighbor& neighbor) { return neighbor.surface == *user; });
                if (known != neighbors.end()) {
                    ++known->corners;
                } else if (neighbors.size() < MostNeighbors) {
                    neighbors.push_back({*user, 1});
                }
            }
        }
        std::stable_partition(neighbors.begin(), neighbors.end(),
            [](const Neighbor& neighbor) { return neighbor.corners > 1; });
    }

    // Marks the luxels of the border that a source has and tells whether one of them is new.
    bool AddsLuxels(const BorderSource& source, const Grid& grid) {
        const int stride = grid.size[0] + 2;
        bool added = false;
        for (int y = source.top; y <= source.bottom; ++y) {
            for (int x = source.left; x <= source.right; ++x) {
                const bool inside = x >= 0 && x < grid.size[0] && y >= 0 && y < grid.size[1];
                const std::size_t luxel = static_cast<std::size_t>(y + 1) * stride + x + 1;
                if (!inside && !found[luxel]) {
                    found[luxel] = true;
                    added = true;
                }
            }
        }
        return added;
    }

    // Styles from firstStyle on belong to the same surface.
    void AddStyles(int index, const msurface_t& neighbor, std::size_t firstStyle) {
        const byte* own = map.surfaces[index].styles;
        const byte* ownEnd = std::find(own, own + MAXLIGHTMAPS, NoStyle);
        std::vector<BorderStyle>& styles = borders.styles;
        for (int number = 0; number < MAXLIGHTMAPS && neighbor.styles[number] != NoStyle; ++number) {
            const byte style = neighbor.styles[number];
            const bool isOwn = std::find(own, ownEnd, style) != ownEnd;
            const bool isKnown = std::any_of(styles.begin() + static_cast<std::ptrdiff_t>(firstStyle), styles.end(),
                [style](const BorderStyle& known) { return known.style == style; });
            if (!isOwn && !isKnown) {
                styles.push_back({index, style});
            }
        }
    }

    const model_t& map;
    CornerUsers users;
    Borders& borders;
    std::vector<Neighbor> neighbors;
    std::vector<bool> found; // Of the surface and its border.
};

} // namespace

Borders FindBorders(const model_t& map) {
    Borders borders;
    BorderFinder finder(map, borders);
    borders.firstSource.reserve(static_cast<std::size_t>(map.numsurfaces) + 1);
    // The models follow each other in the list of surfaces.
    int model = 0;
    for (int index = 0; index < map.numsurfaces; ++index) {
        borders.firstSource.push_back(static_cast<int>(borders.sources.size()));
        while (model < map.numsubmodels
            && index >= map.submodels[model].firstface + map.submodels[model].numfaces) {
            ++model;
        }
        if (model == map.numsubmodels || !HasLight(map.surfaces[index]) || finder.IsFull()) {
            continue;
        }
        const int first = map.submodels[model].firstface;
        if (index >= first) {
            finder.AddSurface(index, first, first + map.submodels[model].numfaces);
        }
    }
    borders.firstSource.push_back(static_cast<int>(borders.sources.size()));
    borders.sources.shrink_to_fit();
    borders.styles.shrink_to_fit();
    return borders;
}

} // namespace smoothlight
} // namespace cse
