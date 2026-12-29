#include "places.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>

#include "little_endian.h"

namespace cse::botbrain {

namespace {

constexpr char PlaceMagic[8] = { 'B', 'B', 'P', 'L', 'A', 'C', 'E', 'S' };
// Header field offsets.
constexpr std::size_t VersionOffset = 8;
constexpr std::size_t MapCrcOffset = 12;
constexpr std::size_t CellCountOffset = 16;
constexpr std::size_t RowsOffset = 20;
constexpr std::size_t BinsOffset = 24;
constexpr std::size_t CellUnitsOffset = 28;
constexpr std::size_t CellHeightOffset = 32;
constexpr std::size_t LowOffset = 36;
constexpr std::size_t SizeOffset = 48;
constexpr std::size_t KnownHeaderBytes = 60;

constexpr double DegreesPerRadian = 57.29577951308232;
constexpr double FullCircle = 360.0;
// As in features.cpp: speeds are shares of this many units a second.
constexpr float SpeedScale = 250.0f;
constexpr float FlagSet = 0.5f;
// A player slower than the first counts as standing, one faster than both together as running.
constexpr float StandingSpeed = 40.0f;
constexpr float RunningSpeed = 60.0f;
// Below this much weight of the cells around it nobody was at a place.
constexpr double LeastWeight = 0.05;
// How far apart two shares of a bin are told apart, for bins of 10 and of 22.5 degrees.
constexpr double TableLevelWidth = 0.004;
constexpr double ShapeLevelWidth = 0.009;
// From a player's origin to the top of its head, standing: cells go by that height, in the trainers' tables too.
constexpr double HeadAbove = 36.0;
// How many cells a grid may reach past the map's box on each side: one that the box's edge cuts, and one to spare.
// Those of the four maps we have reach 52 units past it at most.
constexpr double SpareCells = 2.0;
// The numbers' places after the sectors.
constexpr int AheadInput = 1 + 2 * PlaceSectors;
constexpr int LevelInput = AheadInput + 2;

// The features that tell where the bot stands and looks, and where its route goes.
constexpr int ForwardFeature = SelfOffset;
constexpr int LeftFeature = SelfOffset + 1;
constexpr int SpeedFeature = SelfOffset + SelfSpeedFeature;
constexpr int TerroristFeature = SelfOffset + 10;
constexpr int YawSineFeature = SelfOffset + SelfPitchFeature + 1;
constexpr int YawCosineFeature = YawSineFeature + 1;
constexpr int MapPlaceFeature = SelfOffset + SelfFeatures - 3;
constexpr int EyeRayFeature = GeometryOffset + EyeRayAheadFeature;
constexpr int WaistRayFeature = EyeRayFeature + RayDirections;
constexpr int RouteKnownFeature = IntentOffset + IntentKnownFeature;
constexpr int RouteDistanceFeature = RouteKnownFeature + 1;
constexpr int RouteWayFeature = RouteDistanceFeature + 1;
constexpr int GoalWayFeature = RouteWayFeature + 3;

// The networks of a place's shape see so much of each direction, and have layers of at most so many units.
constexpr std::uint32_t ShapeInputs = 20;
constexpr std::uint32_t MaxShapeWidth = 64;

int Wrapped(int value, int count) {
    const int rest = value % count;
    return rest < 0 ? rest + count : rest;
}

// Shares of a circle's directions, each the same all over its bin.
class Circle {
public:
    // The shares add up to 1; first is where in the circle the first bin begins, in bins.
    Circle(const double *shares, int count, double first) : m_shares(shares), m_count(count), m_first(first) {
        for (int bin = 0; bin < count; bin++) {
            m_before[static_cast<std::size_t>(bin) + 1] = m_before[static_cast<std::size_t>(bin)] + shares[bin];
        }
    }

    // The share between two directions in degrees.
    double Between(double from, double to) const {
        return UpTo(to) - UpTo(from);
    }

private:
    double UpTo(double degrees) const {
        const double place = degrees * m_count / FullCircle - m_first;
        const int bin = static_cast<int>(std::floor(place));
        const int wrapped = Wrapped(bin, m_count);
        const double rounds = static_cast<double>((bin - wrapped) / m_count);
        return m_before[static_cast<std::size_t>(wrapped)] + (place - bin) * m_shares[wrapped]
            + rounds * m_before[static_cast<std::size_t>(m_count)];
    }

    const double *m_shares;
    int m_count;
    double m_first;
    std::array<double, PlaceBins + 1> m_before {};
};
static_assert(RayDirections <= PlaceBins);

// Writes what a circle says around the crosshair, which is at so many degrees of it. kind is 0 for the
// looks and 1 for the sights.
void PutCircle(const Circle &circle, double crosshair, int kind, float *inputs) {
    // Sectors around the crosshair, in degrees to the left: narrow near it, as aim is judged there.
    constexpr double Edges[PlaceSectors + 1] = { -180.0, -120.0, -80.0, -50.0, -30.0, -15.0, -5.0, 5.0, 15.0, 30.0,
        50.0, 80.0, 120.0, 180.0 };
    constexpr double Ahead = 30.0;
    // Keeps the logarithm of a sector where nobody looks finite.
    constexpr double Least = 0.1;
    for (int sector = 0; sector < PlaceSectors; sector++) {
        const double share = circle.Between(crosshair + Edges[sector], crosshair + Edges[sector + 1]);
        const double even = (Edges[sector + 1] - Edges[sector]) / FullCircle;
        inputs[1 + kind * PlaceSectors + sector] = static_cast<float>(std::log(share / even + Least) / 2.0);
    }

    inputs[AheadInput + kind] = static_cast<float>(2.0 * circle.Between(crosshair - Ahead, crosshair + Ahead));
}

// How much of the shares lies in bins that have less than this one, those within width of it in part.
float Level(const double *shares, int count, double here, double width) {
    double below = 0.0;
    for (int bin = 0; bin < count; bin++) {
        below += std::clamp((here - shares[bin]) / width + 0.5, 0.0, 1.0) * shares[bin];
    }

    return static_cast<float>(2.0 * below);
}

float FeatureAt(const Features &features, int index) {
    return features[static_cast<std::size_t>(index)];
}

} // namespace

bool PlaceTable::Load(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, const Vec3 &mapMins,
    const Vec3 &mapMaxs, std::string &error) {
    Clear();
    const auto fail = [this, &error](const char *reason) {
        Clear();
        error = reason;
        return false;
    };
    if (data == nullptr || size < PlaceHeaderBytes || std::memcmp(data, PlaceMagic, sizeof(PlaceMagic)) != 0) {
        return fail("not a file of places");
    }

    if (ReadU32(data + VersionOffset) != PlaceFileVersion || ReadU32(data + RowsOffset) != PlaceTeams * PlaceRows
        || ReadU32(data + BinsOffset) != PlaceBins || ReadU32(data + CellUnitsOffset) != PlaceCellUnits
        || ReadU32(data + CellHeightOffset) != PlaceCellHeight
        || std::any_of(data + KnownHeaderBytes, data + PlaceHeaderBytes, [](std::uint8_t byte) {
               return byte != 0;
           })) {
        return fail("unsupported version of a file of places");
    }

    if (ReadU32(data + MapCrcOffset) != mapCrc) {
        return fail("the places were built for a different build of the map");
    }

    // As features.cpp has them, for the features of the bot's place.
    m_center = (mapMins + mapMaxs) * 0.5f;
    m_half = (mapMaxs - mapMins) * 0.5f;
    // From the middle and the half size, with what they are rounded by: tools/botbrain_places.py knows no more of the
    // box, and both must refuse the same grids.
    const Vec3 least = m_center - m_half;
    const Vec3 most = m_center + m_half;
    const double boxLow[] = { least.x, least.y, least.z };
    const double boxHigh[] = { most.x, most.y, most.z };
    std::uint64_t grid = 1;
    for (std::size_t axis = 0; axis < m_size.size(); axis++) {
        constexpr std::int32_t Farthest = static_cast<std::int32_t>(MaxPlaceGrid);
        const std::int32_t low = static_cast<std::int32_t>(ReadU32(data + LowOffset + axis * sizeof(std::uint32_t)));
        const std::uint32_t steps = ReadU32(data + SizeOffset + axis * sizeof(std::uint32_t));
        if (low < -Farthest || low > Farthest || steps == 0 || steps > MaxPlaceGrid) {
            return fail("the grid of the places is too large");
        }

        const double units = axis == 2 ? PlaceCellHeight : PlaceCellUnits;
        const double raised = axis == 2 ? HeadAbove : 0.0;
        const double spare = SpareCells * units;
        if (low * units < boxLow[axis] + raised - spare
            || (low + static_cast<double>(steps)) * units > boxHigh[axis] + raised + spare) {
            return fail("the grid of the places reaches far outside the map");
        }

        m_low[axis] = low;
        m_size[axis] = static_cast<int>(steps);
        grid *= steps;
    }

    constexpr std::size_t BytesPerCell = sizeof(std::uint32_t) + PlaceCellBytes;
    const std::size_t cellCount = ReadU32(data + CellCountOffset);
    const std::size_t rest = size - PlaceHeaderBytes;
    if (cellCount == 0 || rest % BytesPerCell != 0 || rest / BytesPerCell != cellCount) {
        return fail("the file of places has the wrong size");
    }

    m_cells.resize(cellCount);
    const std::uint8_t *cursor = data + PlaceHeaderBytes;
    for (std::size_t cell = 0; cell < cellCount; cell++) {
        m_cells[cell] = ReadU32(cursor);
        cursor += sizeof(std::uint32_t);
        if (m_cells[cell] >= grid || (cell > 0 && m_cells[cell] <= m_cells[cell - 1])) {
            return fail("the cells of the places are not in order");
        }
    }

    // A byte holds the root of a share, or small shares would be coarse: 255 for the row's largest.
    m_shares.resize(cellCount * PlaceCellBytes);
    for (std::size_t row = 0; row < m_shares.size(); row += PlaceBins) {
        std::uint32_t total = 0;
        for (std::size_t bin = 0; bin < PlaceBins; bin++) {
            total += static_cast<std::uint32_t>(cursor[bin]) * cursor[bin];
        }

        if (total == 0) {
            return fail("a row of the places is empty");
        }

        for (std::size_t bin = 0; bin < PlaceBins; bin++) {
            const std::uint32_t square = static_cast<std::uint32_t>(cursor[bin]) * cursor[bin];
            m_shares[row + bin] = static_cast<float>(square) / static_cast<float>(total);
        }

        cursor += PlaceBins;
    }

    return true;
}

int PlaceTable::CellAt(int x, int y, int z) const {
    if (x < 0 || y < 0 || z < 0 || x >= m_size[0] || y >= m_size[1] || z >= m_size[2]) {
        return -1;
    }

    // Below 2^30 with a grid of MaxPlaceGrid each way.
    const auto place = static_cast<std::uint32_t>((z * m_size[1] + y) * m_size[0] + x);
    const auto found = std::lower_bound(m_cells.begin(), m_cells.end(), place);
    return found != m_cells.end() && *found == place ? static_cast<int>(found - m_cells.begin()) : -1;
}

void PlaceTable::Put(const Features &features, float *inputs) const {
    std::fill(inputs, inputs + PlaceInputs, 0.0f);
    if (!Loaded()) {
        return;
    }

    const auto feature = [&features](int index) {
        return static_cast<double>(FeatureAt(features, index));
    };
    const double x = feature(MapPlaceFeature) * m_half.x + m_center.x;
    const double y = feature(MapPlaceFeature + 1) * m_half.y + m_center.y;
    const double z = feature(MapPlaceFeature + 2) * m_half.z + m_center.z;
    const double yaw = std::atan2(feature(YawSineFeature), feature(YawCosineFeature)) * DegreesPerRadian;
    const double forward = feature(ForwardFeature);
    const double left = feature(LeftFeature);

    // Between the two ways of the world nearest to its own, and between standing and running.
    constexpr int Ways = PlaceGaits - 1;
    constexpr double WayDegrees = FullCircle / Ways;
    const double speed = std::hypot(forward, left) * SpeedScale;
    const double running = std::clamp((speed - StandingSpeed) / RunningSpeed, 0.0, 1.0);
    const double way = (std::atan2(left, forward) * DegreesPerRadian + yaw) / WayDegrees;
    const double wayBelow = std::floor(way);
    const double wayShare = way - wayBelow;
    const int firstWay = 1 + Wrapped(static_cast<int>(wayBelow), Ways);
    const int secondWay = 1 + Wrapped(static_cast<int>(wayBelow) + 1, Ways);

    // Between the middles of the four cells around it, as far as anybody was in them.
    const double east = x / PlaceCellUnits - 0.5;
    const double north = y / PlaceCellUnits - 0.5;
    const double eastBelow = std::floor(east);
    const double northBelow = std::floor(north);
    const int level = static_cast<int>(std::floor((z + HeadAbove) / PlaceCellHeight)) - m_low[2];
    const std::size_t team = FeatureAt(features, TerroristFeature) < FlagSet ? 1 : 0;
    std::array<double, PlaceBins> looks {};
    std::array<double, PlaceBins> sights {};
    double weights = 0.0;
    for (int stepEast = 0; stepEast < 2; stepEast++) {
        for (int stepNorth = 0; stepNorth < 2; stepNorth++) {
            const int cell = CellAt(static_cast<int>(eastBelow) + stepEast - m_low[0],
                static_cast<int>(northBelow) + stepNorth - m_low[1], level);
            if (cell < 0) {
                continue;
            }

            const double eastShare = stepEast == 1 ? east - eastBelow : 1.0 - east + eastBelow;
            const double northShare = stepNorth == 1 ? north - northBelow : 1.0 - north + northBelow;
            const double weight = eastShare * northShare;
            weights += weight;
            const float *rows =
                m_shares.data() + (static_cast<std::size_t>(cell) * PlaceTeams + team) * PlaceRows * PlaceBins;
            const float *first = rows + firstWay * PlaceBins;
            const float *second = rows + secondWay * PlaceBins;
            const float *seen = rows + PlaceGaits * PlaceBins;
            for (std::size_t bin = 0; bin < PlaceBins; bin++) {
                const double run = (1.0 - wayShare) * first[bin] + wayShare * second[bin];
                looks[bin] += weight * ((1.0 - running) * rows[bin] + running * run);
                sights[bin] += weight * seen[bin];
            }
        }
    }

    if (weights <= LeastWeight) {
        return;
    }

    for (std::size_t bin = 0; bin < PlaceBins; bin++) {
        looks[bin] /= weights;
        sights[bin] /= weights;
    }

    inputs[0] = PlaceByTable;
    PutCircle(Circle(looks.data(), PlaceBins, 0.0), yaw, 0, inputs);
    PutCircle(Circle(sights.data(), PlaceBins, 0.0), yaw, 1, inputs);
    // The looks at the crosshair itself, between the middles of the two bins around it.
    const double place = yaw * PlaceBins / FullCircle - 0.5;
    const double below = std::floor(place);
    const auto before = static_cast<std::size_t>(Wrapped(static_cast<int>(below), PlaceBins));
    const std::size_t after = (before + 1) % PlaceBins;
    const double here = looks[before] * (1.0 - (place - below)) + looks[after] * (place - below);
    inputs[LevelInput] = Level(looks.data(), PlaceBins, here, TableLevelWidth);
}

const char *PlaceShape::Read(ValueReader &reader) {
    for (std::array<DenseLayer, Layers> &network : m_layers) {
        std::uint32_t inputs = ShapeInputs;
        for (std::size_t index = 0; index < network.size(); index++) {
            const bool last = index + 1 == network.size();
            if (const char *wrong = ReadLayer(reader, inputs, last ? 1 : 0, MaxShapeWidth, network[index])) {
                return wrong;
            }

            inputs = network[index].outputs;
        }
    }

    return nullptr;
}

void PlaceShape::Put(const Features &features, float *inputs) const {
    constexpr float StepRadians = 0.39269908f;    // a sixteenth of a circle
    constexpr float MostDistance = 2.0f;
    constexpr float DistanceSpread = 20.0f;
    // A way shorter than this, of a vector up to 1 long, points nowhere.
    constexpr float LeastWay = 0.05f;
    const auto feature = [&features](int index) {
        return FeatureAt(features, index);
    };
    const auto logDistance = [&](float distance, float most) {
        return std::log1p(DistanceSpread * std::clamp(distance, 0.0f, most));
    };
    std::array<float, RayDirections> eye {};
    std::array<float, RayDirections> waist {};
    float farthest = 0.0f;
    float mean = 0.0f;
    for (int ray = 0; ray < RayDirections; ray++) {
        const auto at = static_cast<std::size_t>(ray);
        eye[at] = logDistance(feature(EyeRayFeature + ray), MostDistance);
        waist[at] = logDistance(feature(WaistRayFeature + ray), MostDistance);
        farthest = std::max(farthest, eye[at]);
        mean += eye[at] / static_cast<float>(RayDirections);
    }

    // Its own way, the route's next steps and the goal behind them, each with how much it counts.
    struct Way {
        float angle;
        float counts;
    };
    const float running = std::clamp((feature(SpeedFeature) * SpeedScale - StandingSpeed) / RunningSpeed, 0.0f, 1.0f);
    const auto points = [&](int way) {
        return std::hypot(feature(way), feature(way + 1)) > LeastWay;
    };
    const float routed = feature(RouteKnownFeature) > FlagSet && points(RouteWayFeature) ? 1.0f : 0.0f;
    const float aims = points(GoalWayFeature) ? 1.0f : 0.0f;
    const float lead = logDistance(feature(RouteDistanceFeature), 1.0f);
    const Way ways[] = {
        { std::atan2(feature(LeftFeature), feature(ForwardFeature)), running },
        { std::atan2(feature(RouteWayFeature + 1), feature(RouteWayFeature)), routed },
        { std::atan2(feature(GoalWayFeature + 1), feature(GoalWayFeature)), aims },
    };

    std::array<std::array<float, ShapeInputs>, RayDirections> seen {};
    for (int direction = 0; direction < RayDirections; direction++) {
        const auto at = static_cast<std::size_t>(direction);
        std::array<float, ShapeInputs> &values = seen[at];
        std::size_t next = 0;
        constexpr int Beside = 2;
        for (int step = -Beside; step <= Beside; step++) {
            values[next++] = eye[static_cast<std::size_t>(Wrapped(direction + step, RayDirections))];
        }

        values[next++] = waist[at];
        values[next++] = eye[at] - farthest;
        values[next++] = eye[at] - mean;
        for (const Way &way : ways) {
            const float off = static_cast<float>(direction) * StepRadians - way.angle;
            for (const float times : { 1.0f, 2.0f, 4.0f }) {
                values[next++] = std::cos(times * off) * way.counts;
            }
        }

        values[next++] = running;
        values[next++] = routed;
        values[next++] = lead;
    }

    inputs[0] = PlaceByShape;
    for (int kind = 0; kind < Kinds; kind++) {
        std::array<double, RayDirections> shares {};
        for (std::size_t direction = 0; direction < shares.size(); direction++) {
            std::array<float, MaxShapeWidth> first {};
            std::array<float, MaxShapeWidth> second {};
            float *current = first.data();
            float *sums = second.data();
            std::copy(seen[direction].begin(), seen[direction].end(), current);
            const auto &layers = m_layers[static_cast<std::size_t>(kind)];
            for (std::size_t index = 0; index < layers.size(); index++) {
                const DenseLayer &layer = layers[index];
                std::copy(layer.bias.begin(), layer.bias.end(), sums);
                layer.AddInputs(0, layer.inputs, current, sums);
                for (std::size_t unit = 0; index + 1 < layers.size() && unit < layer.outputs; unit++) {
                    sums[unit] = std::max(sums[unit], 0.0f);
                }

                std::swap(current, sums);
            }

            shares[direction] = static_cast<double>(*current);
        }

        const double largest = *std::max_element(shares.begin(), shares.end());
        double total = 0.0;
        for (double &share : shares) {
            share = std::exp(share - largest);
            total += share;
        }

        for (double &share : shares) {
            share /= total;
        }

        // The first direction's bin has the crosshair in its middle.
        PutCircle(Circle(shares.data(), RayDirections, -0.5), 0.0, kind, inputs);
        if (kind == 0) {
            inputs[LevelInput] = Level(shares.data(), RayDirections, shares[0], ShapeLevelWidth);
        }
    }
}

} // namespace cse::botbrain
