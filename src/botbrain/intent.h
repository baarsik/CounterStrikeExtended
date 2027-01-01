#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "features.h"
#include "hand.h"
#include "model.h"
#include "scaled_network.h"
#include "sights.h"

namespace cse::botbrain {

// Held looks, which bots have by default (bot_brain_looks 2). A policy draws every turn
// anew and so has no look that lasts. A file of looks ("BBINTENT", version 4,
// from tools/botbrain_intent.py) holds two networks that learned: one from people
// when a look is left, where the next one goes and how long the turn there
// takes, the other where an enemy will come into sight and how likely one does at all;
// and the HandModel that turns the view there. For the maps it holds a SightMap of, a third
// network says where an enemy will come into sight, told that map's sights. What follows must
// do as the class Looks of that tool; docs/bot-brain.md has the layout.
constexpr std::uint32_t IntentFileVersion = 4;
// Files of version 1, without a LookUse, and those without a hand, or without the chance that an enemy comes into
// sight and sights, are read too and give the looks they gave.
constexpr std::uint32_t FirstIntentFileVersion = 1;
constexpr std::uint32_t FirstUseFileVersion = 2;
constexpr std::uint32_t FirstHandFileVersion = 3;
constexpr std::uint32_t FirstChanceFileVersion = 4;
constexpr std::uint32_t FirstSightFileVersion = 4;

// What a look may go to besides a bare direction.
enum LookCandidate : int {
    LookThreat = 0,         // the ThreatPlaceCount places where enemies show up
    LookEnemy = 3,          // the first LookEnemyCount enemies known but out of sight
    LookWay = 5,
    LookGoalPoint = 6,
    LookVelocity = 7,
    LookLast = 8,           // the look before this one
    LookBefore = 9,         // and the one before that
    LookMate = 10,
    LookCandidateCount = 11,
};
constexpr int LookEnemyCount = LookWay - LookEnemy;
static_assert(LookEnemy - LookThreat == ThreatPlaceCount);

// Output layout: logits of where the next look goes (bins of yaw around the
// view, then every candidate in each of the LookKindCount ways to look at
// one), of its pitch and of how the turn's time compares to the usual, and the
// logarithm of the chance a second that the look is left. In its place the
// network of enemies gives the logit of the chance that one comes into sight
// within 3 s; where LookUse::sure is 0 it means nothing there.
constexpr int LookYawBinCount = 36;
constexpr int LookKindCount = 3;
constexpr int LookPlaceCount = LookYawBinCount + LookKindCount * LookCandidateCount;
constexpr int LookPitchBinCount = 15;
constexpr int LookTurnBinCount = 10;
constexpr int IntentOutputPitch = LookPlaceCount;
constexpr int IntentOutputTurn = IntentOutputPitch + LookPitchBinCount;
constexpr int IntentOutputLeave = IntentOutputTurn + LookTurnBinCount;
constexpr int IntentOutputChance = IntentOutputLeave;
constexpr int IntentOutputCount = IntentOutputLeave + 1;

// Input layout: the features, the time held in three forms, how long the two
// looks before were and the style, then the candidates in their order.
constexpr int LookPastCount = 2;
constexpr int LookPastInputs = 4;
constexpr int LookPlaceInputs = 6;
constexpr int IntentInputCount = FeatureCount + 3 + LookPastCount + 1 + LookPastCount * LookPastInputs
    + (LookCandidateCount - LookPastCount) * LookPlaceInputs;

using IntentOutputs = std::array<float, IntentOutputCount>;

// A direction in the world, in degrees as a view's: yaw to the left, pitch down.
struct LookDirection {
    float yaw = 0.0f;
    float pitch = 0.0f;
};

// The look a bot holds or turns to.
struct LookState {
    // A look at where the view rests now, as at the start of a life.
    static LookState At(const LookDirection &view);

    LookDirection target;
    // The view as the turn to it began, the seconds since and those the turn takes.
    LookDirection start;
    float elapsed = 0.0f;
    float duration = 0.0f;
    // Seconds held since the turn ended.
    float age = 0.0f;
    // The looks before, the latest first, and how long each was held.
    std::array<LookDirection, LookPastCount> past {};
    std::array<float, LookPastCount> pastSeconds {};
    int pastCount = 0;
    // The LookCandidate the look goes along with as the bot walks, -1 for
    // none, and the world yaw that it had when it last did.
    int candidate = -1;
    float candidateYaw = 0.0f;
};

struct LookSettings {
    // Whether to look as players on public servers do rather than as professionals.
    bool publicStyle = false;
    // Whether a look where the bot moves turns as the bot's movement does.
    bool followVelocity = true;
    // A look at a place goes along with it unless the place moves this many degrees between two decisions.
    float followDegrees = 8.0f;
    // Whether it goes along again once a place that moved farther is back within followDegrees of where it was.
    bool followAgain = true;
};

// How looks are drawn from what the networks say. A file holds these in this
// order as f32; the defaults are those of files of version 1.
struct LookUse {
    float temperature = 0.7f;
    // The part of the usual distance by which a look misses the place it goes to.
    float spread = 1.0f;
    // The power to which the chance that an enemy comes into sight there weighs where to look.
    float expect = 1.0f;
    // In where to look, that chance is the one within so many degrees to either side, and up and down.
    float nearYaw = 10.0f;
    float nearPitch = 1000.0f;
    // How much sooner, a second, a look is left for a place where an enemy is
    // certain rather than out of the question.
    float pull = 0.0f;
    // One of so many looks is taken.
    int draws = 8;
    // The chance that an enemy comes into sight at all from which on it counts
    // in full where, both in where to look and in when to leave; below it in
    // proportion. 0: always in full. Where was learned from the last seconds
    // before first sights: before a round, when no enemy comes, bots looked back
    // and forth between likely places 120 times in 10 minutes, people 28 to 73.
    float sure = 0.0f;
};
constexpr int LookUseCount = 8;
// Files before FirstChanceFileVersion end with the draws.
constexpr int FirstLookUseCount = 7;

// How looks are drawn on a map whose sights the file holds, six f32 in this order.
struct SightUse {
    // The part of the draws that go where the network of sights expects an enemy rather than where people look.
    float share = 0.0f;
    // A look is drawn elsewhere the more the longer it has lasted, by one minus e to the power of its seconds over
    // these: without it the view goes back and forth between places that are about as likely.
    float patience = 0.0f;
    // A place so many degrees from the view counts for less by e, as it takes a turn to get there; 0 for no less.
    float reach = 0.0f;
    // Instead of those of LookUse.
    float expect = 1.0f;
    float pull = 0.0f;
    int draws = 8;
};
constexpr int SightUseCount = 6;

// Within this many units of the eyes a wall is what someone faces, not what they look past.
constexpr float WallUnits = 150.0f;

// Whether something of the map that hides what is behind it is within WallUnits of an eye in this direction.
bool SeesWall(const Bsp &map, const Vec3 &eye, const LookDirection &direction);

// The walls around a bot that looks past them.
struct WallsAround {
    const Bsp *map = nullptr;
    Vec3 eye;
};

struct LookStep {
    // Where the view should be at the next decision, without a hand.
    LookDirection view;
    // Whether the look before was left just now.
    bool left = false;
};

class IntentModel {
public:
    // Reads a file of looks from memory; on failure the model stays empty.
    bool Load(const std::uint8_t *data, std::size_t size, std::string &error);

    bool Loaded() const {
        return m_looker.Loaded();
    }

    const LookUse &Use() const {
        return m_use;
    }

    // The hand that turns the view to looks and holds it there, or null: then it goes as LookStep says.
    const HandModel *Hand() const {
        return m_hand.Loaded() ? &m_hand : nullptr;
    }

    // What both networks say of a bot with this view and look: where it looks
    // next, and where it should expect an enemy.
    void Evaluate(const Features &features, const LookDirection &view, const LookState &state, bool publicStyle,
        IntentOutputs &looks, IntentOutputs &enemies) const;

    // What the file knows of where enemies come into sight on a map, or null.
    const SightMap *SightsOf(std::uint32_t mapCrc) const;

    // Goes on with the look for the seconds until the next decision: leaves it
    // for another when the time has come. view is the one the features were
    // taken from, and a turn begins at rest, where the view would come to rest;
    // for a view that stops at once both are the same. sights, of a SightsOf this
    // model, are where enemies come into sight from where the bot is; without them
    // looks go by the network that knows no map. With walls, directions with one before the eye
    // hardly count as places where an enemy may come into sight. The model must be loaded.
    LookStep Advance(const Features &features, const LookDirection &view, const LookDirection &rest, float seconds,
        const LookSettings &settings, Random &random, LookState &state, const Sights *sights = nullptr,
        const WallsAround *walls = nullptr) const;

private:
    // Reads what files have from FirstSightFileVersion on, if only that they know no map; null or what is wrong.
    const char *ReadSights(ValueReader &reader);
    // The chance that an enemy comes into sight in each direction from a view with this yaw, adding up to 1.
    std::array<float, SightBinCount> ExpectSights(const std::array<float, IntentInputCount> &inputs,
        const Sights &sights, float yaw) const;
    float TurnSeconds(int bin, float angle, float uniform) const;

    ScaledNetwork m_looker;
    ScaledNetwork m_expecter;
    HandModel m_hand;
    // The usual time of a turn, a parabola of its logarithm over the
    // logarithm of the angle, and the edges between the tenths of people's turns about it.
    std::array<float, 3> m_turnCurve {};
    std::array<float, LookTurnBinCount - 1> m_turnEdges {};
    LookUse m_use;
    ScaledNetwork m_watcher;
    SightUse m_sightUse;
    std::vector<SightMap> m_sightMaps;
};

} // namespace cse::botbrain
