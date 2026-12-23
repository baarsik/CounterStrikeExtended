#include "way_audit.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

#include "world.h"

namespace cse::botbrain::demo {

namespace {

constexpr float StandingHalfHeight = 36.0f;
constexpr float DuckingHalfHeight = 18.0f;
constexpr float DuckLift = StandingHalfHeight - DuckingHalfHeight;
constexpr float MinGroundNormal = 0.7f;
// Ground is looked for this far below a player.
constexpr float GroundProbe = 2.0f;
// Maps reach no further from the middle of the world.
constexpr float MapReach = 32768.0f;
// A player was out of sight between two samples further apart than this, five
// times what 99 in 100 are, and was put elsewhere when it moved faster than
// this, beyond a margin.
constexpr float MaxStepSeconds = 0.1f;
constexpr float MaxTravelSpeed = 2000.0f;
constexpr float TravelMargin = 32.0f;
// Ends nearer than this are no move: a route takes such points as one.
constexpr float LeastMoveDistance = 24.0f;
// What different speeds and lines explain: nineteen in twenty moves that the
// graph has take less than this longer over it than people took.
constexpr float MinSavedSeconds = 1.0f;
// Each special move of a way over the graph takes this besides its length.
constexpr float SpecialMoveSeconds = 0.1f;
// Nobody rises higher alone, a crouch jump and a little, or flies longer than an
// arc to the landing and this.
constexpr float MostRise = 65.0f;
constexpr float FlightSlack = 0.15f;
// Moves whose ends are this near each other are the same.
constexpr float SamePlaceDistance = 48.0f;
// A place is reported when two people used it, and learned from three in two
// recordings. The simulation, not their number, decides what is good.
constexpr std::uint32_t MinReportedPeople = 2;
constexpr std::uint32_t MinPeople = 3;
constexpr std::uint32_t MinRecordings = 2;
// So many of a place's moves are looked at.
constexpr std::size_t MaxJudgedMoves = 16;
// A learned way that saves less is not used by bots.
constexpr float MinGainSeconds = 0.5f;
// A simulated player starts from a stand before the takeoff. One that takes this
// much longer than the person did gets there in another way, along walls.
constexpr float MostDetourSeconds = 1.0f;
// Slower than this on the ground, in this time before a jump, a player did not
// run through.
constexpr float RunSpeed = 100.0f;
constexpr float RunUpSeconds = 0.5f;
constexpr float Never = -std::numeric_limits<float>::infinity();

// The kinds in the order in which they are looked for.
constexpr std::array<WayKind, WayKindCount> KindOrder = { WayKind::Ladder, WayKind::Through, WayKind::Assisted,
    WayKind::Ground, WayKind::Fall, WayKind::Move };

std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
        [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

bool IsOnMap(const bb_vec3 &place) {
    // Not finite, a value fails these too.
    return std::fabs(place.x) <= MapReach && std::fabs(place.y) <= MapReach && std::fabs(place.z) <= MapReach;
}

// Whether a sample is of somebody who plays, somewhere. Dead players that the
// client was not told of lie in the middle of the world.
bool Plays(const bb_player_state &player) {
    const bb_vec3 &origin = player.origin;
    return player.entity_index >= 1 && player.entity_index <= MaxPlayers && (player.flags & BB_PLAYER_ALIVE) != 0
        && (player.team == BB_TEAM_TERRORIST || player.team == BB_TEAM_CT) && IsOnMap(origin)
        && (origin.x != 0.0f || origin.y != 0.0f || origin.z != 0.0f);
}

// How a hull fits at a place.
struct Fit {
    bool solid = false;
    bool ground = false;
};

Fit FitAt(const Bsp &map, const Vec3 &origin, Hull hull) {
    const TraceResult below =
        map.Trace(origin, origin - Vec3(0.0f, 0.0f, GroundProbe), hull, TraceMask::Navigation);
    Fit fit;
    fit.solid = below.startSolid || below.allSolid;
    fit.ground = !fit.solid && below.normal.z >= MinGroundNormal;
    return fit;
}

float Median(std::vector<float> values) {
    std::sort(values.begin(), values.end());
    const std::size_t middle = values.size() / 2;
    return values.size() % 2 != 0 ? values[middle] : (values[middle - 1] + values[middle]) * 0.5f;
}

} // namespace

const char *KindName(WayKind kind) {
    constexpr std::array<const char *, WayKindCount> Names = { "move", "ladder", "ground", "fall", "through",
        "assisted" };
    return Names[static_cast<std::size_t>(kind)];
}

const char *VerdictName(WayVerdict verdict) {
    constexpr std::array<const char *, WayVerdictCount> Names = { "learned", "covered", "refused", "full",
        "reported" };
    return Names[static_cast<std::size_t>(verdict)];
}

WayAudit::WayAudit(const World &world) : m_world(world), m_ability(NavAbility::From(MovementParams())) {
    NavBuildParams params;
    // A jump to ground that is dropped would look like one to missing ground.
    params.keepUnreached = true;
    for (const WayPlan &plan : world.Graph().Ways()) {
        params.ways.push_back(plan.way);
    }

    m_graph.Build(world.Map(), params);
    m_uses.resize(m_graph.Ways().size());
    m_ability.ways = true;
    m_goneBrushes = m_graph.WholeBrushes();
    for (const Breakable &breakable : m_graph.Breakables()) {
        NavBrushState state;
        state.gone = true;
        m_goneBrushes.Set(breakable.model, state);
    }

    m_broken.brushes = &m_goneBrushes;
}

bool WayAudit::Add(SnapshotReader &reader, std::string &error) {
    error.clear();
    const SnapshotFileHeader &header = reader.Header();
    if (!m_world.HasMapData()) {
        error = "an audit needs map data";
        return false;
    }

    if (Lower(header.mapName) != Lower(m_world.MapName())) {
        error = "recorded on another map";
        return false;
    }

    // Threats take recordings that do not say; where people jump, a wall that
    // was moved a little matters.
    if (header.mapCrc == 0 || header.mapCrc != m_world.MapCrc()) {
        error = header.mapCrc == 0 ? "does not say which version of the map it was recorded on"
                                   : "recorded on another version of the map";
        return false;
    }

    Batch batch;
    batch.uses.resize(m_uses.size());
    std::array<Track, MaxPlayers + 1> tracks;
    SnapshotFrame frame;
    while (reader.Next(frame, error)) {
        for (const bb_player_state &player : frame.players) {
            if (player.entity_index < 1 || player.entity_index > MaxPlayers) {
                continue;
            }

            Track &track = tracks[static_cast<std::size_t>(player.entity_index)];
            if (Plays(player) && std::isfinite(frame.snapshot.time)) {
                AddSample(player, frame.snapshot.time, track, batch);
            } else {
                track = Track();
            }
        }
    }

    if (!error.empty()) {
        return false;
    }

    m_stats.recordings++;
    m_stats.samples += batch.stats.samples;
    m_stats.groundless += batch.stats.groundless;
    m_stats.moves += batch.stats.moves;
    m_stats.slower += batch.stats.slower;
    for (std::size_t way = 0; way < m_uses.size(); way++) {
        m_uses[way].moves += batch.uses[way].moves;
        m_uses[way].stopped += batch.uses[way].stopped;
    }

    for (const Move &move : batch.moves) {
        m_moves.push_back(move);
        m_moves.back().recording = m_stats.recordings;
    }

    return true;
}

void WayAudit::AddSample(const bb_player_state &player, float time, Track &track, Batch &batch) const {
    const Bsp &map = m_world.Map();
    const Vec3 origin = ToVec3(player.origin);
    const float elapsed = time - track.time;
    if (track.known && elapsed == 0.0f) {
        return;
    }

    if (track.known
        && (elapsed < 0.0f || elapsed > MaxStepSeconds
            || Length(origin - track.origin) > MaxTravelSpeed * elapsed + TravelMargin)) {
        track = Track();
    }

    // The ducking flag comes some frames late: where the player then hangs in the
    // air or is in the ground, it has the other posture.
    const bool climbs = (player.flags & BB_PLAYER_ON_LADDER) != 0;
    bool ducked = (player.flags & BB_PLAYER_DUCKING) != 0;
    Fit fit = FitAt(map, origin, ducked ? Hull::Ducking : Hull::Standing);
    if (!fit.ground && !climbs) {
        const Fit other = FitAt(map, origin, ducked ? Hull::Standing : Hull::Ducking);
        if (ducked ? other.ground : fit.solid && !other.solid) {
            ducked = !ducked;
            fit = other;
        }
    }

    const Vec3 feet = origin - Vec3(0.0f, 0.0f, ducked ? DuckingHalfHeight : StandingHalfHeight);
    const bool stands = fit.ground && !climbs;
    if (!track.known) {
        track.slowAt = Never;
    } else if (stands && Length2D(origin - track.origin) < RunSpeed * elapsed) {
        track.slowAt = time;
    }

    track.known = true;
    track.time = time;
    track.origin = origin;
    batch.stats.samples++;
    bool anchored = false;
    if (stands) {
        const int area = m_graph.AreaAt(feet);
        anchored = area >= 0
            && std::fabs(m_graph.Areas()[static_cast<std::size_t>(area)].GroundZ(feet.x, feet.y) - feet.z)
                <= MovementParams().stepSize;
        batch.stats.groundless += anchored ? 0 : 1;
    }

    if (!anchored) {
        track.left = true;
        track.climbed = track.climbed || climbs;
        track.offGraph = track.offGraph || stands;
        track.inSolid = track.inSolid || (fit.solid && !climbs);
        track.flew = track.flew || (!stands && !climbs && !fit.solid);
        track.highest = std::max(track.highest, feet.z);
        return;
    }

    if (track.anchored && track.left && Length(feet - track.anchor) > LeastMoveDistance) {
        EndMove(track, feet, time, player.entity_index, batch);
    }

    track.anchored = true;
    track.anchor = feet;
    track.anchoredAt = time;
    track.stopped = time - track.slowAt <= RunUpSeconds;
    track.left = false;
    track.flew = false;
    track.climbed = false;
    track.offGraph = false;
    track.inSolid = false;
    track.highest = feet.z;
}

void WayAudit::EndMove(const Track &track, const Vec3 &feet, float time, int player, Batch &batch) const {
    batch.stats.moves++;
    const std::vector<WayPlan> &known = m_graph.Ways();
    for (std::size_t way = 0; way < batch.uses.size() && track.flew; way++) {
        if (Length(known[way].way.takeoff - track.anchor) <= SamePlaceDistance
            && Length(known[way].way.landing - feet) <= SamePlaceDistance) {
            batch.uses[way].moves++;
            batch.uses[way].stopped += track.stopped ? 1 : 0;
        }
    }

    Move move;
    move.from = track.anchor;
    move.to = feet;
    move.seconds = time - track.anchoredAt;
    move.graphSeconds = GraphSeconds(move.from, move.to, move.seconds);
    if (move.graphSeconds - move.seconds <= MinSavedSeconds) {
        return;
    }

    move.player = static_cast<std::uint8_t>(player);
    move.kind = KindOf(track, feet, move.seconds);
    batch.moves.push_back(move);
    batch.stats.slower++;
}

WayKind WayAudit::KindOf(const Track &track, const Vec3 &feet, float seconds) {
    if (track.climbed) {
        return WayKind::Ladder;
    }

    if (track.inSolid) {
        return WayKind::Through;
    }

    const float drop = track.anchor.z - feet.z;
    if (track.offGraph) {
        return WayKind::Ground;
    }

    // Onto higher ground a player may land ducked, but not before the top of its
    // arc.
    MovementParams movement;
    const NavAbility ability = NavAbility::From(movement);
    const float flight =
        std::max(ability.AirSeconds(drop < 0.0f ? drop + DuckLift : drop), movement.jumpSpeed / movement.gravity);
    if (track.highest - track.anchor.z > MostRise || seconds > flight + FlightSlack) {
        return WayKind::Assisted;
    }

    // A jump falls from its top, not from where it began.
    movement.maxSafeFallSpeed = WaySafeFallSpeed;
    return track.highest - feet.z > movement.SafeFallHeight() ? WayKind::Fall : WayKind::Move;
}

float WayAudit::GraphSeconds(const Vec3 &from, const Vec3 &to, float recorded) const {
    std::vector<NavStep> path;
    std::vector<NavWaypoint> points;
    const auto search = [&](const NavQuery &query) {
        if (!m_graph.FindPath(from, to, m_ability, path, query)) {
            return std::numeric_limits<float>::infinity();
        }

        NavGraph::Smooth(from, to, path, points);
        float seconds = 0.0f;
        for (std::size_t index = 1; index < points.size(); index++) {
            const bool walks = points[index].move == NavMove::Walk || points[index].move == NavMove::Crouch;
            seconds += Length(points[index].point - points[index - 1].point) / WaySpeed
                + (walks ? 0.0f : SpecialMoveSeconds);
        }

        return seconds;
    };

    // A recording does not say what was broken: the quicker counts.
    const float whole = search(NavQuery());
    const bool settled = whole - recorded <= MinSavedSeconds || !m_goneBrushes.AnyGone();
    return settled ? whole : std::min(whole, search(m_broken));
}

std::vector<WayAudit::Place> WayAudit::FindPlaces() const {
    std::vector<Place> places;
    for (std::size_t index = 0; index < m_moves.size(); index++) {
        const Move &move = m_moves[index];
        const auto same = std::find_if(places.begin(), places.end(), [&](const Place &place) {
            const Move &first = m_moves[place.moves.front()];
            return Length(first.from - move.from) <= SamePlaceDistance
                && Length(first.to - move.to) <= SamePlaceDistance;
        });
        if (same != places.end()) {
            same->moves.push_back(index);
        } else {
            places.push_back({ { index }, WayFinding() });
        }
    }

    for (Place &place : places) {
        WayFinding &finding = place.finding;
        std::set<std::pair<std::uint32_t, std::uint8_t>> people;
        std::set<std::uint32_t> recordings;
        std::array<std::size_t, WayKindCount> kinds {};
        std::vector<float> seconds;
        std::vector<float> graphSeconds;
        for (const std::size_t index : place.moves) {
            const Move &move = m_moves[index];
            people.insert({ move.recording, move.player });
            recordings.insert(move.recording);
            kinds[static_cast<std::size_t>(move.kind)]++;
            seconds.push_back(move.seconds);
            graphSeconds.push_back(move.graphSeconds);
        }

        finding.kind = *std::max_element(KindOrder.begin(), KindOrder.end(), [&kinds](WayKind left, WayKind right) {
            return kinds[static_cast<std::size_t>(left)] < kinds[static_cast<std::size_t>(right)];
        });
        finding.people = static_cast<std::uint32_t>(people.size());
        finding.recordings = static_cast<std::uint32_t>(recordings.size());
        finding.moves = static_cast<std::uint32_t>(place.moves.size());
        finding.from = m_moves[place.moves.front()].from;
        finding.to = m_moves[place.moves.front()].to;
        finding.seconds = Median(seconds);
        finding.graphSeconds = Median(graphSeconds);
    }

    places.erase(std::remove_if(places.begin(), places.end(),
                     [](const Place &place) { return place.finding.people < MinReportedPeople; }),
        places.end());
    std::stable_sort(places.begin(), places.end(),
        [](const Place &left, const Place &right) { return left.finding.people > right.finding.people; });
    return places;
}

float WayAudit::MedianSaved(const Place &place) const {
    std::vector<float> saved;
    for (std::size_t index = 0; index < std::min(place.moves.size(), MaxJudgedMoves); index++) {
        const Move &move = m_moves[place.moves[index]];
        saved.push_back(GraphSeconds(move.from, move.to, move.seconds) - move.seconds);
    }

    return Median(saved);
}

WayVerdict WayAudit::Judge(const Place &place, std::vector<NavWay> &ways) {
    const WayFinding &finding = place.finding;
    if (finding.kind != WayKind::Move || finding.people < MinPeople || finding.recordings < MinRecordings) {
        return WayVerdict::Reported;
    }

    const float saved = MedianSaved(place);
    if (saved <= MinSavedSeconds) {
        return WayVerdict::Covered;
    }

    if (m_graph.Ways().size() >= MaxNavWays) {
        return WayVerdict::Full;
    }

    for (const WayStyle style : { WayStyle::WalkOff, WayStyle::Jump, WayStyle::JumpDuck }) {
        for (std::size_t index = 0; index < std::min(place.moves.size(), MaxJudgedMoves); index++) {
            const Move &move = m_moves[place.moves[index]];
            NavWay way;
            way.takeoff = move.from;
            way.landing = move.to;
            way.style = style;
            way.people = finding.people;
            WayPlan plan;
            float seconds = 0.0f;
            int frameBudget = WayFrameBudget;
            if (!FindRunUp(m_world.Map(), way) || !CheckWay(m_world.Map(), way, plan, seconds, frameBudget)
                || seconds - move.seconds > MostDetourSeconds || !m_graph.AddWay(plan, seconds)) {
                continue;
            }

            // False when both are infinite, too.
            if (saved - MedianSaved(place) >= MinGainSeconds) {
                ways.push_back(way);
                return WayVerdict::Learned;
            }

            m_graph.RemoveLastWay();
        }
    }

    return WayVerdict::Refused;
}

void WayAudit::Finish(std::vector<WayFinding> &findings, std::vector<NavWay> &ways) {
    findings.clear();
    ways.clear();
    std::vector<Place> places = FindPlaces();
    for (Place &place : places) {
        place.finding.verdict = Judge(place, ways);
        findings.push_back(place.finding);
    }
}

} // namespace cse::botbrain::demo
