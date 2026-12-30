#include "smooth_light_border.h"

#include "gl_model.h"
#include "glquake.h"
#include "smooth_light_page.h"

#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <utility>

namespace cse {
namespace smoothlight {
namespace {

constexpr int LuxelSpacing = 16; // Units between two luxels.
constexpr int NoStyle = 255;
constexpr int Axes = 2; // Of a texture.
constexpr int NoSurface = -1;
constexpr float SameAxis = 1e-4f; // Texels for each unit.
constexpr float SamePlace = 0.03f; // Luxels.
constexpr float FarthestShift = 1e5f; // Luxels. Only a damaged map has more.

// Two surfaces that meet both hold the luxels at their edge. If their light differs there by more than this, in steps
// of the stored light, it is really different, as between a lamp and the ceiling around it. Taking light from the other
// surface would then give a halo that ends in a line at the next piece. With less than 24, more of the game's own walls
// show where their pieces meet; with more, few edges gain and the lines that a halo ends in come back.
constexpr int LargestDifference = 24;
constexpr int ComparedLuxels = 2; // An edge between two luxels has both on either side.

// These keep the memory and the time within bounds. The game's own maps need less than a third of each.
constexpr int MostSurfaces = USHRT_MAX;
constexpr int MostEdges = 96; // Of one surface.
constexpr std::size_t MostCorners = 300000; // Of all surfaces.
constexpr std::size_t MostNeighbors = 64; // Of one surface.
constexpr std::size_t MostRuns = 90000;
constexpr std::size_t MostRequests = 300000;
constexpr std::size_t MostStyles = 30000;
constexpr int MostSteps = 4000000; // Of the search.

// A surface as the search needs it. One without corners takes no part.
struct Face {
    long long plane = 0; // With its side and the model. Only surfaces with the same can continue each other.
    int firstCorner = 0;
    int corners = 0;
    int first[Axes] = {}; // Luxel.
    int size[Axes] = {};  // In luxels.
};

// Where the light of a luxel lies.
struct LuxelPlace {
    int surface = NoSurface;
    int luxel = 0;
};

struct Candidate {
    LuxelPlace luxel;
    LuxelPlace beside;  // The luxel at the edge, also in the neighbor.
    int difference = 0; // Between the light of the two surfaces beside it.
};

// A place in the border of a surface that a neighbor does not have, but perhaps knows from its own border.
struct Request {
    int surface;
    int neighbor;
    std::uint16_t place;
    std::uint16_t neighborPlace;
};

int PlaceInBorder(int x, int y, int width) {
    return (y + 1) * (width + 2) + x + 1;
}

// From a place in the border into the surface, along one axis.
int StepInto(int place, int size) {
    return place < 0 ? 1 : place == size ? -1 : 0;
}

bool HasLight(const msurface_t& surface) {
    const bool special = (surface.flags & SURF_DRAWTILED) && (surface.texinfo->flags & TEX_SPECIAL);
    return surface.samples && surface.styles[0] != NoStyle && !special
        && !(surface.flags & (SURF_DRAWSKY | SURF_DRAWTURB));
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

// MAXLIGHTMAPS if the surface does not have the style.
int FindStyle(const msurface_t& surface, byte style) {
    int number = 0;
    while (number < MAXLIGHTMAPS && surface.styles[number] != style) {
        // What comes after the end of the list says nothing.
        number = surface.styles[number] == NoStyle ? MAXLIGHTMAPS : number + 1;
    }
    return number;
}

// Where the luxels of a surface lie in a neighbor with the same grid.
struct GridChange {
    int otherAxis[Axes]; // Never the same one twice.
    int direction[Axes];
    int start[Axes];
    int otherSize[Axes];
    // The luxels of the surface and its border that the neighbor has too.
    int least[Axes];
    int most[Axes];

    bool Has(int x, int y) const {
        return x >= least[0] && x <= most[0] && y >= least[1] && y <= most[1];
    }

    std::pair<int, int> OtherLuxel(int x, int y) const {
        int other[Axes];
        other[otherAxis[0]] = start[0] + direction[0] * x;
        other[otherAxis[1]] = start[1] + direction[1] * y;
        return {other[0], other[1]};
    }

    // Only for a luxel that the neighbor has.
    int LuxelAt(int x, int y) const {
        const auto [otherX, otherY] = OtherLuxel(x, y);
        return otherY * otherSize[0] + otherX;
    }
};

// Which luxel of a run lies at a place, or -1.
int NumberInRun(const BorderRun& run, int place) {
    const int distance = place - run.firstPlace;
    if (distance < 0 || distance > (run.count - 1) * run.placeStep) {
        return -1;
    }
    if (distance == 0) {
        return 0;
    }
    return distance % run.placeStep == 0 ? distance / run.placeStep : -1;
}

// Makes the last run longer if it belongs to the same surface and goes on there.
void AddToRuns(std::vector<BorderRun>& runs, std::size_t firstOfSurface, int place, LuxelPlace luxel, int stride) {
    if (runs.size() > firstOfSurface && runs.back().surface == luxel.surface) {
        BorderRun& run = runs.back();
        const int last = run.count - 1;
        const int placeStep = place - run.firstPlace - last * run.placeStep;
        const int luxelStep = luxel.luxel - run.firstLuxel - last * run.luxelStep;
        const bool goesOn = last == 0 ? placeStep == 1 || placeStep == stride
            : placeStep == run.placeStep && luxelStep == run.luxelStep;
        if (goesOn) {
            run.placeStep = static_cast<short>(placeStep);
            run.luxelStep = static_cast<short>(luxelStep);
            ++run.count;
            return;
        }
    }
    if (runs.size() < MostRuns) {
        runs.push_back({luxel.surface, luxel.luxel, static_cast<std::uint16_t>(place), 1, 0, 0});
    }
}

class BorderFinder {
public:
    explicit BorderFinder(const model_t& map) : map(map), faces((std::min)(map.numsurfaces, MostSurfaces)) {
        FindFaces();
        FindUsers();
    }

    Borders Find() {
        const int count = static_cast<int>(faces.size());
        // Vectors that grow would need more memory for a moment.
        direct.firstRun.reserve(faces.size() + 1);
        direct.runs.reserve(MostRuns);
        requests.reserve(MostRequests);
        for (int index = 0; index < count; ++index) {
            direct.firstRun.push_back(static_cast<int>(direct.runs.size()));
            if (steps < MostSteps) {
                AddDirect(index);
            }
        }
        direct.firstRun.push_back(static_cast<int>(direct.runs.size()));

        Borders borders;
        borders.firstRun.reserve(faces.size() + 1);
        borders.runs.reserve((std::min)(direct.runs.size() + requests.size(), MostRuns));
        auto request = requests.cbegin();
        for (int index = 0; index < count; ++index) {
            const std::size_t first = borders.runs.size();
            borders.firstRun.push_back(static_cast<int>(first));
            for (int run = direct.firstRun[index]; run < direct.firstRun[index + 1] && borders.runs.size() < MostRuns;
                 ++run) {
                borders.runs.push_back(direct.runs[run]);
            }
            const std::size_t firstNew = borders.runs.size();
            for (; request != requests.cend() && request->surface == index; ++request) {
                AddRequested(*request, firstNew, borders.runs);
            }
            AddStyles(index, first, borders);
        }
        borders.firstRun.push_back(static_cast<int>(borders.runs.size()));
        borders.runs.shrink_to_fit();
        borders.styles.shrink_to_fit();
        return borders;
    }

private:
    void FindFaces() {
        corners.reserve(MostCorners);
        for (int model = 0; model < map.numsubmodels; ++model) {
            const dmodel_t& range = map.submodels[model];
            // The models of a damaged map can share their surfaces.
            for (int number = 0; number < range.numfaces && steps < MostSteps; ++number, ++steps) {
                const int index = range.firstface + number;
                if (index >= 0 && index < static_cast<int>(faces.size()) && faces[index].corners == 0) {
                    AddFace(index, model);
                }
            }
        }
    }

    void AddFace(int index, int model) {
        const msurface_t& surface = map.surfaces[index];
        const int width = surface.extents[0] / LuxelSpacing + 1;
        const int height = surface.extents[1] / LuxelSpacing + 1;
        if (!HasLight(surface) || width * height > MostLuxels || surface.numedges > MostEdges
            || corners.size() + MostEdges > MostCorners) {
            return;
        }
        Face& face = faces[index];
        face.firstCorner = static_cast<int>(corners.size());
        for (int side = 0; side < surface.numedges; ++side) {
            const int corner = CornerOf(surface.firstedge + side);
            if (corner >= 0) {
                corners.push_back(corner);
            }
        }
        face.corners = static_cast<int>(corners.size()) - face.firstCorner;
        const long long plane = surface.plane - map.planes;
        const int side = (surface.flags & SURF_PLANEBACK) != 0 ? 1 : 0;
        face.plane = (model * static_cast<long long>(map.numplanes) + plane) * 2 + side;
        face.size[0] = width;
        face.size[1] = height;
        for (int axis = 0; axis < Axes; ++axis) {
            face.first[axis] = surface.texturemins[axis] / LuxelSpacing;
        }
    }

    // Where a side of a surface starts, or -1 if the map does not have it.
    int CornerOf(int surfaceEdge) const {
        if (surfaceEdge < 0 || surfaceEdge >= map.numsurfedges) {
            return -1;
        }
        const int edge = map.surfedges[surfaceEdge];
        if (edge <= -map.numedges || edge >= map.numedges) {
            return -1;
        }
        const int corner = edge >= 0 ? map.edges[edge].v[0] : map.edges[-edge].v[1];
        return corner < map.numvertexes ? corner : -1;
    }

    // Lists the surfaces at each corner.
    void FindUsers() {
        const int mostCorner = corners.empty() ? 0 : *std::max_element(corners.begin(), corners.end());
        firstUser.assign(static_cast<std::size_t>(mostCorner) + 2, 0);
        for (const int corner : corners) {
            ++firstUser[corner];
        }
        int sum = 0;
        for (int& first : firstUser) {
            sum += first;
            first = sum;
        }
        users.resize(corners.size());
        // Each list is filled from its end, which leaves its start in firstUser.
        for (int index = static_cast<int>(faces.size()) - 1; index >= 0; --index) {
            for (int number = 0; number < faces[index].corners; ++number) {
                users[--firstUser[corners[faces[index].firstCorner + number]]] = index;
            }
        }
    }

    // Finds the luxels that the neighbors of a surface have themselves.
    void AddDirect(int index) {
        const Face& face = faces[index];
        FindNeighbors(index);
        if (neighbors.empty()) {
            return;
        }
        const int width = face.size[0];
        const int height = face.size[1];
        border.assign(static_cast<std::size_t>(width + 2) * (height + 2), {});
        const std::ptrdiff_t firstRequest = static_cast<std::ptrdiff_t>(requests.size());
        for (const int neighbor : neighbors) {
            GridChange change;
            if (FindGridChange(index, neighbor, change)) {
                AddLuxels(index, neighbor, change);
            }
        }
        const auto isAnswered = [this](const Request& request) {
            return border[request.place].luxel.surface != NoSurface;
        };
        requests.erase(std::remove_if(requests.begin() + firstRequest, requests.end(), isAnswered), requests.end());

        const std::size_t firstRun = direct.runs.size();
        const auto add = [&](int x, int y) {
            const int place = PlaceInBorder(x, y, width);
            if (border[place].luxel.surface != NoSurface) {
                AddToRuns(direct.runs, firstRun, place, border[place].luxel, width + 2);
            }
        };
        for (const int y : {-1, height}) {
            for (int x = -1; x <= width; ++x) {
                add(x, y);
            }
        }
        for (const int x : {-1, width}) {
            for (int y = 0; y < height; ++y) {
                add(x, y);
            }
        }
    }

    void FindNeighbors(int index) {
        const Face& face = faces[index];
        neighbors.clear();
        for (int number = 0; number < face.corners; ++number) {
            const int corner = corners[face.firstCorner + number];
            for (int user = firstUser[corner]; user < firstUser[corner + 1] && steps < MostSteps; ++user, ++steps) {
                const int other = users[user];
                if (faces[other].plane == face.plane && other != index && neighbors.size() < MostNeighbors
                    && std::find(neighbors.begin(), neighbors.end(), other) == neighbors.end()) {
                    neighbors.push_back(other);
                }
            }
        }
    }

    // Returns false if the grids differ or the neighbor has none of the luxels.
    bool FindGridChange(int index, int neighbor, GridChange& change) const {
        const Face& face = faces[index];
        const Face& other = faces[neighbor];
        const auto& rows = map.surfaces[index].texinfo->vecs;
        const auto& otherRows = map.surfaces[neighbor].texinfo->vecs;
        const bool isTurned = Direction(rows[0], otherRows[0]) == 0; // By a quarter.
        for (int axis = 0; axis < Axes; ++axis) {
            const int otherAxis = isTurned ? 1 - axis : axis;
            const int direction = Direction(rows[axis], otherRows[otherAxis]);
            const float shift = (otherRows[otherAxis][3] - direction * rows[axis][3]) / LuxelSpacing;
            const float wholeShift = std::round(shift);
            // Written so that a shift that is not a number is no match.
            if (direction == 0 || !(std::abs(shift) < FarthestShift && std::abs(shift - wholeShift) <= SamePlace)) {
                return false;
            }
            const int start = direction * face.first[axis] + static_cast<int>(wholeShift) - other.first[otherAxis];
            const int last = other.size[otherAxis] - 1;
            change.otherAxis[axis] = otherAxis;
            change.direction[axis] = direction;
            change.start[axis] = start;
            change.otherSize[axis] = other.size[axis];
            change.least[axis] = (std::max)(-1, direction > 0 ? -start : start - last);
            change.most[axis] = (std::min)(face.size[axis], direction > 0 ? last - start : start);
            if (change.least[axis] > change.most[axis]) {
                return false;
            }
        }
        return true;
    }

    // Goes through the sides and corners of the border where the neighbor has the luxel beside them. The steps lead
    // into the surface.
    void AddLuxels(int index, int neighbor, const GridChange& change) {
        const Face& face = faces[index];
        const auto rangeOf = [&](int axis, int step) {
            const int last = face.size[axis] - 1;
            if (step == 0) {
                return std::pair((std::max)(change.least[axis], 0), (std::min)(change.most[axis], last));
            }
            const int place = step > 0 ? -1 : last + 1;
            const bool isShared = place + step >= change.least[axis] && place + step <= change.most[axis];
            return std::pair(place, isShared ? place : place - 1);
        };
        for (const int stepY : {1, 0, -1}) {
            const auto [top, bottom] = rangeOf(1, stepY);
            for (const int stepX : {1, 0, -1}) {
                if (stepX == 0 && stepY == 0) {
                    continue;
                }
                const auto [left, right] = rangeOf(0, stepX);
                for (int y = top; y <= bottom; ++y) {
                    for (int x = left; x <= right; ++x) {
                        AddLuxel(index, neighbor, change, x, y);
                    }
                }
            }
        }
    }

    void AddLuxel(int index, int neighbor, const GridChange& change, int x, int y) {
        ++steps;
        const int place = PlaceInBorder(x, y, faces[index].size[0]);
        Candidate& best = border[place];
        if (change.Has(x, y)) {
            const int besideX = x + StepInto(x, faces[index].size[0]);
            const int besideY = y + StepInto(y, faces[index].size[1]);
            const Candidate candidate = {{neighbor, change.LuxelAt(x, y)},
                {neighbor, change.LuxelAt(besideX, besideY)}, DifferenceBeside(index, neighbor, change, x, y)};
            if (candidate.difference > LargestDifference) {
                return;
            }
            if (best.luxel.surface != NoSurface) {
                if (LightDifference(candidate.luxel, best.luxel) == 0) {
                    return; // Saves the search for the better one.
                }
                steps += faces[neighbor].corners + faces[best.luxel.surface].corners;
                if (!IsBetter(candidate, best)) {
                    return;
                }
            }
            best = candidate;
        } else if (best.luxel.surface == NoSurface && requests.size() < MostRequests) {
            const auto [otherX, otherY] = change.OtherLuxel(x, y);
            requests.push_back({index, neighbor, static_cast<std::uint16_t>(place),
                static_cast<std::uint16_t>(PlaceInBorder(otherX, otherY, change.otherSize[0]))});
        }
    }

    // Which of two neighbors gives the light for a place in the border. The one that lies across the edge there comes
    // first, as the light on that edge must be the same in both. Another one can agree just as well at the edge and yet
    // have other light behind it. At the end of an edge both can lie there. Then the one with the better light counts,
    // and after that the one that has the place inside, because the map compiler moves a luxel that lies outside its
    // surface, and may so find other light.
    bool IsBetter(const Candidate& first, const Candidate& second) const {
        constexpr float Room = 0.01f; // Square luxels.
        const float farther = DistanceTo(first.beside) - DistanceTo(second.beside);
        if (std::abs(farther) > Room) {
            return farther < 0.0f;
        }
        if (first.difference != second.difference) {
            return first.difference < second.difference;
        }
        return DistanceTo(first.luxel) + Room < DistanceTo(second.luxel);
    }

    // From a luxel to its surface, squared, and 0 inside it.
    float DistanceTo(LuxelPlace luxel) const {
        const Face& face = faces[luxel.surface];
        const auto& rows = map.surfaces[luxel.surface].texinfo->vecs;
        const float at[Axes] = {static_cast<float>(luxel.luxel % face.size[0]),
            static_cast<float>(luxel.luxel / face.size[0])};
        // From the luxel to a corner.
        const auto wayTo = [&](int number, float* way) {
            const float* corner = map.vertexes[corners[face.firstCorner + number]].position;
            for (int axis = 0; axis < Axes; ++axis) {
                const float place = (DotProduct(corner, rows[axis]) + rows[axis][3]) / LuxelSpacing;
                way[axis] = place - face.first[axis] - at[axis];
            }
        };
        float nearest = FLT_MAX;
        bool isLeft = false;
        bool isRight = false;
        float start[Axes];
        wayTo(face.corners - 1, start);
        for (int number = 0; number < face.corners; ++number) {
            float end[Axes];
            wayTo(number, end);
            const float side[Axes] = {end[0] - start[0], end[1] - start[1]};
            const float turn = side[1] * start[0] - side[0] * start[1];
            isLeft = isLeft || turn > 0.0f;
            isRight = isRight || turn < 0.0f;
            const float length = side[0] * side[0] + side[1] * side[1];
            const float along = length > 0.0f ? -(start[0] * side[0] + start[1] * side[1]) / length : 0.0f;
            const float part = (std::min)((std::max)(along, 0.0f), 1.0f);
            const float across = start[0] + part * side[0];
            const float down = start[1] + part * side[1];
            nearest = (std::min)(nearest, across * across + down * down);
            std::copy_n(end, Axes, start);
        }
        return isLeft && isRight ? nearest : 0.0f;
    }

    // How much the light of two surfaces differs in the luxels that both have beside a place in the border.
    int DifferenceBeside(int index, int neighbor, const GridChange& change, int x, int y) const {
        const int width = faces[index].size[0];
        const int height = faces[index].size[1];
        const int stepX = StepInto(x, width);
        const int stepY = StepInto(y, height);
        int difference = 0;
        for (int number = 0; number < ComparedLuxels; ++number) {
            x += stepX;
            y += stepY;
            if (x < 0 || x >= width || y < 0 || y >= height || !change.Has(x, y)) {
                break;
            }
            difference = (std::max)(difference,
                LightDifference({index, y * width + x}, {neighbor, change.LuxelAt(x, y)}));
        }
        return difference;
    }

    // In the worst color, with all light styles added up. A missing style is dark.
    int LightDifference(LuxelPlace first, LuxelPlace second) const {
        const msurface_t& surface = map.surfaces[first.surface];
        const msurface_t& other = map.surfaces[second.surface];
        const int size = faces[first.surface].size[0] * faces[first.surface].size[1];
        const int otherSize = faces[second.surface].size[0] * faces[second.surface].size[1];
        constexpr color24 Dark = {};
        int red = 0;
        int green = 0;
        int blue = 0;
        const auto add = [&](const color24& light, const color24& otherLight) {
            red += std::abs(light.r - otherLight.r);
            green += std::abs(light.g - otherLight.g);
            blue += std::abs(light.b - otherLight.b);
        };
        for (int number = 0; number < MAXLIGHTMAPS && surface.styles[number] != NoStyle; ++number) {
            const int match = FindStyle(other, surface.styles[number]);
            add(surface.samples[number * size + first.luxel],
                match < MAXLIGHTMAPS ? other.samples[match * otherSize + second.luxel] : Dark);
        }
        for (int number = 0; number < MAXLIGHTMAPS && other.styles[number] != NoStyle; ++number) {
            if (FindStyle(surface, other.styles[number]) == MAXLIGHTMAPS) {
                add(other.samples[number * otherSize + second.luxel], Dark);
            }
        }
        return (std::max)({red, green, blue});
    }

    // A neighbor that is thinner than a luxel passes on what the surface behind it has. Then both know the same light
    // around their edge.
    void AddRequested(const Request& request, std::size_t firstNew, std::vector<BorderRun>& runs) const {
        const auto isKnown = [&request](const BorderRun& run) { return NumberInRun(run, request.place) >= 0; };
        const int end = direct.firstRun[request.neighbor + 1];
        for (int index = direct.firstRun[request.neighbor]; index < end; ++index) {
            const BorderRun& run = direct.runs[index];
            const int number = NumberInRun(run, request.neighborPlace);
            if (number < 0) {
                continue;
            }
            const int stride = faces[request.surface].size[0] + 2;
            GridChange change;
            if (run.surface != request.surface
                && std::none_of(runs.begin() + static_cast<std::ptrdiff_t>(firstNew), runs.end(), isKnown)
                && FindGridChange(request.surface, request.neighbor, change)
                && DifferenceBeside(request.surface, request.neighbor, change, request.place % stride - 1,
                       request.place / stride - 1) <= LargestDifference) {
                AddToRuns(runs, firstNew, request.place, {run.surface, run.firstLuxel + number * run.luxelStep},
                    stride);
            }
            return;
        }
    }

    // The styles tell when the light around a surface changes. A surface whose styles do not fit gets no border, as its
    // light would then stay old.
    void AddStyles(int index, std::size_t firstRun, Borders& borders) const {
        std::vector<BorderStyle>& styles = borders.styles;
        const std::size_t firstStyle = styles.size();
        for (std::size_t run = firstRun; run < borders.runs.size(); ++run) {
            const byte* others = map.surfaces[borders.runs[run].surface].styles;
            for (int number = 0; number < MAXLIGHTMAPS && others[number] != NoStyle; ++number) {
                const byte style = others[number];
                const bool isKnown = FindStyle(map.surfaces[index], style) < MAXLIGHTMAPS
                    || std::any_of(styles.begin() + static_cast<std::ptrdiff_t>(firstStyle), styles.end(),
                        [style](const BorderStyle& known) { return known.style == style; });
                if (isKnown) {
                    continue;
                }
                if (styles.size() == MostStyles) {
                    styles.resize(firstStyle);
                    borders.runs.resize(firstRun);
                    return;
                }
                styles.push_back({index, style});
            }
        }
    }

    const model_t& map;
    std::vector<Face> faces; // For each surface.
    std::vector<int> corners; // Of the faces, one after the other.
    std::vector<int> firstUser; // For each corner, and one more for the end.
    std::vector<int> users;
    Borders direct; // Without styles.
    std::vector<Request> requests;
    int steps = 0;
    // Of the surface that is searched.
    std::vector<int> neighbors;
    std::vector<Candidate> border;
};

} // namespace

Borders FindBorders(const model_t& map) {
    return BorderFinder(map).Find();
}

} // namespace smoothlight
} // namespace cse
