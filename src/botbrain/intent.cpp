#include "intent.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <numeric>
#include <utility>

namespace cse::botbrain {

namespace {

constexpr char IntentMagic[8] = { 'B', 'B', 'I', 'N', 'T', 'E', 'N', 'T' };
constexpr float DegreesToRadians = 3.14159265358979f / 180.0f;
constexpr float RadiansToDegrees = 180.0f / 3.14159265358979f;
constexpr float HalfCircle = 180.0f;
constexpr float FullCircle = 360.0f;

// How features.cpp scales what is read back from features here.
constexpr float AimYawScale = 180.0f;
constexpr float AimPitchScale = 90.0f;
constexpr float DistanceScale = 1024.0f;
constexpr int ThreatDistanceFeature = 5;
// A goal's features: the way forward and left, and the goal forward and left.
constexpr int GoalWayFeature = 2;
constexpr int GoalPointFeature = 5;

constexpr float YawBinDegrees = FullCircle / static_cast<float>(LookYawBinCount);
constexpr std::array<float, LookPitchBinCount + 1> PitchEdges = { -89.0f, -40.0f, -25.0f, -15.0f, -10.0f, -6.0f, -3.0f,
    -1.0f, 1.0f, 3.0f, 6.0f, 10.0f, 15.0f, 25.0f, 40.0f, 89.0f };
// How far around a candidate a look at it goes: near it with its height, near
// it, and about it.
constexpr std::array<float, LookKindCount> KindDegrees = { 2.0f, 2.0f, 7.0f };
constexpr float NearPitchDegrees = 2.5f;
// The longest a look counts as held.
constexpr float MaxAge = 6.0f;

// The candidates of a decision, as seen from the view.
struct Candidates {
    std::array<float, LookCandidateCount> yaw {};       // from the view
    std::array<float, LookCandidateCount> pitch {};     // of the world
    std::array<float, LookCandidateCount> distance {};
    std::array<bool, LookCandidateCount> present {};
};

using Inputs = std::array<float, IntentInputCount>;
using Shares = std::array<float, LookPlaceCount>;

float Wrap(float degrees) {
    const float wrapped = std::fmod(degrees + HalfCircle, FullCircle);
    return (wrapped < 0.0f ? wrapped + FullCircle : wrapped) - HalfCircle;
}

bool HasPitch(int candidate) {
    return candidate != LookWay && candidate != LookGoalPoint && candidate != LookVelocity;
}

bool IsPast(int candidate) {
    return candidate == LookLast || candidate == LookBefore;
}

Candidates FindCandidates(const Features &features, const LookDirection &view, const LookState &state) {
    Candidates found;
    const auto at = [&features](int index) {
        return features[static_cast<std::size_t>(index)];
    };
    const auto aimed = [&](int candidate, bool present, int aim, int distance) {
        const auto index = static_cast<std::size_t>(candidate);
        found.present[index] = present;
        found.yaw[index] = Wrap(at(aim) * AimYawScale);
        found.pitch[index] = view.pitch + at(aim + 1) * AimPitchScale;
        found.distance[index] = at(distance) * DistanceScale;
    };
    // unit is the distance that a length of 1 stands for, and least the
    // shortest length that is a direction.
    const auto pointed = [&](int candidate, bool known, int start, float least, float unit) {
        const auto index = static_cast<std::size_t>(candidate);
        const float forward = at(start);
        const float left = at(start + 1);
        const float length = std::hypot(forward, left);
        found.present[index] = known && length > least;
        found.yaw[index] = std::atan2(left, forward) * RadiansToDegrees;
        found.distance[index] = std::min(length, 1.0f) * unit;
    };

    for (int place = 0; place < ThreatPlaceCount; place++) {
        const int base = ThreatPlaceOffset + place * ThreatPlaceFeatures;
        aimed(LookThreat + place, at(base + ThreatShareFeature) > 0.0f, base + ThreatAimYawFeature,
            base + ThreatDistanceFeature);
    }

    for (int enemy = 0; enemy < LookEnemyCount; enemy++) {
        const int base = PlayerOffset + enemy * PlayerSlotFeatures;
        aimed(LookEnemy + enemy, at(base + PlayerPresentFeature) > 0.0f && at(base + PlayerVisibleFeature) == 0.0f,
            base + PlayerAimYawFeature, base + PlayerDistanceFeature);
    }

    const int mate = PlayerOffset + EnemySlots * PlayerSlotFeatures;
    aimed(LookMate, at(mate + PlayerPresentFeature) > 0.0f, mate + PlayerAimYawFeature, mate + PlayerDistanceFeature);

    constexpr float LeastWay = 0.5f;
    constexpr float LeastGoal = 0.025f;
    constexpr float LeastVelocity = 0.2f;
    constexpr float NearUnits = 100.0f;
    constexpr float MapUnits = 4096.0f;
    constexpr int GoalOffset = IntentOffset + IntentKnownFeature;
    const bool known = at(GoalOffset) > 0.0f;
    pointed(LookWay, known, GoalOffset + GoalWayFeature, LeastWay, NearUnits);
    pointed(LookGoalPoint, known, GoalOffset + GoalPointFeature, LeastGoal, MapUnits);
    pointed(LookVelocity, true, SelfOffset, LeastVelocity, NearUnits);

    for (int back = 0; back < state.pastCount; back++) {
        const LookDirection &past = state.past[static_cast<std::size_t>(back)];
        const auto index = static_cast<std::size_t>(LookLast + back);
        found.present[index] = true;
        found.yaw[index] = Wrap(past.yaw - view.yaw);
        found.pitch[index] = past.pitch;
    }

    return found;
}

// The features without the decision before, which would tell that the view
// turns, then the looks so far and the candidates.
void FillInputs(const Features &features, const LookDirection &view, const LookState &state,
    const Candidates &candidates, bool publicStyle, Inputs &inputs) {
    constexpr float HeldScale = 2.0f;
    constexpr float FreshSeconds = 0.3f;
    constexpr float PitchScale = 20.0f;
    constexpr float PastYawScale = 90.0f;
    constexpr float FineYawScale = 10.0f;
    constexpr float MaxDistance = 3000.0f;
    constexpr float DistanceUnits = 1000.0f;
    std::copy(features.begin(), features.end(), inputs.begin());
    const auto previous = inputs.begin() + PreviousActionOffset;
    std::fill(previous, previous + PreviousActionFeatures, 0.0f);
    std::size_t next = features.size();
    const auto put = [&inputs, &next](float value) {
        inputs[next++] = value;
    };
    put(std::min(state.age, MaxAge) / HeldScale);
    put(std::exp(-state.age / FreshSeconds));
    put(std::exp(-state.age));
    for (const float seconds : state.pastSeconds) {
        put(seconds / HeldScale);
    }

    put(publicStyle ? 1.0f : 0.0f);
    for (int candidate = 0; candidate < LookCandidateCount; candidate++) {
        const auto index = static_cast<std::size_t>(candidate);
        const int inputCount = IsPast(candidate) ? LookPastInputs : LookPlaceInputs;
        if (!candidates.present[index]) {
            for (int input = 0; input < inputCount; input++) {
                put(0.0f);
            }

            continue;
        }

        const float yaw = candidates.yaw[index];
        const float pitch = HasPitch(candidate) ? (candidates.pitch[index] - view.pitch) / PitchScale : 0.0f;
        if (!IsPast(candidate)) {
            put(1.0f);
        }

        put(std::sin(yaw * DegreesToRadians));
        put(std::cos(yaw * DegreesToRadians));
        put(IsPast(candidate) ? std::fabs(yaw) / PastYawScale : std::tanh(yaw / FineYawScale));
        put(pitch);
        if (!IsPast(candidate)) {
            put(std::min(candidates.distance[index], MaxDistance) / DistanceUnits);
        }
    }

    assert(next == inputs.size());
}

// The middle of a bin of yaw, from the view.
float MiddleOf(int yawBin) {
    return -HalfCircle + YawBinDegrees * (static_cast<float>(yawBin) + 0.5f);
}

// The candidate and the way to look at it that a place of the outputs beyond the yaw bins stands for.
int CandidateOf(int place) {
    return (place - LookYawBinCount) % LookCandidateCount;
}

int KindOf(int place) {
    return (place - LookYawBinCount) / LookCandidateCount;
}

// The first way to look at a candidate takes its height too.
bool TakesPitch(int place) {
    return place >= LookYawBinCount && KindOf(place) == 0;
}

bool Usable(const Candidates &candidates, int place) {
    if (place < LookYawBinCount) {
        return true;
    }

    const int candidate = CandidateOf(place);
    return candidates.present[static_cast<std::size_t>(candidate)] && (!TakesPitch(place) || HasPitch(candidate));
}

// Each place's odds, 0 for what is not there.
Shares PlaceOdds(const IntentOutputs &outputs, const Candidates &candidates, float temperature) {
    float top = 0.0f;
    for (int place = 0; place < LookPlaceCount; place++) {
        const float logit = outputs[static_cast<std::size_t>(place)];
        top = place == 0 || (Usable(candidates, place) && logit > top) ? logit : top;
    }

    Shares odds {};
    for (int place = 0; place < LookPlaceCount; place++) {
        const auto index = static_cast<std::size_t>(place);
        odds[index] = Usable(candidates, place) ? std::exp((outputs[index] - top) / temperature) : 0.0f;
    }

    return odds;
}

// The first index up to which the odds add up to a uniform share of them all.
int DrawIndex(const float *odds, int count, float uniform) {
    float total = 0.0f;
    for (int index = 0; index < count; index++) {
        total += odds[index];
    }

    float sum = 0.0f;
    for (int index = 0; index < count; index++) {
        sum += odds[index];
        if (sum >= uniform * total) {
            return index;
        }
    }

    return count - 1;
}

// The odds of logits, adding up to 1.
template <int Count>
std::array<float, Count> SharesOf(const float *logits) {
    const float top = *std::max_element(logits, logits + Count);
    std::array<float, Count> shares;
    std::transform(logits, logits + Count, shares.begin(), [top](float logit) { return std::exp(logit - top); });
    const float total = std::accumulate(shares.begin(), shares.end(), 0.0f);
    for (float &share : shares) {
        share /= total;
    }

    return shares;
}

template <int Count>
int DrawClass(const float *logits, Random &random) {
    const float top = *std::max_element(logits, logits + Count);
    std::array<float, Count> odds;
    std::transform(logits, logits + Count, odds.begin(), [top](float logit) { return std::exp(logit - top); });
    return DrawIndex(odds.data(), Count, random.Uniform());
}

float DrawNormal(Random &random) {
    const float radius = std::sqrt(-2.0f * std::log(1.0f - random.Uniform()));
    return radius * std::cos(FullCircle * DegreesToRadians * random.Uniform());
}

// The share of a normal distribution below x, within 1e-7 (Abramowitz and Stegun, 26.2.17).
float NormalShareBelow(float x) {
    constexpr float InverseSqrtTwoPi = 0.398942280401433f;
    const float k = 1.0f / (1.0f + 0.2316419f * std::fabs(x));
    const float series = k * (0.319381530f
        + k * (-0.356563782f + k * (1.781477937f + k * (-1.821255978f + k * 1.330274429f))));
    const float tail = std::exp(-0.5f * x * x) * InverseSqrtTwoPi * series;
    return x >= 0.0f ? 1.0f - tail : tail;
}

// How near a look has to go to an enemy's place to have it in view as it comes out.
constexpr float ViewDegrees = 10.0f;

// How much of a place's share of heights lies in a window.
using HeightShares = std::array<float, LookPlaceCount>;

// The share of a normal distribution within half of a point that lies offset from its middle.
float NormalShareNear(float offset, float half, float spread) {
    return NormalShareBelow((offset + half) / spread) - NormalShareBelow((offset - half) / spread);
}

// The part of shares, which add up to 1, that lies within half degrees of a
// direction from the view, and by heights, unless null, near a height too.
float ShareNear(const Shares &shares, const Candidates &candidates, float yaw, float half,
    const HeightShares *heights = nullptr) {
    float near = 0.0f;
    for (int place = 0; place < LookPlaceCount; place++) {
        const auto index = static_cast<std::size_t>(place);
        const float share = heights != nullptr ? shares[index] * (*heights)[index] : shares[index];
        if (share == 0.0f) {
            continue;
        }

        if (place < LookYawBinCount) {
            const float inside = 0.5f * YawBinDegrees + half - std::fabs(Wrap(yaw - MiddleOf(place)));
            near += share * std::clamp(inside, 0.0f, std::min(YawBinDegrees, 2.0f * half)) / YawBinDegrees;
            continue;
        }

        const float offset = Wrap(yaw - candidates.yaw[static_cast<std::size_t>(CandidateOf(place))]);
        near += share * NormalShareNear(offset, half, KindDegrees[static_cast<std::size_t>(KindOf(place))]);
    }

    return near;
}

// What lies within half degrees of a height: for places that take a
// candidate's by that, for all others by the odds of the pitch bins.
HeightShares SharesOfHeight(const std::array<float, LookPitchBinCount> &pitchShares, const Candidates &candidates,
    float pitch, float half) {
    float drawn = 0.0f;
    for (std::size_t bin = 0; bin < pitchShares.size(); bin++) {
        const float inside = std::min(pitch + half, PitchEdges[bin + 1]) - std::max(pitch - half, PitchEdges[bin]);
        drawn += pitchShares[bin] * std::max(inside, 0.0f) / (PitchEdges[bin + 1] - PitchEdges[bin]);
    }

    HeightShares heights;
    heights.fill(drawn);
    for (int candidate = 0; candidate < LookCandidateCount; candidate++) {
        const auto index = static_cast<std::size_t>(candidate);
        if (candidates.present[index] && HasPitch(candidate)) {
            heights[LookYawBinCount + index] =
                NormalShareNear(pitch - candidates.pitch[index], half, NearPitchDegrees);
        }
    }

    return heights;
}

// How much likelier than here, where the view is, an enemy comes into sight at the
// likeliest of the threat places, the enemies out of sight and the middle of the likeliest bin.
// shareAt tells how much a direction counts, by its yaw from the view and its pitch in the world.
template <typename ShareAt>
float BetterElsewhere(const Shares &expected, const Candidates &candidates, float here, const ShareAt &shareAt) {
    float best = here;
    const auto weigh = [&](float yaw, float pitch) {
        const float near = ShareNear(expected, candidates, yaw, ViewDegrees);
        // Where it would not count more even with nothing before it, it need not be asked.
        if (near > best) {
            best = std::max(best, near * shareAt(yaw, pitch));
        }
    };
    const auto likeliest = std::max_element(expected.begin(), expected.begin() + LookYawBinCount) - expected.begin();
    weigh(MiddleOf(static_cast<int>(likeliest)), 0.0f);
    for (int candidate = LookThreat; candidate < LookWay; candidate++) {
        const auto index = static_cast<std::size_t>(candidate);
        if (candidates.present[index]) {
            weigh(candidates.yaw[index], candidates.pitch[index]);
        }
    }

    return best - here;
}

// The chance that an enemy comes into sight in each bin of directions from the view, adding up to 1.
using SightShares = std::array<float, SightBinCount>;

// The middle of a bin of sights, from the view.
float SightMiddle(int bin) {
    return -HalfCircle + SightBinDegrees * (static_cast<float>(bin) + 0.5f);
}

// The part of sights within half degrees of a direction from the view.
float SightsNear(const SightShares &sights, float yaw, float half) {
    float near = 0.0f;
    for (int bin = 0; bin < SightBinCount; bin++) {
        const float inside = 0.5f * SightBinDegrees + half - std::fabs(Wrap(yaw - SightMiddle(bin)));
        const float covered = std::clamp(inside, 0.0f, std::min(SightBinDegrees, 2.0f * half));
        near += sights[static_cast<std::size_t>(bin)] * covered;
    }

    return near / SightBinDegrees;
}

// How much a place in a direction from the view counts next to one straight ahead.
float Reached(float yaw, float reach) {
    return reach > 0.0f ? std::exp(-std::fabs(yaw) / reach) : 1.0f;
}

// As the other, of sights: at the middle of the bin that counts most. shareAt tells how much a direction
// from the view does.
template <typename ShareAt>
float BetterElsewhere(const SightShares &sights, float here, float reach, const ShareAt &shareAt) {
    float best = here;
    for (int bin = 0; bin < SightBinCount; bin++) {
        const float middle = SightMiddle(bin);
        const float near = SightsNear(sights, middle, ViewDegrees) * Reached(middle, reach);
        // Where it would not count more even with nothing before it, it need not be asked.
        if (near > best) {
            best = std::max(best, near * shareAt(middle));
        }
    }

    return best - here;
}

// How much of its pull another place has on a look that has lasted so long.
float SetIn(float age, float patience) {
    return patience > 0.0f ? -std::expm1(-age / patience) : 1.0f;
}

// Where a look may go next.
struct NextLook {
    float yaw = 0.0f;       // from the view
    float pitch = 0.0f;     // of the world
    int candidate = -1;
};

// Draws all it might need every time, so that the draws after it do not depend on what was drawn.
NextLook DrawLook(const Shares &odds, const float *pitchLogits, const Candidates &candidates, float spread,
    Random &random) {
    // People hardly look higher or lower.
    constexpr float SteepestLook = 45.0f;
    constexpr float MaxLookPitch = 80.0f;
    const int place = DrawIndex(odds.data(), LookPlaceCount, random.Uniform());
    const float aside = DrawNormal(random);
    const float withinYawBin = random.Uniform();
    const int pitchBin = DrawClass<LookPitchBinCount>(pitchLogits, random);
    const float withinPitchBin = random.Uniform();
    const float above = DrawNormal(random);

    NextLook look;
    const auto edge = static_cast<std::size_t>(pitchBin);
    look.pitch = PitchEdges[edge] + (PitchEdges[edge + 1] - PitchEdges[edge]) * withinPitchBin;
    if (pitchBin == 0) {
        look.pitch = -SteepestLook;
    } else if (pitchBin == LookPitchBinCount - 1) {
        look.pitch = SteepestLook;
    }

    if (place < LookYawBinCount) {
        look.yaw = -HalfCircle + (static_cast<float>(place) + withinYawBin) * YawBinDegrees;
    } else {
        look.candidate = CandidateOf(place);
        const auto index = static_cast<std::size_t>(look.candidate);
        look.yaw = candidates.yaw[index] + aside * spread * KindDegrees[static_cast<std::size_t>(KindOf(place))];
        if (TakesPitch(place)) {
            look.pitch = candidates.pitch[index] + above * spread * NearPitchDegrees;
        }
    }

    look.yaw = Wrap(look.yaw);
    look.pitch = std::clamp(look.pitch, -MaxLookPitch, MaxLookPitch);
    return look;
}

// Has a share of the drawn looks go to where sights expect an enemy instead, at the height at which
// enemies show up there. Draws the same every time too.
void GoToSight(const SightShares &expected, const Sights &sights, float share, float viewYaw, Random &random,
    NextLook &look) {
    const bool goes = random.Uniform() < share;
    const int bin = DrawIndex(expected.data(), SightBinCount, random.Uniform());
    const float within = random.Uniform();
    if (!goes) {
        return;
    }

    look.yaw = Wrap(-HalfCircle + (static_cast<float>(bin) + within) * SightBinDegrees);
    look.candidate = -1;
    sights.PitchAt(viewYaw + look.yaw, look.pitch);
}

// The part of a turn done after a share of its time: people's hands start and stop smoothly.
float TurnDone(float share) {
    share = std::clamp(share, 0.0f, 1.0f);
    return share * share * share * (10.0f - 15.0f * share + 6.0f * share * share);
}

constexpr float MaxDraws = 64.0f;

// How much where an enemy comes into sight counts, by how likely one does at all.
float CountOfEnemies(const IntentOutputs &enemies, float sure) {
    const float chance = 1.0f / (1.0f + std::exp(-enemies[IntentOutputChance]));
    return std::min(chance / sure, 1.0f);
}

// Fills use from a file's values; false if looks cannot be drawn so.
bool ReadUse(const std::array<float, LookUseCount> &values, LookUse &use) {
    constexpr struct {
        float least;
        float most;
    } Ranges[LookUseCount] = { { 0.01f, 100.0f }, { 0.0f, 10.0f }, { 0.0f, 10.0f }, { 0.1f, 180.0f },
        { 0.1f, 1000.0f }, { 0.0f, 100.0f }, { 1.0f, MaxDraws }, { 0.0f, 1.0f } };
    for (std::size_t index = 0; index < values.size(); index++) {
        if (values[index] < Ranges[index].least || values[index] > Ranges[index].most) {
            return false;
        }
    }

    use = { values[0], values[1], values[2], values[3], values[4], values[5], static_cast<int>(values[6]),
        values[7] };
    return static_cast<float>(use.draws) == values[6];
}

// The same of what is set for maps with sights.
bool ReadUse(const std::array<float, SightUseCount> &values, SightUse &use) {
    constexpr struct {
        float least;
        float most;
    } Ranges[SightUseCount] = { { 0.0f, 1.0f }, { 0.0f, 10.0f }, { 0.0f, 10000.0f }, { 0.0f, 10.0f }, { 0.0f, 100.0f },
        { 1.0f, MaxDraws } };
    for (std::size_t index = 0; index < values.size(); index++) {
        if (values[index] < Ranges[index].least || values[index] > Ranges[index].most) {
            return false;
        }
    }

    use = { values[0], values[1], values[2], values[3], values[4], static_cast<int>(values[5]) };
    return static_cast<float>(use.draws) == values[5];
}

} // namespace

bool SeesWall(const Bsp &map, const Vec3 &eye, const LookDirection &direction) {
    const float yaw = direction.yaw * DegreesToRadians;
    const float pitch = direction.pitch * DegreesToRadians;
    const float level = std::cos(pitch);
    const Vec3 ahead(level * std::cos(yaw), level * std::sin(yaw), -std::sin(pitch));
    return map.Trace(eye, eye + ahead * WallUnits, Hull::Point, TraceMask::Vision).fraction < 1.0f;
}

LookState LookState::At(const LookDirection &view) {
    // A turn that is long over.
    constexpr float LongAgo = 9.0f;
    constexpr float ShortTurn = 0.1f;
    LookState state;
    state.target = view;
    state.start = view;
    state.elapsed = LongAgo;
    state.duration = ShortTurn;
    return state;
}

bool IntentModel::Load(const std::uint8_t *data, std::size_t size, std::string &error) {
    *this = IntentModel();
    if (data == nullptr || size < sizeof(IntentMagic) || std::memcmp(data, IntentMagic, sizeof(IntentMagic)) != 0) {
        error = "not a file of looks";
        return false;
    }

    ValueReader reader(data + sizeof(IntentMagic), size - sizeof(IntentMagic));
    const std::uint32_t version = reader.U32();
    if (version < FirstIntentFileVersion || version > IntentFileVersion) {
        error = "unsupported version of a file of looks";
        return false;
    }

    // Looks are only valid for the features and the outputs they learned with.
    for (const std::uint32_t expected : { FeatureVersion, static_cast<std::uint32_t>(IntentInputCount),
             static_cast<std::uint32_t>(IntentOutputCount), static_cast<std::uint32_t>(LookCandidateCount),
             static_cast<std::uint32_t>(LookYawBinCount), static_cast<std::uint32_t>(LookPitchBinCount),
             static_cast<std::uint32_t>(LookTurnBinCount) }) {
        if (reader.U32() != expected) {
            error = "the looks were learned for different features";
            return false;
        }
    }

    IntentModel loaded;
    if (!reader.Floats(loaded.m_turnCurve.data(), loaded.m_turnCurve.size())
        || !reader.Floats(loaded.m_turnEdges.data(), loaded.m_turnEdges.size())) {
        error = "truncated or non-finite times of turns";
        return false;
    }

    std::array<float, LookUseCount> use {};
    const std::size_t useCount = version >= FirstChanceFileVersion ? LookUseCount : FirstLookUseCount;
    if (version >= FirstUseFileVersion
        && (!reader.Floats(use.data(), useCount) || !ReadUse(use, loaded.m_use))) {
        error = "truncated or impossible settings of looks";
        return false;
    }

    constexpr auto Inputs = static_cast<std::uint32_t>(IntentInputCount);
    constexpr auto Outputs = static_cast<std::uint32_t>(IntentOutputCount);
    const char *wrong = loaded.m_looker.Read(reader, Inputs, Outputs);
    wrong = wrong != nullptr ? wrong : loaded.m_expecter.Read(reader, Inputs, Outputs);
    if (wrong == nullptr && version >= FirstHandFileVersion) {
        wrong = loaded.m_hand.Read(reader);
    }

    if (wrong == nullptr && version >= FirstSightFileVersion) {
        wrong = loaded.ReadSights(reader);
    }

    if (wrong != nullptr) {
        error = wrong;
        return false;
    }

    if (!reader.AtEnd()) {
        error = "unexpected data after the looks";
        return false;
    }

    *this = std::move(loaded);
    return true;
}

const char *IntentModel::ReadSights(ValueReader &reader) {
    constexpr std::uint32_t MostMaps = 256;
    const std::uint32_t maps = reader.U32();
    if (reader.Short() || maps > MostMaps) {
        return "truncated or too many maps of sights";
    }

    if (maps == 0) {
        return nullptr;
    }

    std::array<float, SightUseCount> use {};
    if (!reader.Floats(use.data(), use.size()) || !ReadUse(use, m_sightUse)) {
        return "truncated or impossible settings of sights";
    }

    const char *wrong = m_watcher.Read(reader, static_cast<std::uint32_t>(IntentInputCount + SightInputCount),
        static_cast<std::uint32_t>(SightBinCount));
    for (std::uint32_t map = 0; wrong == nullptr && map < maps; map++) {
        m_sightMaps.emplace_back();
        wrong = m_sightMaps.back().Read(reader);
    }

    return wrong;
}

const SightMap *IntentModel::SightsOf(std::uint32_t mapCrc) const {
    const auto found = std::find_if(m_sightMaps.begin(), m_sightMaps.end(),
        [mapCrc](const SightMap &map) { return map.MapCrc() == mapCrc; });
    return found != m_sightMaps.end() ? &*found : nullptr;
}

std::array<float, SightBinCount> IntentModel::ExpectSights(const std::array<float, IntentInputCount> &inputs,
    const Sights &sights, float yaw) const {
    std::array<float, IntentInputCount + SightInputCount> told;
    std::copy(inputs.begin(), inputs.end(), told.begin());
    sights.Turned(yaw, told.data() + inputs.size());
    std::array<float, SightBinCount> logits;
    m_watcher.Run(told.data(), logits.data());
    return SharesOf<SightBinCount>(logits.data());
}

void IntentModel::Evaluate(const Features &features, const LookDirection &view, const LookState &state,
    bool publicStyle, IntentOutputs &looks, IntentOutputs &enemies) const {
    assert(Loaded());
    Inputs inputs;
    FillInputs(features, view, state, FindCandidates(features, view, state), publicStyle, inputs);
    m_looker.Run(inputs.data(), looks.data());
    m_expecter.Run(inputs.data(), enemies.data());
}

float IntentModel::TurnSeconds(int bin, float angle, float uniform) const {
    // How far the outermost tenths of turns reach beyond their inner edge, in the logarithm.
    constexpr float Tail = 0.35f;
    // The angle, in degrees, at which a turn's time starts to grow with it.
    constexpr float EasyDegrees = 4.0f;
    const auto index = static_cast<std::size_t>(bin);
    const float low = bin == 0 ? m_turnEdges.front() - Tail : m_turnEdges[index - 1];
    const float high = bin == LookTurnBinCount - 1 ? m_turnEdges.back() + Tail : m_turnEdges[index];
    const float difficulty = std::log2(1.0f + angle / EasyDegrees);
    const float usual = (m_turnCurve[0] * difficulty + m_turnCurve[1]) * difficulty + m_turnCurve[2];
    // Whatever the file says, a turn takes some time, and it ends.
    constexpr float ShortestTurn = 0.001f;
    constexpr float LongestTurn = 60.0f;
    return std::clamp(std::exp(usual + low + (high - low) * uniform), ShortestTurn, LongestTurn);
}

LookStep IntentModel::Advance(const Features &features, const LookDirection &view, const LookDirection &rest,
    float seconds, const LookSettings &settings, Random &random, LookState &state, const Sights *sights,
    const WallsAround *walls) const {
    assert(Loaded() && (sights == nullptr || m_watcher.Loaded()));
    const Candidates candidates = FindCandidates(features, view, state);
    IntentOutputs looks;
    Inputs inputs;
    FillInputs(features, view, state, candidates, settings.publicStyle, inputs);
    m_looker.Run(inputs.data(), looks.data());

    // A place that is looked at moves as one walks, but one that jumps is another.
    if (state.candidate >= 0 && candidates.present[static_cast<std::size_t>(state.candidate)]) {
        const float yaw = view.yaw + candidates.yaw[static_cast<std::size_t>(state.candidate)];
        const float moved = Wrap(yaw - state.candidateYaw);
        if (std::fabs(moved) < settings.followDegrees) {
            state.target.yaw += moved;
            state.candidateYaw = yaw;
        } else if (!settings.followAgain) {
            state.candidate = -1;
        }
    }

    // No look is left before the view came there, or should have a while ago.
    constexpr float ArrivedDegrees = 4.0f;
    constexpr float LatestSeconds = 0.6f;
    const float off = std::hypot(Wrap(state.target.yaw - rest.yaw), state.target.pitch - rest.pitch);
    const bool ready = state.elapsed >= state.duration
        && (off < ArrivedDegrees || state.elapsed > state.duration + LatestSeconds);

    // Leaving is a chance a second. Looking where an enemy may come out it is
    // lower, and higher the likelier one comes out elsewhere.
    constexpr float MinLogRate = -12.0f;
    constexpr float MaxLogRate = 4.0f;
    constexpr float LeastElsewhere = 0.2f;
    constexpr float LeastFactor = 0.1f;
    constexpr float MostFactor = 3.0f;
    IntentOutputs enemies;
    Shares expected {};
    const auto expect = [&]() {
        m_expecter.Run(inputs.data(), enemies.data());
        expected = PlaceOdds(enemies, candidates, ModelTemperature);
        const float total = std::accumulate(expected.begin(), expected.end(), 0.0f);
        for (float &odds : expected) {
            odds /= total;
        }
    };
    // With sights the larger network says where, and only when it matters. It always names a place too: how likely an
    // enemy comes at all the other says for both.
    const bool asksChance = m_use.sure > 0.0f;
    SightShares sighted {};
    if (sights == nullptr || (ready && asksChance)) {
        expect();
    }

    if (sights != nullptr && ready) {
        sighted = ExpectSights(inputs, *sights, view.yaw);
    }

    // How much the chance that an enemy comes into sight in a direction counts. The sights go by cells of the map
    // and do not know that a wall stands before these eyes. With this share bots that stand turn from a wall to a
    // free side .49 times a second, as people in recordings do (.48); without it .23 times, and half of the looks
    // that they leave a wall for go to a wall again.
    static constexpr float WallShare = 0.03f;
    const auto shareAt = [walls](const LookDirection &direction) {
        return walls != nullptr && SeesWall(*walls->map, walls->eye, direction) ? WallShare : 1.0f;
    };
    const float counts = ready && asksChance ? CountOfEnemies(enemies, m_use.sure) : 1.0f;
    float rate = 0.0f;
    if (ready) {
        const float here = shareAt(view)
            * (sights != nullptr ? SightsNear(sighted, 0.0f, ViewDegrees)
                                 : ShareNear(expected, candidates, 0.0f, ViewDegrees));
        const float elsewhere = std::max(LeastElsewhere, 1.0f - here) / (1.0f - LeastElsewhere);
        const float factor = std::clamp(elsewhere, LeastFactor, MostFactor);
        // Not every library's power of 1 is the number to the last bit, and files without a chance play as before.
        rate = std::exp(std::clamp(looks[IntentOutputLeave], MinLogRate, MaxLogRate))
            * (counts < 1.0f ? std::pow(factor, counts) : factor);
        if (sights != nullptr) {
            const float better = BetterElsewhere(sighted, here, m_sightUse.reach, [&](float yaw) {
                LookDirection side { view.yaw + yaw, 0.0f };
                sights->PitchAt(side.yaw, side.pitch);
                return shareAt(side);
            });
            rate += m_sightUse.pull * counts * better * SetIn(state.age, m_sightUse.patience);
        } else if (m_use.pull > 0.0f) {
            const float better = BetterElsewhere(expected, candidates, here, [&](float yaw, float pitch) {
                return shareAt({ view.yaw + yaw, pitch });
            });
            rate += m_use.pull * counts * better;
        }
    }

    LookStep step;
    step.left = random.Uniform() < -std::expm1(-rate * seconds) && ready;
    if (step.left) {
        if (sights != nullptr && !asksChance) {
            expect();
        }

        // One of several draws, by how likely an enemy comes out there.
        constexpr float LeastWorth = 0.001f;
        const float *pitches = looks.data() + IntentOutputPitch;
        const Shares odds = PlaceOdds(looks, candidates, m_use.temperature);
        const auto expectedPitches = SharesOf<LookPitchBinCount>(enemies.data() + IntentOutputPitch);
        const auto worth = [&](const NextLook &look) {
            const HeightShares heights = SharesOfHeight(expectedPitches, candidates, look.pitch, m_use.nearPitch);
            float near = ShareNear(expected, candidates, look.yaw, m_use.nearYaw, &heights);
            if (sights != nullptr) {
                // The network of sights says nothing of heights: the part at this one is the other's.
                const float any = ShareNear(expected, candidates, look.yaw, m_use.nearYaw);
                near = any > 0.0f ? SightsNear(sighted, look.yaw, m_use.nearYaw) * near / any : 0.0f;
                near *= Reached(look.yaw, m_sightUse.reach);
            }

            const float expect = sights != nullptr ? m_sightUse.expect : m_use.expect;
            near *= shareAt({ view.yaw + look.yaw, look.pitch });
            return std::pow(std::max(near, LeastWorth), expect * counts);
        };
        const auto drawNext = [&]() {
            NextLook look = DrawLook(odds, pitches, candidates, m_use.spread, random);
            if (sights != nullptr) {
                GoToSight(sighted, *sights, m_sightUse.share * counts, view.yaw, random, look);
            }

            return look;
        };
        NextLook next = drawNext();
        float worths = worth(next);
        const int draws = sights != nullptr ? m_sightUse.draws : m_use.draws;
        for (int draw = 1; draw < draws; draw++) {
            const NextLook other = drawNext();
            const float value = worth(other);
            worths += value;
            if (random.Uniform() * worths < value) {
                next = other;
            }
        }

        state.past[1] = state.past[0];
        state.past[0] = state.target;
        state.pastSeconds[1] = state.pastSeconds[0];
        state.pastSeconds[0] = std::min(state.age, MaxAge);
        state.pastCount = std::min(state.pastCount + 1, LookPastCount);
        state.start = rest;
        state.target = { view.yaw + next.yaw, next.pitch };
        const bool follows = next.candidate >= 0 && !IsPast(next.candidate)
            && (next.candidate != LookVelocity || settings.followVelocity);
        state.candidate = follows ? next.candidate : -1;
        state.candidateYaw = follows ? view.yaw + candidates.yaw[static_cast<std::size_t>(next.candidate)] : 0.0f;
        state.elapsed = 0.0f;
        state.age = 0.0f;
        const int turnBin = DrawClass<LookTurnBinCount>(looks.data() + IntentOutputTurn, random);
        const float angle = std::hypot(state.target.yaw - rest.yaw, state.target.pitch - rest.pitch);
        state.duration = TurnSeconds(turnBin, angle, random.Uniform());
    }

    const float done = TurnDone((state.elapsed + seconds) / state.duration);
    step.view.yaw = state.start.yaw + (state.target.yaw - state.start.yaw) * done;
    step.view.pitch = state.start.pitch + (state.target.pitch - state.start.pitch) * done;
    state.elapsed += seconds;
    state.age = state.elapsed > state.duration ? state.age + seconds : 0.0f;
    return step;
}

} // namespace cse::botbrain
