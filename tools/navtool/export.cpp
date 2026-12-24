#include "export.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace cse::botbrain::navtool {

namespace {

constexpr int FormatVersion = 1;
// Digits after the point: of places and most numbers, of times, of slopes,
// which a whole area multiplies, and of a finding's times. What the search
// counts with is written exactly instead. It keeps the first of two ways to an
// area that take as long, so the last digit of a number can decide which way
// it finds: on de_cbble one that takes 4% longer than another.
constexpr int PlaceDecimals = 1;
constexpr int SecondsDecimals = 3;
constexpr int SlopeDecimals = 5;
constexpr int FindingDecimals = 2;

// Builds a JSON text. Commas come by themselves.
class JsonWriter {
public:
    void Open(char bracket) {
        Separate();
        m_text += bracket;
        m_first = true;
    }

    void Close(char bracket) {
        m_text += bracket;
        m_first = false;
    }

    // Starts a member of the document itself, on a line of its own.
    void Section(const char *name) {
        Separate();
        m_text += '\n';
        m_first = true;
        Key(name);
    }

    void Key(const char *name) {
        Text(name);
        m_text += ':';
        m_first = true;
    }

    // Text from maps and logs counts as Latin-1.
    void Text(const std::string &value) {
        constexpr unsigned char FirstPrintable = 0x20;
        constexpr unsigned char LastPrintable = 0x7E;
        Separate();
        m_text += '"';
        for (const char letter : value) {
            const unsigned char code = static_cast<unsigned char>(letter);
            if (code < FirstPrintable || code > LastPrintable || letter == '<' || letter == '>' || letter == '&') {
                char escaped[8];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned int>(code));
                m_text += escaped;
                continue;
            }

            if (letter == '"' || letter == '\\') {
                m_text += '\\';
            }

            m_text += letter;
        }

        m_text += '"';
    }

    void Whole(long long value) {
        Separate();
        m_text += std::to_string(value);
    }

    // Rounded to a number of decimals, without zeros at the end; null for a
    // value that is not finite.
    void Number(double value, int decimals) {
        constexpr long long Base = 10;
        if (!std::isfinite(value)) {
            Null();
            return;
        }

        long long scale = 1;
        for (int decimal = 0; decimal < decimals; decimal++) {
            scale *= Base;
        }

        const long long scaled = std::llround(value * static_cast<double>(scale));
        const long long size = scaled < 0 ? -scaled : scaled;
        Separate();
        m_text += scaled < 0 ? "-" : "";
        m_text += std::to_string(size / scale);
        long long rest = size % scale;
        if (rest == 0) {
            return;
        }

        m_text += '.';
        for (scale /= Base; rest != 0; scale /= Base) {
            m_text += static_cast<char>('0' + rest / scale);
            rest %= scale;
        }
    }

    // With as few digits as give the same float again.
    void Exact(float value) {
        constexpr int FewestDigits = 6;
        constexpr int MostDigits = 9;
        if (!std::isfinite(value)) {
            Null();
            return;
        }

        char text[32] = "0";
        for (int digits = FewestDigits; value != 0.0f && digits <= MostDigits; digits++) {
            std::snprintf(text, sizeof(text), "%.*g", digits, static_cast<double>(value));
            if (std::strtof(text, nullptr) == value) {
                break;
            }
        }

        Separate();
        m_text += text;
    }

    void ExactPlace(const Vec3 &place) {
        Open('[');
        Exact(place.x);
        Exact(place.y);
        Exact(place.z);
        Close(']');
    }

    void Boolean(bool value) {
        Separate();
        m_text += value ? "true" : "false";
    }

    void Null() {
        Separate();
        m_text += "null";
    }

    void Place(const Vec3 &place) {
        Open('[');
        PlaceNumbers(place);
        Close(']');
    }

    void PlaceNumbers(const Vec3 &place) {
        Number(place.x, PlaceDecimals);
        Number(place.y, PlaceDecimals);
        Number(place.z, PlaceDecimals);
    }

    std::string Take() {
        return std::move(m_text);
    }

private:
    void Separate() {
        if (!m_first) {
            m_text += ',';
        }

        m_first = false;
    }

    std::string m_text;
    bool m_first = true;
};

void WriteAbility(JsonWriter &json, const NavGraph &graph, const NavAbility &ability) {
    json.Section("ability");
    json.Open('{');
    json.Key("speed");
    json.Exact(ability.runSpeed);
    json.Key("walk");
    json.Exact(ability.walkSpeed);
    json.Key("duck");
    json.Exact(MovementParams().duckSpeedFactor);
    json.Key("gravity");
    json.Exact(ability.gravity);
    json.Key("jump");
    json.Exact(ability.jumpSpeed);
    json.Key("heuristic");
    json.Exact(graph.HasTeleports() ? 0.0f : NavGraph::FastestSpeed);
    json.Close('}');
}

void WriteGeometry(JsonWriter &json, const NavExport &data) {
    json.Section("vertices");
    json.Open('[');
    for (const Vec3 &vertex : data.vertices) {
        json.PlaceNumbers(vertex);
    }

    json.Close(']');
    json.Section("groups");
    json.Open('[');
    for (const MapGroup &group : data.groups) {
        json.Open('{');
        json.Key("model");
        json.Whole(group.model);
        json.Key("class");
        json.Text(group.className);
        json.Key("origin");
        json.Place(group.origin);
        json.Key("triangles");
        json.Open('[');
        for (const std::uint32_t vertex : group.triangles) {
            json.Whole(vertex);
        }

        json.Close(']');
        json.Close('}');
    }

    json.Close(']');
}

void WriteAreas(JsonWriter &json, const NavGraph &graph) {
    json.Section("areas");
    json.Open('[');
    for (const NavNode &area : graph.Areas()) {
        json.Open('{');
        json.Key("lo");
        json.Open('[');
        json.Number(area.lo.x, PlaceDecimals);
        json.Number(area.lo.y, PlaceDecimals);
        json.Close(']');
        json.Key("hi");
        json.Open('[');
        json.Number(area.hi.x, PlaceDecimals);
        json.Number(area.hi.y, PlaceDecimals);
        json.Close(']');
        json.Key("base");
        json.Number(area.baseZ, PlaceDecimals);
        json.Key("slope");
        json.Open('[');
        json.Number(area.slopeX, SlopeDecimals);
        json.Number(area.slopeY, SlopeDecimals);
        json.Close(']');
        json.Key("flags");
        json.Whole(area.flags);
        json.Close('}');
    }

    json.Close(']');
}

// A number that is left out when it is 0.
void WriteDemand(JsonWriter &json, const char *name, float value) {
    if (value != 0.0f) {
        json.Key(name);
        json.Number(value, PlaceDecimals);
    }
}

// The brush models in a link's way, left out where there are none.
void WriteBreaks(JsonWriter &json, const NavModels &breaks) {
    if (breaks[0] == 0) {
        return;
    }

    json.Key("breaks");
    json.Open('[');
    for (const int model : breaks) {
        if (model != 0) {
            json.Whole(model);
        }
    }

    json.Close(']');
}

// How long after a jump a player gets up a hop, and how long it flies over a jump:
// a way over both links takes the rest between them too.
void WriteLegs(JsonWriter &json, const NavLink &link, const NavAbility &ability) {
    const float rest = NavGraph::RestSeconds(link, ability);
    if (rest > 0.0f) {
        json.Key("rest");
        json.Exact(rest);
    }

    const float flight = NavGraph::FlightSeconds(link, ability);
    if (flight > 0.0f) {
        json.Key("flight");
        json.Exact(flight);
    }
}

// What a ride takes longer for the lift being where it is when a round begins,
// and whether a lift then keeps players from where a link leads.
void WriteLift(JsonWriter &json, const NavGraph &graph, const NavBrushes &brushes, const NavNode &node,
    const NavLink &link) {
    if (link.move == NavMove::Ride) {
        const NavMover &mover = graph.Movers()[static_cast<std::size_t>(link.record)];
        json.Key("wait");
        json.Exact(RideWait(mover, link.stop, brushes.Find(mover.model)));
    }

    if (graph.KeepsFrom(node, graph.Areas()[static_cast<std::size_t>(link.target)], &brushes)) {
        json.Key("shut");
        json.Boolean(true);
    }
}

void WriteLinks(JsonWriter &json, const NavGraph &graph, const NavAbility &ability) {
    const NavBrushes brushes = graph.WholeBrushes();
    json.Section("moves");
    json.Open('[');
    for (int move = 0; move < NavMoveCount; move++) {
        json.Text(MoveName(static_cast<NavMove>(move)));
    }

    json.Close(']');
    json.Section("links");
    json.Open('[');
    for (std::size_t area = 0; area < graph.Areas().size(); area++) {
        const NavNode &node = graph.Areas()[area];
        for (const NavLink &link : node.links) {
            json.Open('{');
            json.Key("a");
            json.Whole(static_cast<long long>(area));
            json.Key("b");
            json.Whole(link.target);
            json.Key("m");
            json.Whole(static_cast<int>(link.move));
            json.Key("from");
            json.ExactPlace(link.from);
            json.Key("to");
            json.ExactPlace(link.to);
            json.Key("s");
            if (NavGraph::Allows(link, ability)) {
                json.Exact(NavGraph::LinkSecondsFrom(node, link, ability));
            } else {
                json.Null();
            }

            WriteDemand(json, "rise", link.rise);
            WriteDemand(json, "fall", link.fall);
            WriteDemand(json, "span", link.span);
            WriteLegs(json, link, ability);
            WriteBreaks(json, link.breaks);
            WriteLift(json, graph, brushes, node, link);
            if (link.record >= 0) {
                json.Key("record");
                json.Whole(link.record);
            }

            json.Close('}');
        }
    }

    json.Close(']');
}

// The ladders the links name, by their number: each one's box, and on which side
// of it a climber hangs.
void WriteLadders(JsonWriter &json, const NavGraph &graph) {
    json.Section("ladders");
    json.Open('[');
    for (const LadderShape &ladder : graph.Ladders()) {
        json.Open('{');
        json.Key("mins");
        json.Place(ladder.mins);
        json.Key("maxs");
        json.Place(ladder.maxs);
        json.Key("front");
        json.Whole(ladder.front);
        json.Close('}');
    }

    json.Close(']');
}

const char *StyleName(WayStyle style) {
    switch (style) {
    case WayStyle::WalkOff:
        return "walkoff";
    case WayStyle::Jump:
        return "jump";
    case WayStyle::JumpDuck:
        return "jumpduck";
    }

    return "unknown";
}

// The learned ways the links name, by their number.
void WriteWays(JsonWriter &json, const NavGraph &graph) {
    json.Section("ways");
    json.Open('[');
    for (const WayPlan &plan : graph.Ways()) {
        json.Open('{');
        json.Key("takeoff");
        json.Place(plan.way.takeoff);
        json.Key("landing");
        json.Place(plan.way.landing);
        json.Key("style");
        json.Text(StyleName(plan.way.style));
        json.Key("speed");
        json.Number(plan.way.minSpeed, PlaceDecimals);
        json.Key("people");
        json.Whole(plan.way.people);
        json.Close('}');
    }

    json.Close(']');
}

// The lifts that rides name, by their number, with their stops: the first is
// where one is when a round begins.
void WriteMovers(JsonWriter &json, const NavGraph &graph) {
    json.Section("movers");
    json.Open('[');
    for (const NavMover &mover : graph.Movers()) {
        json.Open('{');
        json.Key("model");
        json.Whole(mover.model);
        json.Key("mins");
        json.Place(mover.mins);
        json.Key("maxs");
        json.Place(mover.maxs);
        json.Key("seconds");
        json.Number(mover.travelSeconds, SecondsDecimals);
        json.Key("stops");
        json.Open('[');
        for (const NavStop &stop : mover.stops) {
            json.Open('{');
            json.Key("floor");
            json.Number(stop.floorZ, PlaceDecimals);
            json.Key("button");
            json.Whole(stop.button.model);
            json.Key("boardings");
            json.Open('[');
            for (const NavBoarding &boarding : stop.boardings) {
                json.Place(boarding.feet);
            }

            json.Close(']');
            json.Close('}');
        }

        json.Close(']');
        json.Close('}');
    }

    json.Close(']');
}

// What players can break, and what the search counts for breaking it: null
// where bots do not.
void WriteBreakables(JsonWriter &json, const NavGraph &graph) {
    const NavBrushes brushes = graph.WholeBrushes();
    json.Section("breakables");
    json.Open('[');
    for (const Breakable &breakable : graph.Breakables()) {
        json.Open('{');
        json.Key("model");
        json.Whole(breakable.model);
        json.Key("health");
        json.Number(breakable.health, PlaceDecimals);
        json.Key("seconds");
        json.Exact(graph.BreakSeconds(breakable.model, &brushes));
        json.Close('}');
    }

    json.Close(']');
}

void WriteRoutes(JsonWriter &json, const NavExport &data) {
    json.Section("goals");
    json.Open('[');
    for (const ExportGoal &goal : data.goals) {
        json.Open('{');
        json.Key("name");
        json.Text(goal.name);
        json.Key("at");
        json.ExactPlace(goal.at);
        json.Close('}');
    }

    json.Close(']');
    json.Section("routes");
    json.Open('[');
    for (const ExportRoute &route : data.routes) {
        json.Open('{');
        json.Key("name");
        json.Text(route.name);
        json.Key("from");
        json.ExactPlace(route.from);
        json.Key("to");
        json.ExactPlace(route.to);
        json.Key("fromArea");
        json.Whole(route.fromArea);
        json.Key("toArea");
        json.Whole(route.toArea);
        json.Key("found");
        json.Boolean(route.found);
        json.Key("cost");
        if (route.found) {
            json.Number(route.cost, SecondsDecimals);
        } else {
            json.Null();
        }

        json.Key("length");
        json.Number(route.length, PlaceDecimals);
        json.Key("points");
        json.Open('[');
        for (const NavWaypoint &waypoint : route.points) {
            json.Open('[');
            json.PlaceNumbers(waypoint.point);
            json.Whole(static_cast<int>(waypoint.move));
            json.Close(']');
        }

        json.Close(']');
        json.Close('}');
    }

    json.Close(']');
}

void WriteTroubles(JsonWriter &json, const NavExport &data) {
    constexpr int LostDecimals = 1;
    json.Section("findings");
    json.Open('[');
    for (const NavFinding &finding : data.findings) {
        json.Open('{');
        json.Key("kind");
        json.Text(finding.kind);
        json.Key("verdict");
        json.Text(finding.verdict);
        json.Key("people");
        json.Whole(finding.people);
        json.Key("recordings");
        json.Whole(finding.recordings);
        json.Key("moves");
        json.Whole(finding.moves);
        json.Key("from");
        json.Place(finding.from);
        json.Key("to");
        json.Place(finding.to);
        json.Key("seconds");
        json.Number(finding.seconds, FindingDecimals);
        json.Key("graph");
        json.Number(finding.graphSeconds, FindingDecimals);
        json.Close('}');
    }

    json.Close(']');
    json.Section("stuck");
    json.Open('[');
    for (const NavPlace &place : data.stuck) {
        json.Open('{');
        json.Key("kind");
        json.Text(PlaceKindName(place.kind));
        json.Key("from");
        json.Place(place.from);
        json.Key("to");
        json.Place(place.to);
        json.Key("count");
        json.Whole(place.count);
        json.Key("detail");
        json.Text(PlaceDetail(place));
        json.Key("seconds");
        json.Number(place.seconds, LostDecimals);
        json.Close('}');
    }

    json.Close(']');
}

} // namespace

ExportRoute PlanRoute(const NavGraph &graph, const NavAbility &ability, const std::string &name, const Vec3 &from,
    const Vec3 &to) {
    ExportRoute route;
    route.name = name;
    route.from = from;
    route.to = to;
    route.fromArea = graph.NearestArea(from, NavGraph::EndReach);
    route.toArea = graph.NearestArea(to, NavGraph::EndReach);
    const NavBrushes brushes = graph.WholeBrushes();
    NavQuery query;
    query.brushes = &brushes;
    std::vector<NavStep> path;
    route.found = graph.FindPath(from, to, ability, path, query);
    if (!route.found) {
        return route;
    }

    // As the search adds it up.
    Vec3 entry = from;
    NavModels broken {};
    const NavLink *into = nullptr;
    for (const NavStep &step : path) {
        const NavNode &node = graph.Areas()[static_cast<std::size_t>(step.key.area)];
        const NavLink &link = node.links[static_cast<std::size_t>(step.key.link)];
        const float duckFactor = (node.flags & NavCrouchOnly) != 0 ? MovementParams().duckSpeedFactor : 1.0f;
        const float leaves = route.cost + Length(link.from - entry) / (ability.walkSpeed * duckFactor);
        float waitSeconds = 0.0f;
        for (const int model : step.breaks) {
            if (model != 0 && std::find(broken.begin(), broken.end(), model) == broken.end()) {
                waitSeconds += graph.BreakSeconds(model, &brushes);
            }
        }

        if (link.move == NavMove::Ride) {
            const NavMover &mover = graph.Movers()[static_cast<std::size_t>(link.record)];
            waitSeconds = RideWait(mover, link.stop, brushes.Find(mover.model));
        }

        if (into != nullptr) {
            waitSeconds += NavGraph::RestSeconds(*into, link, ability);
        }

        broken = step.breaks;
        into = &link;
        route.cost = leaves + waitSeconds + NavGraph::LinkSecondsFrom(node, link, ability);
        entry = link.to;
    }

    NavGraph::Smooth(from, to, path, route.points);
    for (std::size_t index = 1; index < route.points.size(); index++) {
        route.length += Length(route.points[index].point - route.points[index - 1].point);
    }

    return route;
}

std::string WriteNavJson(const NavExport &data) {
    const auto hexText = [](std::uint32_t value) {
        constexpr std::size_t HexTextSize = 9;
        char text[HexTextSize];
        std::snprintf(text, sizeof(text), "%08x", static_cast<unsigned int>(value));
        return std::string(text);
    };
    JsonWriter json;
    json.Open('{');
    json.Section("format");
    json.Text("botbrain-nav");
    json.Section("version");
    json.Whole(FormatVersion);
    json.Section("map");
    json.Text(data.map);
    json.Section("crc");
    json.Text(hexText(data.crc));
    json.Section("graph");
    json.Text(hexText(data.graph->Id()));
    WriteAbility(json, *data.graph, data.ability);
    WriteGeometry(json, data);
    WriteAreas(json, *data.graph);
    WriteLinks(json, *data.graph, data.ability);
    WriteLadders(json, *data.graph);
    WriteWays(json, *data.graph);
    WriteMovers(json, *data.graph);
    WriteBreakables(json, *data.graph);
    WriteRoutes(json, data);
    WriteTroubles(json, data);
    json.Close('}');
    return json.Take() + "\n";
}

bool PutInPage(const std::string &page, const std::string &json, std::string &html, std::string &error) {
    const std::string openTag = "<script type=\"application/json\" id=\"nav-data\">";
    const std::string closeTag = "</script>";
    const std::size_t element = page.find(openTag);
    if (element == std::string::npos) {
        error = "the page has no element for the data";
        return false;
    }

    const std::size_t place = element + openTag.size();
    if (page.find(openTag, place) != std::string::npos) {
        error = "the page has more than one element for the data";
        return false;
    }

    if (page.compare(place, closeTag.size(), closeTag) != 0) {
        error = "the page already holds data";
        return false;
    }

    html = page.substr(0, place) + json + page.substr(place);
    return true;
}

} // namespace cse::botbrain::navtool
