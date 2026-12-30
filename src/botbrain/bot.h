#pragma once

#include <array>
#include <cstdint>
#include <type_traits>
#include <vector>

#include "botbrain/botbrain.h"
#include "features.h"
#include "hand.h"
#include "held_keys.h"
#include "intent.h"
#include "model.h"
#include "rollout.h"
#include "turn_network.h"

namespace cse::botbrain {

class World;

// The view's speed between two decisions. A hand does not change its speed at
// once: over a gliding decision the speed goes evenly from the one the view had
// to the one the decision drew, and then stays there.
class TurnGlide {
public:
    // Begins a decision that drew these rates. One that does not glide, and the
    // first after Reset, turns at them at once.
    void Start(const TurnRates &rates, bool glides);
    // Begins a decision over which the view turns by these mean rates, its speed
    // going without a jump from the one it had to end. Only a view that is still
    // turning faster than that allows turns farther, and does not come back.
    void Follow(const TurnRates &mean, const TurnRates &end);
    // The mean rates over the decision's next seconds.
    TurnRates Advance(float seconds);
    // Forgets the speed the view had, as when something else turned it. The
    // decision under way goes on at its own rates.
    void Reset();
    // The rates the view should have by the next decision; zero when they are not known.
    TurnRates Speed() const {
        return m_known ? m_to : TurnRates();
    }

private:
    // The rates the view has now.
    TurnRates Now() const;

    TurnRates m_from;
    TurnRates m_to;
    // How much faster the view turns within the decision than evenly from
    // m_from to m_to: this times share * (1 - share) of its time.
    TurnRates m_swell;
    float m_elapsed = 0.0f;
    bool m_known = false;
};

// The rein on turns that leave a look at which the policy, replayed on people's
// ways, held long rests as they do.
constexpr float LooksRein = 0.3f;

// How a bot holds looks, without a model not at all.
struct LookOptions {
    const IntentModel *model = nullptr;
    bb_looks_mode mode = BB_LOOKS_OFF;
    float rein = LooksRein;
};

class Bot {
public:
    // model is required for BB_POLICY_LEARNED and ignored otherwise;
    // temperature and onset are those of SampleAction. recorder, when given,
    // receives every learned decision and must outlive the bot. oddsOff are
    // the bb_odds left out. looks' model must outlive the bot too.
    Bot(const World &world, bb_policy policy, const Model *model, std::uint32_t seed,
        float temperature = ModelTemperature, float onset = ModelOnset, Recorder *recorder = nullptr,
        std::uint32_t oddsOff = 0, const LookOptions &looks = {})
        : m_world(world), m_policy(policy), m_model(model), m_random(seed), m_temperature(temperature),
          m_onset(onset), m_recorder(recorder), m_oddsOff(oddsOff), m_looks(looks), m_lookRandom(seed ^ LookSeed) {
        m_lookSettings.publicStyle = m_lookRandom.Uniform() < PublicStyleShare;
        m_lookSettings.followVelocity = false;
        m_lookSettings.followDegrees = BotFollowDegrees;
        // Going along again, the view would turn back by up to that much in one decision.
        m_lookSettings.followAgain = false;
    }

    Bot(const Bot &) = delete;
    Bot &operator=(const Bot &) = delete;
    ~Bot();

    bb_policy Policy() const {
        return m_policy;
    }

    const World &GetWorld() const {
        return m_world;
    }

    // skill must be valid (IsValidSkill). It holds from the next decision on,
    // also after Forget, and changes nothing the bot knows.
    void SetSkill(const bb_skill &skill) {
        m_skill = skill;
        m_observer.SetReaction(skill.reaction);
    }

    // Whether the bot stops where people stop, as the world's files say (World::StopsAt).
    void SetStops(bool stops) {
        m_stops = stops;
    }

    // Whether the bot, while it stands, looks past the walls next to it (WallsAround).
    void SetWallLooks(bool wallLooks) {
        m_wallLooks = wallLooks;
    }

    // Whether the bot's keys keep to the way its host tells it of (BB_INTENT_WAY).
    void SetKeepsWay(bool keepsWay) {
        m_keepsWay = keepsWay;
    }

    // How many decisions the learned policy has made.
    std::uint32_t Decisions() const {
        return m_decisions;
    }

    // What the rules had to go by in the latest of them: bb_decision_basis bits.
    std::uint32_t DecisionBasis() const {
        return m_basis;
    }

    // What the network of a version 2 model was told at the latest of them: the features, and the turns before.
    const Features &ToldFeatures() const {
        return m_features;
    }

    const PastTurns &ToldTurns() const {
        return m_pastTurns;
    }

    // As Observer::KnownEnemies, at the latest decision.
    std::uint32_t KnownEnemies(bb_known_enemy *out, std::uint32_t capacity) const {
        return m_observer.KnownEnemies(out, capacity);
    }

    // Writes the next command and returns BB_OK, or leaves command unchanged
    // and returns an error when the snapshot or the result is unusable.
    // callouts, when given, are what the bot's team knows of enemies, and
    // roundStart when the round's fighting started, negative when unknown.
    bb_result Think(const bb_snapshot &snapshot, bb_command &command, const std::vector<Callout> *callouts = nullptr,
        float roundStart = -1.0f);

    // As bb_bot_hurt.
    void Hurt(int entity) {
        m_observer.Hurt(entity);
        m_lookHurt = true;
    }

    // Credits reward to the decision the bot holds, for its recorder.
    void Reward(float reward);
    // The same for where the view was, unless looks had turned it there.
    void RewardView(float reward);
    // Notes bb_part bits of the decision the bot holds that the host
    // replaced, for its recorder and for how its view turns on.
    void Overrule(std::uint32_t parts);
    // As bb_bot_ran.
    void Ran(const bb_command &command);
    // Drops what the bot saw and decided, as after a death; a recorded
    // episode ends with the decision the bot holds.
    void Forget();

private:
    // The learned policy's command: a new decision every DecisionSeconds,
    // held in between.
    bb_command ThinkLearned(const bb_snapshot &snapshot, const std::vector<Callout> *callouts, float roundStart);
    // The same for a model of version 2, whose network's draws are the bot's action as they
    // stand: no odds are shifted, no key is held back and no look turns the view. Nor does it
    // hear callouts, of which its network knows nothing.
    bb_command ThinkByTurns(const TurnNetwork &network, const bb_snapshot &snapshot);
    // What the bot did in the window of the decision it holds, by the commands the game ran, as a
    // recording of it would tell: the turn between the decision's own command and the last one, and the
    // keys as HeldKeys tells them. What the game ran as drawn stays as drawn, but for a pitch at the
    // steepest there is. seconds is how long the window was. False when recordings would tell the next
    // decision nothing of it.
    bool DoneSince(Action &done, TurnBins &turn, float &seconds);
    // The bot has no command for this snapshot, so the game runs the host's own.
    void RunFallback(const bb_snapshot &snapshot);
    // The game may have set the view since the last command, as when it puts a player elsewhere. That is
    // no turn of the bot's, and the window goes on as if the view had been there all along.
    void FollowView(const bb_vec3 &view);
    // Begins that window with the decision just drawn.
    void OpenWindow(const bb_snapshot &snapshot);
    // What the decision the bot holds makes of the time since its last command.
    bb_command CommandNow(const bb_snapshot &snapshot);
    // Where the known enemy standing at enemyFeet would come into sight,
    // kept for a moment while neither moves much.
    bool EnemyCorner(const bb_player_state &self, const Vec3 &enemyFeet, float time, Vec3 &point);
    // Goes on with the bot's look, or begins one, and returns whether it has
    // one; lookRates then turn the view as the look wants. onClock says whether
    // this decision follows the last one by a DecisionSeconds step.
    bool HoldLook(const bb_player_state &self, float time, float roundStart, bool onClock, TurnRates &lookRates);
    // Whether the bot looks past walls now: it stands in quiet, so long after the round began.
    bool LooksPastWalls(const bb_player_state &self, float roundSeconds) const;
    // Goes on with m_look for the seconds until the next decision as the looks' hand does, and
    // returns the rates that turn the view meanwhile. The hand is a decision ahead, so that the
    // view's speed can go evenly from one to the next.
    TurnRates TurnByHand(const HandModel &hand, const LookDirection &view, float seconds, const WallsAround *walls);
    // Finds where enemies come into sight from where the bot is, for m_sights; null on a map
    // that the looks do not know.
    const Sights *FindSights(const bb_player_state &self);
    // Writes the decision the recorder has yet to receive; with end, as the
    // last of its episode.
    void FinishRecord(bool end);
    // Shifts the odds of standing by how open the place is, with no enemy about. ownMoves
    // says whether the bot moved by its own keys since the last decision.
    void BiasStops(const bb_player_state &self, float time, float roundStart, bool ownMoves, Bias &bias);
    // Shifts the odds of the movement keys toward the bot's way, with no enemy about and nothing in it.
    void BiasWay(const bb_snapshot &snapshot, bool ownMoves, Bias &bias);
    // Notes when something last held the bot up: it pressed movement keys and hardly moved.
    void WatchHeldUp(float time, bool ownMoves);

    const World &m_world;
    bb_policy m_policy;
    const Model *m_model;
    Random m_random;
    float m_temperature;
    float m_onset;
    bb_skill m_skill {};
    bool m_stops = false;
    bool m_wallLooks = false;
    bool m_keepsWay = false;
    // Since when the bot has pressed movement keys and hardly moved, and when it last had for a while.
    bool m_pushes = false;
    float m_pushesSince = 0.0f;
    bool m_wasHeldUp = false;
    float m_heldUpTime = 0.0f;
    // Whether the host moved the bot since the last decision, as a route or a bomb does.
    bool m_moveOverruled = false;
    Observer m_observer;
    Features m_features {};
    Outputs m_outputs {};
    Action m_action;
    TurnGlide m_glide;
    // A version 2 model's clock, and the turns its network is told of.
    DecisionClock m_clock;
    PastTurns m_pastTurns;
    TurnBins m_drawnTurn;
    // Whose habits the bot has in this life, a row of its model's, once it has drawn them.
    static constexpr int NoHabits = -1;
    int m_habits = NoHabits;
    // The last command the game ran for it, and whether another than the bot's own turned its view since
    // the last decision.
    bool m_hasRun = false;
    bb_command m_run {};
    float m_runTime = 0.0f;
    bool m_viewOverruled = false;
    // The command before the last decision, whose window it opens, and the keys since.
    bb_command m_windowStart {};
    float m_windowTime = 0.0f;
    HeldKeys m_keys;
    bool m_hasDecision = false;
    float m_decisionTime = 0.0f;
    std::uint32_t m_decisions = 0;
    std::uint32_t m_basis = 0;
    // The yaw, in degrees, each of the decisions of the last second turned,
    // as a ring.
    static constexpr int TurnHistory = static_cast<int>(1.0f / DecisionSeconds);
    std::array<float, TurnHistory> m_turns {};
    int m_turnIndex = 0;
    // Degrees the policy has turned the view one way in its current turn, without
    // a decision that held it still or turned it back.
    float m_sweep = 0.0f;
    // Whether looks turn the view in the decision the bot holds, and in the one before.
    bool m_steered = false;
    bool m_wasSteered = false;
    // The model's odds of walking, smoothed over decisions, and whether the
    // bot walks.
    // The walk the model drew last, which it sees as its previous decision,
    // and the walk the bot carries out.
    bool m_drawnWalk = false;
    float m_drawnWalkTime = 0.0f;
    bool m_walking = false;
    float m_walkChangeTime = 0.0f;
    float m_loudTime = 0.0f;
    Recorder *m_recorder;
    std::uint32_t m_oddsOff;
    // Looks draw from a generator of their own, so that a bot without them
    // draws as it always did.
    static constexpr std::uint64_t LookSeed = 0x6C6F6F6B73ull;
    static constexpr float PublicStyleShare = 0.5f;
    // Threat places are stored per area and jump as a bot steps into the next one, and
    // a view that followed them there flicked. Replayed on people's ways, looks that
    // followed up to 8 degrees, as in the tool, made 1.8 sudden flicks a minute, with
    // this limit 0.6 to 0.9 (people 1.0).
    static constexpr float BotFollowDegrees = 1.5f;
    LookOptions m_looks;
    Random m_lookRandom;
    LookSettings m_lookSettings;
    // The look the bot has, if any, and where it wants the view by the next decision.
    bool m_hasLook = false;
    LookState m_look;
    LookDirection m_lookView;
    // What it knows of the directions around it now.
    Sights m_sights;
    const Sights *m_sightsNow = nullptr;
    // What the hand that turns the view knows of how it turned, the degrees to the left it was
    // last told of, whether it drew the decision after this one, and that.
    HandMemory m_hand;
    float m_handWay = 0.0f;
    bool m_handAhead = false;
    TurnRates m_handNext;
    // When the bot last saw an enemy, and whether one hurt it since the last decision.
    bool m_lookPaused = false;
    float m_lookPauseTime = 0.0f;
    bool m_lookHurt = false;
    // The decision the recorder has yet to receive, which takes rewards
    // until the next one.
    bool m_recording = false;
    bool m_inEpisode = false;
    std::uint32_t m_episode = 0;
    RolloutRecord m_record;
    // When the last learned command ran.
    bool m_hasCorner = false;
    float m_cornerTime = 0.0f;
    Vec3 m_cornerFrom;
    Vec3 m_cornerEnemy;
    bool m_cornerFound = false;
    Vec3 m_cornerPoint;
    bool m_hasCommandTime = false;
    float m_commandTime = 0.0f;
};

bool IsSupportedPolicy(std::underlying_type_t<bb_policy> policy);
bool IsValidSkill(const bb_skill &skill);
bool IsValidSnapshot(const bb_snapshot &snapshot);
bool IsValidCommand(const bb_command &command);

} // namespace cse::botbrain
