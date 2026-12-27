#include "intent.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <numeric>
#include <utility>

#include "little_endian.h"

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
float BetterElsewhere(const Shares &expected, const Candidates &candidates, float here) {
    const auto likeliest = std::max_element(expected.begin(), expected.begin() + LookYawBinCount) - expected.begin();
    float best = std::max(here, ShareNear(expected, candidates, MiddleOf(static_cast<int>(likeliest)), ViewDegrees));
    for (int candidate = LookThreat; candidate < LookWay; candidate++) {
        const auto index = static_cast<std::size_t>(candidate);
        if (candidates.present[index]) {
            best = std::max(best, ShareNear(expected, candidates, candidates.yaw[index], ViewDegrees));
        }
    }

    return best - here;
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

// The part of a turn done after a share of its time: people's hands start and stop smoothly.
float TurnDone(float share) {
    share = std::clamp(share, 0.0f, 1.0f);
    return share * share * share * (10.0f - 15.0f * share + 6.0f * share * share);
}

// Fills use from a file's values; false if looks cannot be drawn so.
bool ReadUse(const std::array<float, LookUseCount> &values, LookUse &use) {
    constexpr float MaxDraws = 64.0f;
    constexpr struct {
        float least;
        float most;
    } Ranges[LookUseCount] = { { 0.01f, 100.0f }, { 0.0f, 10.0f }, { 0.0f, 10.0f }, { 0.1f, 180.0f },
        { 0.1f, 1000.0f }, { 0.0f, 100.0f }, { 1.0f, MaxDraws } };
    for (std::size_t index = 0; index < values.size(); index++) {
        if (values[index] < Ranges[index].least || values[index] > Ranges[index].most) {
            return false;
        }
    }

    use = { values[0], values[1], values[2], values[3], values[4], values[5], static_cast<int>(values[6]) };
    return static_cast<float>(use.draws) == values[6];
}

// Reads a file's values in order; at its end it gives zeros and says so.
class Reader {
public:
    Reader(const std::uint8_t *data, std::size_t size) : m_data(data), m_size(size) {
    }

    std::uint32_t U32() {
        if (!Take(1)) {
            return 0;
        }

        const std::uint32_t value = ReadU32(m_data + m_position);
        m_position += sizeof(value);
        return value;
    }

    // Reads count floats; false at the file's end or if one is not finite.
    bool Floats(float *values, std::size_t count) {
        if (!Take(count)) {
            return false;
        }

        bool finite = true;
        for (std::size_t index = 0; index < count; index++) {
            values[index] = ReadF32(m_data + m_position);
            m_position += sizeof(float);
            finite = finite && std::isfinite(values[index]);
        }

        return finite;
    }

    // Makes room only for what the file holds.
    bool Floats(std::vector<float> &values, std::size_t count) {
        if (!Take(count)) {
            return false;
        }

        values.resize(count);
        return Floats(values.data(), count);
    }

    bool AtEnd() const {
        return !m_short && m_position == m_size;
    }

private:
    bool Take(std::size_t values) {
        m_short = m_short || values > (m_size - m_position) / sizeof(float);
        return !m_short;
    }

    const std::uint8_t *m_data;
    std::size_t m_size;
    std::size_t m_position = 0;
    bool m_short = false;
};

} // namespace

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

    Reader reader(data + sizeof(IntentMagic), size - sizeof(IntentMagic));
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
    if (version > FirstIntentFileVersion
        && (!reader.Floats(use.data(), use.size()) || !ReadUse(use, loaded.m_use))) {
        error = "truncated or impossible settings of looks";
        return false;
    }

    std::vector<float> rows;
    for (Network *network : { &loaded.m_looker, &loaded.m_expecter }) {
        if (!reader.Floats(network->mean, IntentInputCount) || !reader.Floats(network->scale, IntentInputCount)) {
            error = "truncated or non-finite normalization of looks";
            return false;
        }

        const std::uint32_t layerCount = reader.U32();
        if (layerCount == 0 || layerCount > MaxModelLayers) {
            error = "unsupported layer count of looks";
            return false;
        }

        std::uint32_t inputs = static_cast<std::uint32_t>(IntentInputCount);
        for (std::uint32_t index = 0; index < layerCount; index++) {
            DenseLayer layer;
            layer.inputs = reader.U32();
            layer.outputs = reader.U32();
            const bool last = index + 1 == layerCount;
            if (layer.inputs != inputs || layer.outputs == 0 || layer.outputs > MaxModelWidth
                || (last && layer.outputs != static_cast<std::uint32_t>(IntentOutputCount))) {
                error = "layer sizes of looks do not chain";
                return false;
            }

            if (!reader.Floats(rows, static_cast<std::size_t>(layer.inputs) * layer.outputs)
                || !reader.Floats(layer.bias, layer.outputs)) {
                error = "truncated or non-finite weights of looks";
                return false;
            }

            layer.SetWeights(rows);
            inputs = layer.outputs;
            network->layers.push_back(std::move(layer));
        }
    }

    if (!reader.AtEnd()) {
        error = "unexpected data after the looks";
        return false;
    }

    *this = std::move(loaded);
    return true;
}

void IntentModel::Run(const Network &network, const Inputs &inputs, IntentOutputs &outputs) {
    // Two layers' worth of activations, at most 32 KiB of stack.
    std::array<float, MaxModelWidth> first;
    std::array<float, MaxModelWidth> second;
    static_assert(IntentInputCount <= static_cast<int>(MaxModelWidth));
    float *current = first.data();
    float *next = second.data();
    for (std::size_t index = 0; index < inputs.size(); index++) {
        current[index] = (inputs[index] - network.mean[index]) * network.scale[index];
    }

    for (std::size_t index = 0; index < network.layers.size(); index++) {
        const DenseLayer &layer = network.layers[index];
        const bool hidden = index + 1 < network.layers.size();
        std::fill(next, next + layer.outputs, 0.0f);
        layer.AddInputs(0, layer.inputs, current, next);
        for (std::size_t output = 0; output < layer.outputs; output++) {
            const float sum = next[output] + layer.bias[output];
            next[output] = hidden ? std::max(sum, 0.0f) : sum;
        }

        std::swap(current, next);
    }

    std::copy(current, current + IntentOutputCount, outputs.begin());
}

void IntentModel::Evaluate(const Features &features, const LookDirection &view, const LookState &state,
    bool publicStyle, IntentOutputs &looks, IntentOutputs &enemies) const {
    assert(Loaded());
    Inputs inputs;
    FillInputs(features, view, state, FindCandidates(features, view, state), publicStyle, inputs);
    Run(m_looker, inputs, looks);
    Run(m_expecter, inputs, enemies);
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
    float seconds, const LookSettings &settings, Random &random, LookState &state) const {
    assert(Loaded());
    const Candidates candidates = FindCandidates(features, view, state);
    IntentOutputs looks;
    IntentOutputs enemies;
    Evaluate(features, view, state, settings.publicStyle, looks, enemies);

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
    Shares expected = PlaceOdds(enemies, candidates, ModelTemperature);
    const float total = std::accumulate(expected.begin(), expected.end(), 0.0f);
    for (float &odds : expected) {
        odds /= total;
    }

    float rate = 0.0f;
    if (ready) {
        const float here = ShareNear(expected, candidates, 0.0f, ViewDegrees);
        const float elsewhere = std::max(LeastElsewhere, 1.0f - here) / (1.0f - LeastElsewhere);
        rate = std::exp(std::clamp(looks[IntentOutputLeave], MinLogRate, MaxLogRate))
            * std::clamp(elsewhere, LeastFactor, MostFactor);
        if (m_use.pull > 0.0f) {
            rate += m_use.pull * BetterElsewhere(expected, candidates, here);
        }
    }

    LookStep step;
    step.left = random.Uniform() < -std::expm1(-rate * seconds) && ready;
    if (step.left) {
        // One of several draws, by how likely an enemy comes out there.
        constexpr float LeastWorth = 0.001f;
        const float *pitches = looks.data() + IntentOutputPitch;
        const Shares odds = PlaceOdds(looks, candidates, m_use.temperature);
        const auto expectedPitches = SharesOf<LookPitchBinCount>(enemies.data() + IntentOutputPitch);
        const auto worth = [&](const NextLook &look) {
            const HeightShares heights = SharesOfHeight(expectedPitches, candidates, look.pitch, m_use.nearPitch);
            const float near = ShareNear(expected, candidates, look.yaw, m_use.nearYaw, &heights);
            return std::pow(std::max(near, LeastWorth), m_use.expect);
        };
        NextLook next = DrawLook(odds, pitches, candidates, m_use.spread, random);
        float worths = worth(next);
        for (int draw = 1; draw < m_use.draws; draw++) {
            const NextLook other = DrawLook(odds, pitches, candidates, m_use.spread, random);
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
