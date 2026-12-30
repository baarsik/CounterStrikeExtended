#include "volumetric_fog_bake.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <functional>
#include <iterator>
#include <locale>
#include <map>
#include <sstream>
#include <utility>

namespace cse {
namespace volfog {
namespace {

using Vector = std::array<float, 3>;

constexpr double Pi = 3.14159265358979323846;
constexpr double DegreesToRadians = Pi / 180.0;
constexpr int Axes = 3;
constexpr int Up = 2;

// Entities --------------------------------------------------------------------

using Entity = std::map<std::string, std::string>;

// Splits the entity text of a map into its entities. Text that breaks off ends the list.
class EntityReader {
public:
    explicit EntityReader(std::string_view entities) : text(entities) {
    }

    bool Next(Entity& entity) {
        Token token;
        do {
            if (!ReadToken(token)) {
                return false;
            }
        } while (!token.IsMark('{'));

        entity.clear();
        while (true) {
            Token value;
            if (!ReadToken(token)) {
                return false;
            }
            if (token.IsMark('}')) {
                return true;
            }
            if (!ReadToken(value)) {
                return false;
            }
            if (value.IsMark('}')) {
                return true;
            }
            // Like the engine: spaces after a key do not count, and the last value of a key wins.
            token.text.erase(token.text.find_last_not_of(' ') + 1);
            entity[token.text] = value.text;
        }
    }

private:
    struct Token {
        std::string text;
        bool quoted = false;

        bool IsMark(char mark) const {
            return !quoted && text.size() == 1 && text[0] == mark;
        }
    };

    static bool IsSpace(char character) {
        return static_cast<unsigned char>(character) <= ' ';
    }

    static bool IsBrace(char character) {
        return character == '{' || character == '}';
    }

    void SkipSpaceAndComments() {
        while (position < text.size()) {
            if (IsSpace(text[position])) {
                ++position;
            } else if (text.substr(position, 2) == "//") {
                position = std::min(text.find('\n', position), text.size());
            } else {
                return;
            }
        }
    }

    bool ReadToken(Token& token) {
        SkipSpaceAndComments();
        if (position >= text.size()) {
            return false;
        }
        token.quoted = text[position] == '"';
        if (token.quoted) {
            const std::size_t first = position + 1;
            const std::size_t end = std::min(text.find('"', first), text.size());
            token.text = text.substr(first, end - first);
            position = end + 1;
            return true;
        }
        const std::size_t first = position;
        ++position;
        while (!IsBrace(text[first]) && position < text.size() && !IsSpace(text[position])
            && !IsBrace(text[position])) {
            ++position;
        }
        token.text = text.substr(first, position - first);
        return true;
    }

    std::string_view text;
    std::size_t position = 0;
};

std::string ValueOf(const Entity& entity, const char* key) {
    const auto found = entity.find(key);
    return found == entity.end() ? std::string() : found->second;
}

std::size_t SkipDigits(const std::string& text, std::size_t position) {
    return std::min(text.find_first_not_of("0123456789", position), text.size());
}

std::size_t SkipSign(const std::string& text, std::size_t position) {
    const bool sign = position < text.size() && (text[position] == '+' || text[position] == '-');
    return sign ? position + 1 : position;
}

// Where the number that begins at this place ends, or the place itself if none does.
std::size_t EndOfNumber(const std::string& text, std::size_t first) {
    const std::size_t whole = SkipSign(text, first);
    std::size_t end = SkipDigits(text, whole);
    std::size_t digits = end - whole;
    if (end < text.size() && text[end] == '.') {
        const std::size_t fraction = end + 1;
        end = SkipDigits(text, fraction);
        digits += end - fraction;
    }
    if (digits == 0) {
        return first;
    }
    if (end < text.size() && (text[end] == 'e' || text[end] == 'E')) {
        const std::size_t exponent = SkipSign(text, end + 1);
        const std::size_t exponentEnd = SkipDigits(text, exponent);
        if (exponentEnd > exponent) {
            end = exponentEnd;
        }
    }
    return end;
}

// Reads numbers until there are enough or something else follows. The rest keeps its value.
template <std::size_t Count>
std::size_t ReadNumbers(const std::string& text, double (&numbers)[Count]) {
    std::size_t count = 0;
    std::size_t position = 0;
    while (count < Count) {
        const std::size_t first = std::min(text.find_first_not_of(" \t\r\n\v\f", position), text.size());
        position = EndOfNumber(text, first);
        // The stream gets the number alone: some libraries refuse all of "45deg", others read 45.
        std::istringstream stream(text.substr(first, position - first));
        stream.imbue(std::locale::classic());
        double number = 0.0;
        if (!(stream >> number)) {
            break;
        }
        numbers[count] = number;
        ++count;
    }
    return count;
}

double ReadNumber(const std::string& text) {
    double number[1] = {};
    ReadNumbers(text, number);
    return number[0];
}

// Sun -------------------------------------------------------------------------

// Weaker suns, for example one that only gives a night map its color, throw no visible light into the air.
constexpr double LowestSunBrightness = 15.0;
constexpr double DefaultSunStrength = 200.0;
constexpr double StrengthScale = 255.0;
constexpr double RedWeight = 0.299;
constexpr double GreenWeight = 0.587;
constexpr double BlueWeight = 0.114;
// A brightness of exactly the lowest value can come out a tiny bit smaller.
constexpr double BrightnessTolerance = 1.0e-9;
constexpr double WarmthPerColorShare = 2.0;
// The sine of 180 degrees is not exactly 0.
constexpr double HorizonTolerance = 1.0e-9;
// Values of "angle" that mean straight up and straight down.
constexpr double AngleUp = -1.0;
constexpr double AngleDown = -2.0;

struct LightTravel {
    double x;
    double y;
    double z;
};

LightTravel TravelOf(double yaw, double pitch) {
    const double level = std::cos(pitch * DegreesToRadians);
    return {level * std::cos(yaw * DegreesToRadians), level * std::sin(yaw * DegreesToRadians),
        std::sin(pitch * DegreesToRadians)};
}

// The keys of the map's compiler, where 0 is the same as a missing key.
LightTravel TravelOf(const Entity& light) {
    double angles[3] = {};
    ReadNumbers(ValueOf(light, "angles"), angles);
    double yaw = ReadNumber(ValueOf(light, "angle"));
    double pitch = ReadNumber(ValueOf(light, "pitch"));
    if (pitch == 0.0) {
        pitch = angles[0];
    }
    if (yaw == AngleUp || yaw == AngleDown) {
        return {0.0, 0.0, std::sin(pitch * DegreesToRadians)};
    }
    if (yaw == 0.0) {
        yaw = angles[1];
    }
    return TravelOf(yaw, pitch);
}

struct SunLight {
    double red;
    double green;
    double blue;
    double strength;
};

SunLight LightOf(const Entity& light) {
    double numbers[4] = {0.0, 0.0, 0.0, DefaultSunStrength};
    if (ReadNumbers(ValueOf(light, "_light"), numbers) == 1) {
        numbers[1] = numbers[0];
        numbers[2] = numbers[0];
    }
    for (double& number : numbers) {
        number = std::max(number, 0.0);
    }
    return {numbers[0], numbers[1], numbers[2], numbers[3]};
}

float WarmthOf(const SunLight& light) {
    const double largest = std::max({light.red, light.green, light.blue});
    if (largest <= 0.0) {
        return 0.0f;
    }
    return static_cast<float>(std::clamp(WarmthPerColorShare * (light.red - light.blue) / largest, -1.0, 1.0));
}

double BrightnessOf(const SunLight& light) {
    return (RedWeight * light.red + GreenWeight * light.green + BlueWeight * light.blue) * light.strength
        / StrengthScale;
}

void PointToSun(const LightTravel& travel, Sun& sun) {
    const double length = std::sqrt(travel.x * travel.x + travel.y * travel.y + travel.z * travel.z);
    sun.usable = true;
    sun.direction[0] = static_cast<float>(-travel.x / length);
    sun.direction[1] = static_cast<float>(-travel.y / length);
    sun.direction[2] = static_cast<float>(-travel.z / length);
}

// Tracing ---------------------------------------------------------------------

constexpr float RayLength = 16384.0f;
// The map format stores the corners of a leaf in 16 bits.
constexpr float LargestCoordinate = 32768.0f;
// Larger than the distance of any plane that crosses such a map, and small enough that no product gets infinite.
constexpr float LargestPlaneNumber = 1.0e6f;
constexpr float BrushBoxMargin = 1.0f;

// False for a value that is not a number, too.
bool IsWithin(float value, float limit) {
    return std::fabs(value) <= limit;
}

bool AreWithin(const float (&values)[3], float limit) {
    return IsWithin(values[0], limit) && IsWithin(values[1], limit) && IsWithin(values[2], limit);
}

// Loops would keep a trace from ending.
bool HasLoop(const std::vector<MapNode>& nodes) {
    enum class State : std::uint8_t { New, Open, Done };
    std::vector<State> states(nodes.size(), State::New);
    std::vector<int> path;
    for (std::size_t start = 0; start < nodes.size(); ++start) {
        if (states[start] == State::New) {
            path.push_back(static_cast<int>(start));
        }
        while (!path.empty()) {
            const std::size_t node = static_cast<std::size_t>(path.back());
            if (states[node] != State::New) {
                // Back from the children, or reached a second time on another way.
                states[node] = State::Done;
                path.pop_back();
                continue;
            }
            states[node] = State::Open;
            for (const int child : nodes[node].children) {
                if (child < 0) {
                    continue;
                }
                const State state = states[static_cast<std::size_t>(child)];
                if (state == State::Open) {
                    return true;
                }
                if (state == State::New) {
                    path.push_back(child);
                }
            }
        }
    }
    return false;
}

bool IsSound(const MapCopy& map) {
    const std::size_t count = map.nodes.size();
    const auto exists = [count](int node) {
        return node < 0 || static_cast<std::size_t>(node) < count;
    };
    if (map.headNode < 0 || !exists(map.headNode) || !AreWithin(map.mins, LargestCoordinate)
        || !AreWithin(map.maxs, LargestCoordinate)) {
        return false;
    }
    for (int axis = 0; axis < Axes; ++axis) {
        if (map.mins[axis] >= map.maxs[axis]) {
            return false;
        }
    }
    for (const MapNode& node : map.nodes) {
        if (!exists(node.children[0]) || !exists(node.children[1]) || !AreWithin(node.normal, LargestPlaneNumber)
            || !IsWithin(node.distance, LargestPlaneNumber)) {
            return false;
        }
    }
    for (const BrushEntity& brush : map.brushes) {
        if (!exists(brush.headNode) || !AreWithin(brush.origin, LargestPlaneNumber)
            || !AreWithin(brush.mins, LargestPlaneNumber) || !AreWithin(brush.maxs, LargestPlaneNumber)) {
            return false;
        }
    }
    return !HasLoop(map.nodes);
}

struct Hit {
    int contents; // SolidContents, SkyContents or 0 when the ray meets neither.
    float share;  // Of the ray, up to the hit.
};

struct Stopped : std::exception {};

// The work of all threads together. Ends it by throwing Stopped when it is cancelled or gets too much.
class Effort {
public:
    Effort(const std::atomic<bool>& cancelFlag, std::uint64_t mostSteps) : cancelled(cancelFlag), limit(mostSteps) {
    }

    void CheckCancelled() const {
        if (cancelled.load(std::memory_order_relaxed)) {
            throw Stopped();
        }
    }

    void Add(std::uint64_t steps) {
        CheckCancelled();
        if (used.fetch_add(steps, std::memory_order_relaxed) + steps > limit) {
            throw Stopped();
        }
    }

private:
    const std::atomic<bool>& cancelled;
    const std::uint64_t limit;
    std::atomic<std::uint64_t> used{0};
};

// Answers questions about the map. Every thread has its own.
class Tracer {
public:
    Tracer(const MapCopy& tracedMap, Effort& sharedEffort) : map(tracedMap), effort(sharedEffort) {
    }

    // Has to be called at the end. Until then a part of the steps is missing in the sum of all threads.
    void ReportSteps() {
        effort.Add(steps);
        steps = 0;
    }

    int WorldContents(const Vector& point) {
        return ContentsAt(map.headNode, point);
    }

    // Remembers the brushes that a row of points along x can lie in.
    void EnterRow(float y, float z) {
        rowBrushes.clear();
        for (const BrushEntity& brush : map.brushes) {
            CountStep();
            if (IsInBox(brush, y, 1) && IsInBox(brush, z, Up)) {
                rowBrushes.push_back(&brush);
            }
        }
    }

    bool IsInRowBrush(const Vector& point) {
        for (const BrushEntity* brush : rowBrushes) {
            CountStep();
            if (IsInBox(*brush, point[0], 0) && ContentsAt(brush->headNode, Relative(*brush, point)) == SolidContents) {
                return true;
            }
        }
        return false;
    }

    bool SeesSky(const Vector& point, const Vector& ray) {
        return Trace(map.headNode, point, ray).contents == SkyContents;
    }

    bool SeesSun(const Vector& point, const Vector& ray) {
        const Hit sky = Trace(map.headNode, point, ray);
        if (sky.contents != SkyContents) {
            return false;
        }
        for (const BrushEntity& brush : map.brushes) {
            CountStep();
            if (!MayMeet(brush, point, ray, sky.share)) {
                continue;
            }
            const Hit wall = Trace(brush.headNode, Relative(brush, point), ray);
            if (wall.contents == SolidContents && wall.share < sky.share) {
                return false;
            }
        }
        return true;
    }

private:
    struct Part {
        int node;
        Vector from;
        Vector to;
        float fromShare;
        float toShare;
    };

    // A step is a look at one node or one brush.
    void CountStep() {
        constexpr std::uint64_t StepsPerReport = 1 << 16;
        ++steps;
        if (steps == StepsPerReport) {
            ReportSteps();
        }
    }

    static float Side(const MapNode& node, const Vector& point) {
        return node.normal[0] * point[0] + node.normal[1] * point[1] + node.normal[2] * point[2] - node.distance;
    }

    static Vector Relative(const BrushEntity& brush, const Vector& point) {
        return {point[0] - brush.origin[0], point[1] - brush.origin[1], point[2] - brush.origin[2]};
    }

    static bool IsInBox(const BrushEntity& brush, float value, int axis) {
        const float inside = value - brush.origin[axis];
        return inside >= brush.mins[axis] - BrushBoxMargin && inside <= brush.maxs[axis] + BrushBoxMargin;
    }

    // Whether the first part of the ray, up to the given share, touches the box of the brush.
    static bool MayMeet(const BrushEntity& brush, const Vector& point, const Vector& ray, float end) {
        float first = 0.0f;
        float last = end;
        for (int axis = 0; axis < Axes; ++axis) {
            if (ray[axis] == 0.0f) {
                if (!IsInBox(brush, point[axis], axis)) {
                    return false;
                }
                continue;
            }
            const float start = point[axis] - brush.origin[axis];
            const float low = (brush.mins[axis] - BrushBoxMargin - start) / ray[axis];
            const float high = (brush.maxs[axis] + BrushBoxMargin - start) / ray[axis];
            first = std::max(first, std::min(low, high));
            last = std::min(last, std::max(low, high));
        }
        return first <= last;
    }

    int ContentsAt(int node, const Vector& point) {
        while (node >= 0) {
            CountStep();
            const MapNode& plane = map.nodes[static_cast<std::size_t>(node)];
            node = plane.children[Side(plane, point) < 0.0f ? 1 : 0];
        }
        return node;
    }

    // The first solid or sky leaf on the way. Broken maps can have very deep trees, so this does not call itself.
    Hit Trace(int headNode, const Vector& start, const Vector& ray) {
        parts.clear();
        parts.push_back({headNode, start, {start[0] + ray[0], start[1] + ray[1], start[2] + ray[2]}, 0.0f, 1.0f});
        while (!parts.empty()) {
            Part part = parts.back();
            parts.pop_back();
            while (part.node >= 0) {
                CountStep();
                const MapNode& plane = map.nodes[static_cast<std::size_t>(part.node)];
                const float from = Side(plane, part.from);
                const float to = Side(plane, part.to);
                const int side = from < 0.0f ? 1 : 0;
                if (side == (to < 0.0f ? 1 : 0)) {
                    part.node = plane.children[side];
                    continue;
                }
                const float split = from / (from - to);
                Part behind = part;
                for (int axis = 0; axis < Axes; ++axis) {
                    behind.from[axis] = part.from[axis] + (part.to[axis] - part.from[axis]) * split;
                }
                behind.fromShare = part.fromShare + (part.toShare - part.fromShare) * split;
                behind.node = plane.children[1 - side];
                part.to = behind.from;
                part.toShare = behind.fromShare;
                part.node = plane.children[side];
                parts.push_back(behind);
            }
            if (part.node == SolidContents || part.node == SkyContents) {
                return {part.node, part.fromShare};
            }
        }
        return {0, 1.0f};
    }

    const MapCopy& map;
    Effort& effort;
    std::uint64_t steps = 0; // Not reported yet.
    std::vector<const BrushEntity*> rowBrushes;
    std::vector<Part> parts;
};

// Work on several threads -----------------------------------------------------

class Rows {
public:
    Rows(const MapCopy& tracedMap, unsigned threadCount, Effort& sharedEffort)
        : map(tracedMap), threads(threadCount), effort(sharedEffort) {
    }

    // Calls work(row, tracer) for the rows 0 to count - 1. Throws Stopped when cancelled or when it gets too much.
    void ForEach(std::size_t count, const std::function<void(std::size_t, Tracer&)>& work) const {
        std::atomic<std::size_t> next{0};
        std::atomic<bool> failed{false};
        const auto run = [&] {
            try {
                Tracer tracer(map, effort);
                for (std::size_t row = next++; row < count && !failed; row = next++) {
                    CheckCancelled();
                    work(row, tracer);
                }
                tracer.ReportSteps();
            } catch (const std::exception&) {
                failed = true;
            }
        };

        std::vector<std::thread> helpers;
        helpers.reserve(threads);
        try {
            for (unsigned helper = 1; helper < threads; ++helper) {
                helpers.emplace_back(run);
            }
        } catch (const std::exception&) {
            // The threads that did start do all of the work.
        }
        run();
        for (std::thread& helper : helpers) {
            helper.join();
        }
        if (failed) {
            throw Stopped();
        }
    }

    void CheckCancelled() const {
        effort.CheckCancelled();
    }

private:
    const MapCopy& map;
    const unsigned threads;
    Effort& effort;
};

// Grids -----------------------------------------------------------------------

constexpr float BoxMargin = 32.0f;
// Direct3D 12 allows no larger edge for a 3D texture.
constexpr int MostCellsPerEdge = 2048;
// Twice the largest stock map in cubes of 16 units.
constexpr std::size_t MostCells = std::size_t{1} << 25;
constexpr float SkyCell = 64.0f;
constexpr int FillRounds = 2;
constexpr float InWall = -1.0f;
constexpr float ByteMaximum = 255.0f;

// A grid while it is being worked out. The values are 0 to 1, or InWall.
struct Draft {
    int size[3];
    Vector origin;
    float cell;
    std::vector<float> values;

    std::size_t RowCount() const {
        return static_cast<std::size_t>(size[1]) * static_cast<std::size_t>(size[2]);
    }

    int RowY(std::size_t row) const {
        return static_cast<int>(row % static_cast<std::size_t>(size[1]));
    }

    int RowZ(std::size_t row) const {
        return static_cast<int>(row / static_cast<std::size_t>(size[1]));
    }

    bool Contains(int x, int y, int z) const {
        return x >= 0 && y >= 0 && z >= 0 && x < size[0] && y < size[1] && z < size[2];
    }

    std::size_t Index(int x, int y, int z) const {
        const std::size_t row = static_cast<std::size_t>(z) * static_cast<std::size_t>(size[1])
            + static_cast<std::size_t>(y);
        return row * static_cast<std::size_t>(size[0]) + static_cast<std::size_t>(x);
    }

    float Place(int axis, int index, float inside) const {
        return origin[axis] + (static_cast<float>(index) + inside) * cell;
    }
};

Draft EmptyDraft(const MapCopy& map, float cell) {
    Draft draft;
    draft.cell = cell;
    while (true) {
        std::size_t count = 1;
        bool fits = true;
        for (int axis = 0; axis < Axes; ++axis) {
            draft.origin[axis] = map.mins[axis] - BoxMargin;
            const float edge = map.maxs[axis] + BoxMargin - draft.origin[axis];
            const float cells = std::ceil(edge / draft.cell);
            fits = fits && cells <= static_cast<float>(MostCellsPerEdge);
            draft.size[axis] = static_cast<int>(std::min(cells, static_cast<float>(MostCellsPerEdge)));
            count *= static_cast<std::size_t>(draft.size[axis]);
        }
        if (fits && count <= MostCells) {
            draft.values.assign(count, InWall);
            return draft;
        }
        draft.cell *= 2.0f;
    }
}

constexpr float Middle[] = {0.5f};
constexpr float Quarters[] = {0.25f, 0.75f};

// Share of the open points of a cube that the sun reaches, or InWall if none is open.
template <std::size_t Count>
float SunShare(const Draft& draft, int x, int y, int z, const float (&places)[Count], const Vector& toSun,
    Tracer& tracer) {
    int open = 0;
    int lit = 0;
    for (const float insideZ : places) {
        for (const float insideY : places) {
            tracer.EnterRow(draft.Place(1, y, insideY), draft.Place(Up, z, insideZ));
            for (const float insideX : places) {
                const Vector point = {draft.Place(0, x, insideX), draft.Place(1, y, insideY),
                    draft.Place(Up, z, insideZ)};
                if (tracer.WorldContents(point) == SolidContents || tracer.IsInRowBrush(point)) {
                    continue;
                }
                ++open;
                lit += tracer.SeesSun(point, toSun) ? 1 : 0;
            }
        }
    }
    return open > 0 ? static_cast<float>(lit) / static_cast<float>(open) : InWall;
}

// One ray for each cube.
void TraceSun(Draft& draft, const Vector& toSun, const Rows& rows) {
    rows.ForEach(draft.RowCount(), [&](std::size_t row, Tracer& tracer) {
        const int y = draft.RowY(row);
        const int z = draft.RowZ(row);
        for (int x = 0; x < draft.size[0]; ++x) {
            rows.CheckCancelled();
            draft.values[draft.Index(x, y, z)] = SunShare(draft, x, y, z, Middle, toSun, tracer);
        }
    });
}

bool DiffersFromNeighbor(const Draft& draft, int x, int y, int z) {
    constexpr int Neighbors[][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const float value = draft.values[draft.Index(x, y, z)];
    for (const int (&neighbor)[3] : Neighbors) {
        const int otherX = x + neighbor[0];
        const int otherY = y + neighbor[1];
        const int otherZ = z + neighbor[2];
        if (draft.Contains(otherX, otherY, otherZ) && draft.values[draft.Index(otherX, otherY, otherZ)] != value) {
            return true;
        }
    }
    return false;
}

// Eight rays where the light changes.
void RefineSun(Draft& draft, const Vector& toSun, const Rows& rows) {
    std::vector<float> refined = draft.values;
    rows.ForEach(draft.RowCount(), [&](std::size_t row, Tracer& tracer) {
        const int y = draft.RowY(row);
        const int z = draft.RowZ(row);
        for (int x = 0; x < draft.size[0]; ++x) {
            if (DiffersFromNeighbor(draft, x, y, z)) {
                rows.CheckCancelled();
                refined[draft.Index(x, y, z)] = SunShare(draft, x, y, z, Quarters, toSun, tracer);
            }
        }
    });
    draft.values = std::move(refined);
}

constexpr int SkyRays = 64;

// Spread evenly over the upper half of a sphere, along a spiral.
std::array<Vector, SkyRays> SkyDirections() {
    constexpr double GoldenAngle = 2.399963229728653;
    std::array<Vector, SkyRays> directions;
    for (int ray = 0; ray < SkyRays; ++ray) {
        const double height = (ray + 0.5) / SkyRays;
        const double level = std::sqrt(1.0 - height * height);
        const double angle = ray * GoldenAngle;
        directions[static_cast<std::size_t>(ray)] = {static_cast<float>(level * std::cos(angle) * RayLength),
            static_cast<float>(level * std::sin(angle) * RayLength), static_cast<float>(height * RayLength)};
    }
    return directions;
}

void TraceSky(Draft& draft, const Rows& rows) {
    const std::array<Vector, SkyRays> directions = SkyDirections();
    rows.ForEach(draft.RowCount(), [&](std::size_t row, Tracer& tracer) {
        const int y = draft.RowY(row);
        const int z = draft.RowZ(row);
        for (int x = 0; x < draft.size[0]; ++x) {
            rows.CheckCancelled();
            const Vector point = {draft.Place(0, x, Middle[0]), draft.Place(1, y, Middle[0]),
                draft.Place(Up, z, Middle[0])};
            if (tracer.WorldContents(point) == SolidContents) {
                continue;
            }
            int seen = 0;
            for (const Vector& direction : directions) {
                seen += tracer.SeesSky(point, direction) ? 1 : 0;
            }
            draft.values[draft.Index(x, y, z)] = static_cast<float>(seen) / static_cast<float>(SkyRays);
        }
    });
}

// Mean of the known values among the 26 cubes around this one, weighted by 1/distance.
float MeanAround(const Draft& draft, int x, int y, int z) {
    // By the number of axes along which the other cube is shifted.
    constexpr float Weights[] = {0.0f, 1.0f, 0.70710678f, 0.57735027f};
    float sum = 0.0f;
    float weights = 0.0f;
    for (int shiftZ = -1; shiftZ <= 1; ++shiftZ) {
        for (int shiftY = -1; shiftY <= 1; ++shiftY) {
            for (int shiftX = -1; shiftX <= 1; ++shiftX) {
                if (!draft.Contains(x + shiftX, y + shiftY, z + shiftZ)) {
                    continue;
                }
                const float value = draft.values[draft.Index(x + shiftX, y + shiftY, z + shiftZ)];
                if (value < 0.0f) {
                    continue;
                }
                const float weight = Weights[std::abs(shiftX) + std::abs(shiftY) + std::abs(shiftZ)];
                sum += weight * value;
                weights += weight;
            }
        }
    }
    return weights > 0.0f ? sum / weights : InWall;
}

// Without this, fog would darken in front of every wall, because a surface reads values from inside of it, too.
void FillWalls(Draft& draft, const Rows& rows) {
    for (int round = 0; round < FillRounds; ++round) {
        std::vector<float> filled = draft.values;
        rows.ForEach(draft.RowCount(), [&](std::size_t row, Tracer&) {
            const int y = draft.RowY(row);
            const int z = draft.RowZ(row);
            for (int x = 0; x < draft.size[0]; ++x) {
                float& value = filled[draft.Index(x, y, z)];
                if (value < 0.0f) {
                    value = MeanAround(draft, x, y, z);
                }
            }
        });
        draft.values = std::move(filled);
    }
    rows.ForEach(draft.RowCount(), [&](std::size_t row, Tracer&) {
        const std::size_t first = draft.Index(0, draft.RowY(row), draft.RowZ(row));
        for (std::size_t index = first; index < first + static_cast<std::size_t>(draft.size[0]); ++index) {
            draft.values[index] = std::max(draft.values[index], 0.0f);
        }
    });
}

// Weights 1-2-1 along each axis. The outermost cubes count as their own neighbors.
void Smooth(Draft& draft, const Rows& rows) {
    for (int axis = 0; axis < Axes; ++axis) {
        std::vector<float> smoothed(draft.values.size());
        rows.ForEach(draft.RowCount(), [&](std::size_t row, Tracer&) {
            for (int x = 0; x < draft.size[0]; ++x) {
                const int place[3] = {x, draft.RowY(row), draft.RowZ(row)};
                int before[3] = {place[0], place[1], place[2]};
                int after[3] = {place[0], place[1], place[2]};
                before[axis] = std::max(place[axis] - 1, 0);
                after[axis] = std::min(place[axis] + 1, draft.size[axis] - 1);
                const std::size_t index = draft.Index(place[0], place[1], place[2]);
                smoothed[index] = 0.25f * draft.values[draft.Index(before[0], before[1], before[2])]
                    + 0.5f * draft.values[index] + 0.25f * draft.values[draft.Index(after[0], after[1], after[2])];
            }
        });
        draft.values = std::move(smoothed);
    }
}

Grid ToGrid(const Draft& draft, const Rows& rows) {
    Grid grid;
    std::copy(std::begin(draft.size), std::end(draft.size), std::begin(grid.size));
    std::copy(draft.origin.begin(), draft.origin.end(), std::begin(grid.origin));
    grid.cell = draft.cell;
    grid.values.resize(draft.values.size());
    rows.ForEach(draft.RowCount(), [&](std::size_t row, Tracer&) {
        const std::size_t first = draft.Index(0, draft.RowY(row), draft.RowZ(row));
        for (std::size_t index = first; index < first + static_cast<std::size_t>(draft.size[0]); ++index) {
            grid.values[index] = static_cast<std::uint8_t>(std::lround(draft.values[index] * ByteMaximum));
        }
    });
    return grid;
}

Grid MakeSunGrid(const MapCopy& map, const Sun& sun, float cell, const Rows& rows) {
    if (!sun.usable) {
        Grid dark;
        std::fill(std::begin(dark.size), std::end(dark.size), 1);
        std::copy(std::begin(map.mins), std::end(map.mins), std::begin(dark.origin));
        dark.cell = cell;
        dark.values.assign(1, 0);
        return dark;
    }
    const Vector toSun = {sun.direction[0] * RayLength, sun.direction[1] * RayLength, sun.direction[2] * RayLength};
    Draft draft = EmptyDraft(map, cell);
    TraceSun(draft, toSun, rows);
    RefineSun(draft, toSun, rows);
    FillWalls(draft, rows);
    return ToGrid(draft, rows);
}

Grid MakeSkyGrid(const MapCopy& map, const Rows& rows) {
    Draft draft = EmptyDraft(map, SkyCell);
    TraceSky(draft, rows);
    FillWalls(draft, rows);
    Smooth(draft, rows);
    return ToGrid(draft, rows);
}

} // namespace

Sun ReadSun(std::string_view entities, const cse::fog::Fog& fog) {
    EntityReader reader(entities);
    Entity entity;
    Entity light;
    while (reader.Next(entity)) {
        if (ValueOf(entity, "classname") == "light_environment") {
            light = entity;
        }
    }

    Sun sun;
    if (!light.empty()) {
        const SunLight color = LightOf(light);
        const LightTravel travel = TravelOf(light);
        sun.warmth = WarmthOf(color);
        if (travel.z < -HorizonTolerance && BrightnessOf(color) >= LowestSunBrightness - BrightnessTolerance) {
            PointToSun(travel, sun);
        }
    }
    if (fog.hasSunAngle) {
        PointToSun(TravelOf(fog.sunYaw, fog.sunPitch), sun);
    }
    return sun;
}

std::vector<StaticBrush> ReadStaticBrushes(std::string_view entities) {
    constexpr std::string_view Classes[] = {"func_wall", "func_breakable", "func_pushable"};
    // Drawn without transparency, or with holes only where the texture has them.
    constexpr int RenderNormal = 0;
    constexpr int RenderTransAlpha = 4;

    std::vector<StaticBrush> brushes;
    EntityReader reader(entities);
    Entity entity;
    while (reader.Next(entity)) {
        const std::string name = ValueOf(entity, "classname");
        const std::string model = ValueOf(entity, "model");
        const int mode = std::atoi(ValueOf(entity, "rendermode").c_str());
        if (std::find(std::begin(Classes), std::end(Classes), name) == std::end(Classes) || model.empty()
            || model[0] != '*' || (mode != RenderNormal && mode != RenderTransAlpha)) {
            continue;
        }
        StaticBrush brush{std::atoi(model.c_str() + 1), {}};
        double origin[3] = {};
        ReadNumbers(ValueOf(entity, "origin"), origin);
        for (int axis = 0; axis < Axes; ++axis) {
            brush.origin[axis] = static_cast<float>(origin[axis]);
        }
        if (brush.model > 0) {
            brushes.push_back(brush);
        }
    }
    return brushes;
}

unsigned BakeThreadCount(unsigned hardwareThreads) {
    constexpr unsigned MostThreads = 8;
    return std::clamp(hardwareThreads, 2u, MostThreads + 1) - 1;
}

FogBake::FogBake(MapCopy mapCopy, const cse::fog::Fog& serverFog, float cell, unsigned threadCount,
    std::uint64_t stepLimit)
    : map(std::move(mapCopy)), fog(serverFog), sunCell(cell),
      threads(threadCount > 0 ? threadCount : BakeThreadCount(std::thread::hardware_concurrency())),
      mostSteps(stepLimit) {
    try {
        worker = std::thread(&FogBake::Run, this);
    } catch (const std::exception&) {
        finished = true;
    }
}

FogBake::~FogBake() {
    cancelled = true;
    if (worker.joinable()) {
        worker.join();
    }
}

std::shared_ptr<const FogMap> FogBake::Result() const {
    const std::lock_guard<std::mutex> lock(mutex);
    return result;
}

std::shared_ptr<const FogMap> FogBake::Wait() {
    std::unique_lock<std::mutex> lock(mutex);
    finishedSignal.wait(lock, [this] { return finished; });
    return result;
}

bool FogBake::Failed() const {
    const std::lock_guard<std::mutex> lock(mutex);
    return finished && !result;
}

void FogBake::Run() {
    // Smaller cubes than this are of no use and would only take time.
    constexpr float SmallestCell = 1.0f;
    std::shared_ptr<FogMap> made;
    try {
        if (IsSound(map) && sunCell >= SmallestCell && sunCell <= LargestCoordinate) {
            Effort effort(cancelled, mostSteps);
            const Rows rows(map, threads, effort);
            made = std::make_shared<FogMap>();
            made->sun = ReadSun(map.entities, fog);
            made->sunGrid = MakeSunGrid(map, made->sun, sunCell, rows);
            made->skyGrid = MakeSkyGrid(map, rows);
            made->skyTriangles = std::move(map.skyTriangles);
        }
    } catch (const std::exception&) {
        made.reset();
    }
    map = MapCopy();
    Finish(std::move(made));
}

void FogBake::Finish(std::shared_ptr<const FogMap> made) {
    {
        const std::lock_guard<std::mutex> lock(mutex);
        result = std::move(made);
        finished = true;
    }
    finishedSignal.notify_all();
}

} // namespace volfog
} // namespace cse
