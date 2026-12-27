#include "lookout.h"

#include <algorithm>
#include <cmath>

#include "world.h"

namespace cse::botbrain {

namespace {

// A standing player's eyes above their feet: the hull's half height (36)
// and the view offset (17). Callouts give feet positions.
constexpr float StandingEyeHeight = 53.0f;
// Callouts older than this say little of where an enemy is now; a fresh one
// outweighs any threat place.
constexpr float CalloutSeconds = 10.0f;
constexpr float CalloutWeight = 2.0f;
// Places farther than this are past where a player expects to meet anyone.
constexpr float WatchRange = 3000.0f;
// Threat places of the areas this far along the way ahead count too, the
// nearer the more; the bot's own area counts fully.
constexpr float AheadDistances[] = { 250.0f, 500.0f, 800.0f };
constexpr float AheadWeights[] = { 0.8f, 0.6f, 0.4f };
// Below this share of an area's first sightings a place is noise.
constexpr float MinShare = 0.1f;
// Areas where enemies are first seen this often a minute (or more) are
// fully dangerous; quieter areas count for less.
constexpr float DangerousRate = 2.0f;
// Places within this distance of each other are one angle.
constexpr float SameAngle = 160.0f;
// A teammate whose eyes are this near a place and see it covers it.
constexpr float CoverDistance = 700.0f;
constexpr float CoveredFactor = 0.3f;
constexpr float CheckedFactor = 0.2f;
// Running this fast, a player checks what lies ahead and beside, not
// behind.
constexpr float RunSpeed = 150.0f;
constexpr float RunConeCosine = -0.34f;    // 110 degrees from the way the bot runs
// A place looked at this long counts as checked for a while, longer while
// standing, as players hold an angle before they move on.
constexpr float CheckMovingSeconds = 1.0f;
constexpr float CheckStillSeconds = 3.0f;
constexpr float CheckedSeconds = 6.0f;
// A new place takes over only when it scores this much more than the
// current one.
constexpr float SwitchMargin = 1.3f;
// Scores below this are not worth turning for.
constexpr float MinScore = 0.08f;

// A player's fastest run with the lightest weapon, for when an enemy can
// first be somewhere; a little slack covers a jump's speed and the spread of
// spawn points.
constexpr float FastestRunSpeed = 260.0f;
constexpr float ReachSlackSeconds = 2.0f;
// A path's points are this far apart at most when searching the farthest
// point the bot sees along it.
constexpr int CornerSearchSteps = 6;

Vec3 HeadAbove(const Vec3 &feet) {
    return feet + Vec3(0.0f, 0.0f, StandingEyeHeight);
}

// On the ground of the navigation area nearest a head position, at head
// height.
Vec3 GroundedHead(const World &world, const Vec3 &head) {
    const Vec3 feet = head - Vec3(0.0f, 0.0f, StandingEyeHeight);
    const int area = world.AreaFor(feet);
    if (area < 0) {
        return head;
    }

    const NavArea &nav = world.Navigation().Areas()[static_cast<std::size_t>(area)];
    const float x = std::clamp(feet.x, std::min(nav.lo.x, nav.hi.x), std::max(nav.lo.x, nav.hi.x));
    const float y = std::clamp(feet.y, std::min(nav.lo.y, nav.hi.y), std::max(nav.lo.y, nav.hi.y));
    return HeadAbove(Vec3(x, y, nav.GroundZ(x, y)));
}

} // namespace

bool AppearancePoint(const World &world, const Vec3 &eye, const Vec3 &feet, const Vec3 &enemyFeet, Vec3 &point) {
    if (!world.HasMapData() || !world.HasGraph()) {
        return false;
    }

    const Bsp &map = world.Map();
    if (map.LineOfSight(eye, HeadAbove(enemyFeet))) {
        point = HeadAbove(enemyFeet);
        return true;
    }

    // The enemy comes through what is broken, but breaks nothing for it.
    NavQuery query;
    query.brushes = &world.Live().brushes;
    std::vector<NavStep> path;
    if (!world.Graph().FindPath(feet, enemyFeet, NavAbility(), path, query)) {
        return false;
    }

    std::vector<NavWaypoint> way;
    NavGraph::Smooth(feet, enemyFeet, path, way);
    // The first point is where the bot stands; the farthest of the way's
    // points it sees in a row, then the farthest it sees short of the next.
    Vec3 seen = HeadAbove(feet);
    for (std::size_t index = 1; index < way.size(); index++) {
        const Vec3 next = HeadAbove(way[index].point);
        if (map.LineOfSight(eye, next)) {
            seen = next;
            continue;
        }

        float low = 0.0f;
        float high = 1.0f;
        for (int step = 0; step < CornerSearchSteps; step++) {
            const float middle = 0.5f * (low + high);
            if (map.LineOfSight(eye, seen + (next - seen) * middle)) {
                low = middle;
            } else {
                high = middle;
            }
        }

        seen = seen + (next - seen) * low;
        break;
    }

    point = seen;
    return Length(point - eye) > 1.0f;
}

bool EnemyCanHaveReached(const World &world, int team, const Vec3 &head, float seconds) {
    const Goal &spawn = world.GoalAt(team == BB_TEAM_TERRORIST ? GoalCounterTerroristSpawn : GoalTerroristSpawn);
    if (!(seconds >= 0.0f) || !spawn.present || spawn.paths.Empty()) {
        return true;
    }

    const int area = world.AreaFor(head - Vec3(0.0f, 0.0f, StandingEyeHeight));
    const float reach = area >= 0 ? spawn.paths.Distance(area) : 0.0f;
    return !std::isfinite(reach) || seconds + ReachSlackSeconds >= reach / FastestRunSpeed;
}

bool ThreatToWatch(const World &world, const ThreatWatchInput &input, float minShare, Vec3 &point) {
    // A place in sight exposes the bot now, one around a corner once it
    // comes into sight: players hold their crosshair on the second as often
    // as the first. Preferring places in sight outright left bots checking
    // places as they came into sight less often than before.
    constexpr float InSightLeadDegrees = 30.0f;
    if (!world.HasMapData() || input.self == nullptr) {
        return false;
    }

    const Vec3 eye = EyePosition(*input.self);
    const Vec3 velocity = ToVec3(input.self->velocity);
    const ThreatCell *cell = world.Threats().CellFor(input.team, world.AreaFor(ToVec3(input.self->origin)));
    if (cell == nullptr) {
        return false;
    }

    const bool timed = input.roundStart >= 0.0f;
    const float elapsed = input.time - input.roundStart;
    const float speed = Length2D(velocity);
    const Vec3 heading = speed > 0.0f ? Vec3(velocity.x / speed, velocity.y / speed, 0.0f) : Vec3();
    bool found = false;
    float nearest = 0.0f;
    for (const ThreatPlace &place : cell->places) {
        if (place.share <= 0.0f || place.share < minShare) {
            continue;
        }

        const Vec3 head = GroundedHead(world, place.point);
        const Vec3 toward = head - eye;
        const float distance = Length2D(toward);
        if (speed > RunSpeed && distance > 0.0f
            && (toward.x * heading.x + toward.y * heading.y) / distance < RunConeCosine) {
            continue;
        }

        if (timed && !EnemyCanHaveReached(world, input.team, head, elapsed)) {
            continue;
        }

        const bool covered = std::any_of(input.teammateEyes.begin(), input.teammateEyes.end(), [&](const Vec3 &mate) {
            return Length(mate - head) < CoverDistance && SightLine(world, mate, head);
        });
        if (covered) {
            continue;
        }

        float yaw = 0.0f;
        float pitch = 0.0f;
        AimTowards(*input.self, head, yaw, pitch);
        const float off = std::sqrt(yaw * yaw + pitch * pitch);
        if (off > input.maxDegrees) {
            continue;
        }

        const bool inSight = !Blinded(*input.self) && SightLine(world, eye, head);
        const float error = off - (inSight ? InSightLeadDegrees : 0.0f);
        if (!found || error < nearest) {
            found = true;
            nearest = error;
            point = head;
        }
    }

    return found;
}

void Lookout::Reset() {
    m_checked.clear();
    m_watching = false;
    m_score = 0.0f;
}

void Lookout::Stop() {
    m_watching = false;
}

bool Lookout::WasChecked(const Vec3 &point, float time) const {
    return std::any_of(m_checked.begin(), m_checked.end(),
        [&](const Checked &checked) { return checked.until > time && Length(checked.point - point) < SameAngle; });
}

void Lookout::Collect(const World &world, const LookoutInput &input, std::vector<Candidate> &candidates) const {
    const auto add = [&](const Vec3 &point, float score) {
        if (score <= 0.0f || Length(point - input.eye) > WatchRange) {
            return;
        }

        for (Candidate &candidate : candidates) {
            if (Length(candidate.point - point) < SameAngle) {
                candidate.score += score;
                return;
            }
        }

        candidates.push_back({ point, score });
    };

    for (Callout callout : input.callouts) {
        if ((input.pending & EntityBit(callout.entity)) != 0) {
            if (!KeepHeard(callout)) {
                continue;
            }

            // The very place would turn the bot onto the enemy in its sight.
            callout.position = NamedPlace(world, callout.position);
        }

        const float age = input.time - callout.time;
        if (age >= 0.0f && age < CalloutSeconds) {
            add(HeadAbove(callout.position), CalloutWeight * (1.0f - age / CalloutSeconds));
        }
    }

    const auto addThreats = [&](const Vec3 &position, float weight) {
        const ThreatCell *cell = world.Threats().CellFor(input.team, world.AreaFor(position));
        if (cell == nullptr) {
            return;
        }

        const float danger = std::min(cell->rate / DangerousRate, 1.0f);
        for (const ThreatPlace &place : cell->places) {
            if (place.share >= MinShare) {
                add(place.point, weight * danger * place.share);
            }
        }
    };

    addThreats(input.eye, 1.0f);
    if (input.way != nullptr && input.next < input.way->size()) {
        const std::vector<NavWaypoint> &way = *input.way;
        Vec3 from = input.eye;
        float travelled = 0.0f;
        std::size_t ahead = 0;
        for (std::size_t index = input.next; index < way.size() && ahead < std::size(AheadDistances); index++) {
            const Vec3 to = way[index].point;
            const float step = Length(to - from);
            while (ahead < std::size(AheadDistances) && travelled + step >= AheadDistances[ahead]) {
                const float fraction = step > 0.0f ? (AheadDistances[ahead] - travelled) / step : 0.0f;
                addThreats(from + (to - from) * fraction, AheadWeights[ahead]);
                ahead++;
            }

            travelled += step;
            from = to;
        }
    }

    // What the bot cannot see it cannot check; what a teammate near it sees
    // is covered; behind a running bot is where it came from.
    const float speed = Length2D(input.velocity);
    const Vec3 heading = speed > 0.0f ? Vec3(input.velocity.x / speed, input.velocity.y / speed, 0.0f) : Vec3();
    for (Candidate &candidate : candidates) {
        const Vec3 toward = candidate.point - input.eye;
        const float distance = Length2D(toward);
        if (speed > RunSpeed && distance > 0.0f
            && (toward.x * heading.x + toward.y * heading.y) / distance < RunConeCosine) {
            candidate.score = 0.0f;
            continue;
        }

        if (!SightLine(world, input.eye, candidate.point)) {
            candidate.score = 0.0f;
            continue;
        }

        for (const Vec3 &mate : input.teammateEyes) {
            if (Length(mate - candidate.point) < CoverDistance && SightLine(world, mate, candidate.point)) {
                candidate.score *= CoveredFactor;
                break;
            }
        }

        if (WasChecked(candidate.point, input.time)) {
            candidate.score *= CheckedFactor;
        }
    }
}

bool Lookout::Update(const World &world, const LookoutInput &input, Vec3 &point) {
    if (!world.HasMapData()) {
        m_watching = false;
        return false;
    }

    m_checked.erase(std::remove_if(m_checked.begin(), m_checked.end(),
                        [&](const Checked &checked) { return checked.until <= input.time; }),
        m_checked.end());

    // Held long enough, the current place is checked.
    const bool still = Length2D(input.velocity) < RunSpeed;
    const float checkSeconds = still ? CheckStillSeconds : CheckMovingSeconds;
    if (m_watching && input.time - m_since >= checkSeconds && !WasChecked(m_point, input.time)) {
        m_checked.push_back({ m_point, input.time + CheckedSeconds });
    }

    std::vector<Candidate> candidates;
    Collect(world, input, candidates);
    const auto best = std::max_element(candidates.begin(), candidates.end(),
        [](const Candidate &a, const Candidate &b) { return a.score < b.score; });
    if (best == candidates.end() || best->score < MinScore) {
        m_watching = false;
        return false;
    }

    // The current place's score now, if it is still a candidate.
    float current = 0.0f;
    if (m_watching) {
        for (const Candidate &candidate : candidates) {
            if (Length(candidate.point - m_point) < SameAngle) {
                current = std::max(current, candidate.score);
            }
        }
    }

    const bool keep = m_watching && current >= MinScore && best->score <= current * SwitchMargin;
    if (!keep) {
        m_watching = true;
        m_point = best->point;
        m_score = best->score;
        m_since = input.time;
    }

    point = m_point;
    return true;
}

} // namespace cse::botbrain
