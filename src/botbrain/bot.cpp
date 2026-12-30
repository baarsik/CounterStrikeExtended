#include "bot.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "lookcost.h"
#include "lookout.h"
#include "world.h"

namespace cse::botbrain {

namespace {

bool IsFinite(const bb_vec3 &value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

// A factor on the odds of looking where enemies show up, brought toward
// leaving them as learned by the share preaimCut. Without a cut it is the very same number.
float PreaimFactor(float factor, float preaimCut) {
    return preaimCut == 0.0f ? factor : ModelOnset + (factor - ModelOnset) * (1.0f - preaimCut);
}

// Sets how fast a bot of this skill turns onto an enemy: seconds is the time
// within which the rule's likelier turns do not pass it, settle the bot's own
// if longer. Raising the odds of those turns alone made bots faster the longer
// the time: the policy prefers fast turns, and fewer were raised. So the turns
// that would pass the enemy grow rarer with the square of the time, and those
// as fast away from it too, or the bot would swing back and forth. Not
// longer than seconds, the factor is exactly ModelOnset and nothing changes.
void SettleWithin(Bias &bias, float seconds, float settle) {
    bias.lookSeconds = std::max(seconds, settle);
    const float share = seconds / bias.lookSeconds;
    bias.lookPassing = share * share;
}

constexpr float MillisecondsPerSecond = 1000.0f;
// Commands further apart than this do not follow each other.
constexpr float MaxCommandSeconds = 0.1f;
// No view goes further up or down.
constexpr float SteepestPitch = 89.0f;

// A rate as the policy could have drawn it: none below the slowest bin that turns.
float DrawableRate(float rate) {
    return std::fabs(rate) < RateBinEdges[0] ? 0.0f : std::clamp(rate, -MaxRate, MaxRate);
}

// The degrees from one yaw to another, the short way round.
float YawBetween(float from, float to) {
    constexpr float FullCircle = 360.0f;
    return std::remainder(to - from, FullCircle);
}

// Whether a living teammate stands close by where a player's way leads.
bool TeammateAhead(const bb_snapshot &snapshot, float wayYaw) {
    // Most teammates whom bots ran up to and pushed at in simulated games stood nearer than this 2 s before.
    constexpr float Near = 200.0f;
    constexpr float AheadDegrees = 60.0f;
    // One a player's height above or below stands elsewhere.
    constexpr float SameFloor = 72.0f;
    constexpr float RadiansToDegrees = 180.0f / 3.14159265f;
    const bb_player_state &self = snapshot.players[snapshot.self];
    for (std::uint32_t index = 0; index < snapshot.player_count; index++) {
        const bb_player_state &player = snapshot.players[index];
        if (index == snapshot.self || player.team != self.team || (player.flags & BB_PLAYER_ALIVE) == 0) {
            continue;
        }

        const Vec3 to = ToVec3(player.origin) - ToVec3(self.origin);
        if (Length2D(to) < Near && std::fabs(to.z) < SameFloor
            && std::fabs(YawBetween(wayYaw, std::atan2(to.y, to.x) * RadiansToDegrees)) < AheadDegrees) {
            return true;
        }
    }

    return false;
}

} // namespace

bool IsSupportedPolicy(std::underlying_type_t<bb_policy> policy) {
    return policy == BB_POLICY_PASSTHROUGH || policy == BB_POLICY_LEARNED;
}

bool IsValidSkill(const bb_skill &skill) {
    constexpr float MaxReaction = 1.0f;
    // FightLookSeconds, the time of the best bots.
    constexpr float MinSettle = 0.1f;
    constexpr float MaxSettle = 1.0f;
    constexpr float MaxPreaimCut = 1.0f;
    // Every comparison with NaN is false.
    return skill.reaction >= 0.0f && skill.reaction <= MaxReaction
        && (skill.settle == 0.0f || (skill.settle >= MinSettle && skill.settle <= MaxSettle))
        && skill.preaim_cut >= 0.0f && skill.preaim_cut <= MaxPreaimCut;
}

bool IsValidSnapshot(const bb_snapshot &snapshot) {
    if (!std::isfinite(snapshot.time)) {
        return false;
    }

    if (snapshot.player_count == 0 || snapshot.players == nullptr || snapshot.self >= snapshot.player_count) {
        return false;
    }

    if ((snapshot.intent.flags & BB_INTENT_GOAL) != 0 && !IsFinite(snapshot.intent.goal)) {
        return false;
    }

    if ((snapshot.intent.flags & BB_INTENT_WAY) != 0 && !std::isfinite(snapshot.intent.way_yaw)) {
        return false;
    }

    // Positions index the map's grids; a non-finite one must not reach them.
    for (std::uint32_t index = 0; index < snapshot.player_count; index++) {
        const bb_player_state &player = snapshot.players[index];
        if (!IsFinite(player.origin) || !IsFinite(player.velocity) || !IsFinite(player.view_angles)
            || !IsFinite(player.punch_angles)) {
            return false;
        }
    }

    return true;
}

bool IsValidCommand(const bb_command &command) {
    return IsFinite(command.view_angles) && std::isfinite(command.forward_move) && std::isfinite(command.side_move)
        && std::isfinite(command.up_move);
}

bb_result Bot::Think(const bb_snapshot &snapshot, bb_command &command, const std::vector<Callout> *callouts,
    float roundStart) {
    if (!IsValidSnapshot(snapshot)) {
        RunFallback(snapshot);
        return BB_INVALID_ARGUMENT;
    }

    const bool learned = m_policy == BB_POLICY_LEARNED && m_model != nullptr;
    const bb_command next = learned ? ThinkLearned(snapshot, callouts, roundStart) : snapshot.fallback;

    // The host keeps its own command whenever the result is unusable, so a
    // policy can never send non-finite input into player movement.
    if (!IsValidCommand(next)) {
        RunFallback(snapshot);
        return BB_INVALID_ARGUMENT;
    }

    command = next;
    return BB_OK;
}

Bot::~Bot() {
    // A bot that goes away alive cuts its episode short; it does not end it.
    FinishRecord(false);
}

TurnRates TurnGlide::Now() const {
    const float share = std::min(m_elapsed / DecisionSeconds, 1.0f);
    const float swell = share * (1.0f - share);
    return { m_from.yaw + (m_to.yaw - m_from.yaw) * share + m_swell.yaw * swell,
        m_from.pitch + (m_to.pitch - m_from.pitch) * share + m_swell.pitch * swell };
}

void TurnGlide::Start(const TurnRates &rates, bool glides) {
    m_from = glides && m_known ? Now() : rates;
    m_to = rates;
    m_swell = TurnRates();
    m_elapsed = 0.0f;
    m_known = true;
}

void TurnGlide::Follow(const TurnRates &mean, const TurnRates &end) {
    const auto swell = [](float from, float mean, float to) {
        // A share of the time times what is left of it is a sixth on average.
        constexpr float SwellForMean = 6.0f;
        const float wanted = SwellForMean * (mean - 0.5f * (from + to));
        // A decision that comes a little early finds the view still turning. If it is to rest now, it
        // would swing back by as much; with no more than this it slows down and never turns back.
        const float root = std::sqrt(std::fabs(from)) + std::sqrt(std::fabs(to));
        const float way = from + to;
        const bool oneWay = from * to >= 0.0f && mean * way >= 0.0f;
        return oneWay && wanted * way < 0.0f ? std::clamp(wanted, -root * root, root * root) : wanted;
    };
    m_from = m_known ? Now() : TurnRates();
    m_to = end;
    m_swell = { swell(m_from.yaw, mean.yaw, m_to.yaw), swell(m_from.pitch, mean.pitch, m_to.pitch) };
    m_elapsed = 0.0f;
    m_known = true;
}

TurnRates TurnGlide::Advance(float seconds) {
    if (seconds <= 0.0f) {
        return m_to;
    }

    // How far the speed has gone towards m_to, summed over the time since the decision.
    const auto gone = [](float elapsed) {
        return elapsed < DecisionSeconds ? 0.5f * elapsed * elapsed / DecisionSeconds
                                         : elapsed - 0.5f * DecisionSeconds;
    };
    const float share = (gone(m_elapsed + seconds) - gone(m_elapsed)) / seconds;
    // As much of the swell, which is over with the decision.
    const auto swollen = [](float elapsed) {
        const float part = std::min(elapsed / DecisionSeconds, 1.0f);
        return DecisionSeconds * part * part * (0.5f - part / 3.0f);
    };
    const float swell = (swollen(m_elapsed + seconds) - swollen(m_elapsed)) / seconds;
    m_elapsed += seconds;
    return { m_from.yaw + (m_to.yaw - m_from.yaw) * share + m_swell.yaw * swell,
        m_from.pitch + (m_to.pitch - m_from.pitch) * share + m_swell.pitch * swell };
}

void TurnGlide::Reset() {
    m_from = m_to;
    m_swell = TurnRates();
    m_known = false;
}

void Bot::Reward(float reward) {
    if (m_recording && std::isfinite(reward)) {
        m_record.reward += reward;
    }
}

void Bot::RewardView(float reward) {
    if (!m_steered && !m_wasSteered) {
        Reward(reward);
    }
}

void Bot::Overrule(std::uint32_t parts) {
    if (m_recording) {
        m_record.overruled = static_cast<std::uint8_t>(m_record.overruled | parts);
    }

    m_moveOverruled = m_moveOverruled || (parts & BB_PART_MOVE) != 0;
    if ((parts & BB_PART_VIEW) != 0) {
        m_glide.Reset();
        // Turned back to it afterwards, the bot would seem not to know where to look.
        m_hasLook = false;
    }
}

void Bot::Ran(const bb_command &command) {
    if (!m_hasRun || !IsValidCommand(command)) {
        return;
    }

    m_viewOverruled = m_viewOverruled || command.view_angles.x != m_run.view_angles.x
        || command.view_angles.y != m_run.view_angles.y;
    m_run = command;
}

void Bot::RunFallback(const bb_snapshot &snapshot) {
    if (!m_hasRun) {
        return;
    }

    // Without its time, or a view, nothing can be said of the decision it falls in.
    if (!std::isfinite(snapshot.time) || snapshot.time < m_runTime || !IsValidCommand(snapshot.fallback)) {
        m_hasRun = false;
        m_hasDecision = false;
        return;
    }

    if (snapshot.time > m_runTime) {
        m_keys.Add(m_run, m_runTime);
    }

    // The snapshot may be of no use for what it says of others.
    if (snapshot.players != nullptr && snapshot.self < snapshot.player_count
        && IsFinite(snapshot.players[snapshot.self].view_angles)) {
        FollowView(snapshot.players[snapshot.self].view_angles);
    }

    m_run = snapshot.fallback;
    m_runTime = snapshot.time;
    m_commandTime = snapshot.time;
    m_viewOverruled = true;
}

void Bot::FollowView(const bb_vec3 &view) {
    m_windowStart.view_angles.x += view.x - m_run.view_angles.x;
    m_windowStart.view_angles.y += YawBetween(m_run.view_angles.y, view.y);
    m_run.view_angles = view;
}

void Bot::FinishRecord(bool end) {
    if (!m_recording) {
        return;
    }

    if (end) {
        m_record.flags = static_cast<std::uint8_t>(m_record.flags | RolloutEnd);
        m_inEpisode = false;
    }

    m_recorder->Write(m_record);
    m_recording = false;
}

void Bot::Forget() {
    FinishRecord(true);
    m_observer.Reset();
    m_action = Action();
    m_glide = TurnGlide();
    m_clock.Reset();
    m_pastTurns.Clear();
    m_habits = NoHabits;
    m_hasRun = false;
    m_viewOverruled = false;
    m_moveOverruled = false;
    m_pushes = false;
    m_wasHeldUp = false;
    m_hasDecision = false;
    m_decisionTime = 0.0f;
    m_turns.fill(0.0f);
    m_turnIndex = 0;
    m_sweep = 0.0f;
    m_steered = false;
    m_wasSteered = false;
    m_drawnWalk = false;
    m_drawnWalkTime = 0.0f;
    m_walking = false;
    m_walkChangeTime = 0.0f;
    m_loudTime = 0.0f;
    m_hasLook = false;
    m_lookPaused = false;
    m_lookHurt = false;
    m_hand = HandMemory();
    m_handAhead = false;
}

TurnRates Bot::TurnByHand(const HandModel &hand, const LookDirection &view, float seconds,
    const WallsAround *walls) {
    const auto draw = [this, &hand](const LookDirection &from, float way) {
        const auto feature = [this](int index) {
            return m_features[static_cast<std::size_t>(SelfOffset + index)];
        };
        constexpr int ForwardFeature = 0;
        constexpr int LeftFeature = 1;
        constexpr int SpeedFeature = 3;
        HandTurn turn;
        turn.yaw = way;
        turn.pitch = m_look.target.pitch - from.pitch;
        turn.since = m_look.elapsed;
        turn.until = std::max(m_look.duration - m_look.elapsed, 0.0f);
        turn.size = std::hypot(m_look.target.yaw - m_look.start.yaw, m_look.target.pitch - m_look.start.pitch);
        turn.speed = feature(SpeedFeature);
        turn.forward = feature(ForwardFeature);
        turn.left = feature(LeftFeature);
        return hand.Draw(m_hand, turn, m_lookRandom);
    };
    if (!m_handAhead) {
        m_handWay = YawBetween(view.yaw, m_look.target.yaw);
    }

    const TurnRates now = m_handAhead ? m_handNext : draw(view, m_handWay);
    m_hand.Moved(now);
    // Where the view will be when what is drawn now begins.
    const LookDirection next { view.yaw + now.yaw * seconds,
        std::clamp(view.pitch + now.pitch * seconds, -SteepestPitch, SteepestPitch) };
    const bool left =
        m_looks.model
            ->Advance(m_features, view, next, seconds, m_lookSettings, m_lookRandom, m_look, m_sightsNow, walls)
            .left;
    // The way stays that round which the look began. Were it always the shorter one, a view half
    // a turn past the look's end, or that set out the other way, would be told to go on all the
    // way round. That far beyond it is the same place again.
    constexpr float LongestWay = 270.0f;
    const float shortest = YawBetween(next.yaw, m_look.target.yaw);
    const float expected = m_handWay - now.yaw * seconds;
    m_handWay =
        left || std::fabs(expected) > LongestWay ? shortest : expected + YawBetween(expected, shortest);
    m_handNext = draw(next, m_handWay);
    m_handAhead = true;
    return now;
}

const Sights *Bot::FindSights(const bb_player_state &self) {
    const SightMap *map = m_world.HasMapData() ? m_looks.model->SightsOf(m_world.MapCrc()) : nullptr;
    if (map == nullptr) {
        return nullptr;
    }

    const int team = self.team == BB_TEAM_CT ? 1 : 0;
    m_sights = map->Look(m_world.Map(), team, ToVec3(self.origin), EyePosition(self), ToVec3(self.velocity));
    return &m_sights;
}

bool Bot::LooksPastWalls(const bb_player_state &self, float roundSeconds) const {
    // Slower than this people count as standing, and from so late in a round, in the turns that WallShare is set by.
    constexpr float StandingSpeed = 20.0f;
    constexpr float FirstSeconds = 10.0f;
    return m_wallLooks && roundSeconds >= FirstSeconds && !KnowsEnemy(m_features) && Speed(m_features) < StandingSpeed
        && (self.flags & BB_PLAYER_ON_LADDER) == 0 && !IsGrenade(self.weapon_id);
}

bool Bot::HoldLook(const bb_player_state &self, float time, float roundStart, bool onClock, TurnRates &lookRates) {
    // The policy fights and looks for an enemy it just lost; the looks learned
    // from the time between.
    constexpr float PauseSeconds = 1.5f;
    if (m_looks.model == nullptr) {
        return false;
    }

    if (m_lookHurt || SeesEnemy(m_features)) {
        m_lookPaused = true;
        m_lookPauseTime = time;
    }

    m_lookHurt = false;
    m_lookPaused = m_lookPaused && time >= m_lookPauseTime && time - m_lookPauseTime < PauseSeconds;
    // The host held the bot still meanwhile, or time went back.
    const float elapsed = time - m_decisionTime;
    if (m_lookPaused || !m_hasDecision || elapsed < 0.0f || elapsed > MaxObservationGap) {
        m_hasLook = false;
    }

    if (m_lookPaused) {
        return false;
    }

    // Where the turn the view is in comes to rest, its speed gliding to 0 over a
    // decision. Looks begin there, for going back to where the view is now
    // would be a twitch.
    const TurnRates speed = m_glide.Speed();
    const LookDirection rest { self.view_angles.y + 0.5f * speed.yaw * DecisionSeconds,
        self.view_angles.x + 0.5f * speed.pitch * DecisionSeconds };
    if (!m_hasLook) {
        m_look = LookState::At(rest);
        m_lookView = rest;
        m_hasLook = true;
        m_handAhead = false;
    }

    // Without the clock the time to the next decision is taken to be that since the last one.
    const float seconds =
        onClock || !m_hasDecision ? DecisionSeconds : std::clamp(elapsed, DecisionSeconds, MaxObservationGap);
    // What the features tell of places is seen from the view as it is. Taken from where it
    // comes to rest, a place would seem to jump with every change of the view's speed.
    const LookDirection view { self.view_angles.y, self.view_angles.x };
    m_sightsNow = FindSights(self);
    const WallsAround around { &m_world.Map(), EyePosition(self) };
    const WallsAround *walls =
        roundStart >= 0.0f && LooksPastWalls(self, time - roundStart) ? &around : nullptr;
    const HandModel *hand = m_looks.model->Hand();
    if (hand != nullptr && m_looks.mode == BB_LOOKS_STEER) {
        lookRates = TurnByHand(*hand, view, seconds, walls);
        return true;
    }

    const LookDirection from = m_looks.mode == BB_LOOKS_STEER ? rest : view;
    const LookStep step = m_looks.model->Advance(
        m_features, view, from, seconds, m_lookSettings, m_lookRandom, m_look, m_sightsNow, walls);
    const LookDirection now = step.left ? from : m_lookView;
    m_lookView = step.view;
    // Commands come at other times than decisions, so the view strays from the
    // look. A share of that is made up for in each decision, never by passing the
    // look's end. In a model of turns of 100 degrees in 0.15 and 0.3 s at 30 to 250
    // commands a second, the speed then rose and fell once in nearly all; made up
    // for at once it did not. What is left at rest is too little to see and
    // would only have the view creep.
    const auto rate = [seconds](float turn, float off, float left) {
        constexpr float CorrectedShare = 0.3f;
        constexpr float UnseenDegrees = 1.0f;
        if (turn == 0.0f && std::fabs(off) < UnseenDegrees) {
            return 0.0f;
        }

        const float wanted = std::clamp(turn + CorrectedShare * off, std::min(left, 0.0f), std::max(left, 0.0f));
        return DrawableRate(wanted / seconds);
    };
    lookRates.yaw = rate(YawBetween(now.yaw, step.view.yaw), YawBetween(rest.yaw, now.yaw),
        YawBetween(rest.yaw, m_look.target.yaw));
    lookRates.pitch = rate(step.view.pitch - now.pitch, now.pitch - rest.pitch, m_look.target.pitch - rest.pitch);
    return true;
}

bool Bot::EnemyCorner(const bb_player_state &self, const Vec3 &enemyFeet, float time, Vec3 &point) {
    // A path search a few times a second is enough: the corner moves only
    // as the bot or the enemy it expects does.
    constexpr float CornerSeconds = 0.25f;
    constexpr float CornerMoveDistance = 48.0f;
    const Vec3 origin = ToVec3(self.origin);
    const bool fresh = m_hasCorner && time >= m_cornerTime && time - m_cornerTime < CornerSeconds
        && Length(origin - m_cornerFrom) < CornerMoveDistance && Length(enemyFeet - m_cornerEnemy) < CornerMoveDistance;
    if (!fresh) {
        const Vec3 feet = FeetPosition(self);
        m_hasCorner = true;
        m_cornerTime = time;
        m_cornerFrom = origin;
        m_cornerEnemy = enemyFeet;
        m_cornerFound = AppearancePoint(m_world, EyePosition(self), feet, enemyFeet, m_cornerPoint);
    }

    point = m_cornerPoint;
    return m_cornerFound;
}

bool Bot::DoneSince(Action &done, TurnBins &turn, float &seconds) {
    seconds = m_runTime - m_windowTime;
    if (!m_hasDecision) {
        return false;
    }

    bb_command end = m_run;
    const std::uint8_t buttons = m_keys.EndWindow(m_windowTime, m_runTime, end);
    done = ActionBetween(m_windowStart, end, seconds, buttons);
    if (m_viewOverruled) {
        turn = { RateBin(done.yawRate), RateBin(done.pitchRate) };
    } else {
        done.yawRate = m_action.yawRate;
        turn = m_drawnTurn;
        if (std::fabs(end.view_angles.x) < SteepestPitch) {
            done.pitchRate = m_action.pitchRate;
        } else {
            turn.pitch = RateBin(done.pitchRate);
        }
    }

    // Recordings leave out windows of more than two steps too, as they may hide a decision. Here it held all
    // that time, however late the server was, and nothing is hidden.
    return IsPlayersTurn(done);
}

void Bot::OpenWindow(const bb_snapshot &snapshot) {
    if (!m_hasRun || snapshot.time < m_runTime || snapshot.time - m_runTime > MaxCommandSeconds) {
        // The bot's first command of a life or after a gap. Of the one before it only the view is known.
        m_run = bb_command {};
        m_run.view_angles = snapshot.players[snapshot.self].view_angles;
        m_runTime = snapshot.time - static_cast<float>(snapshot.fallback.msec) / MillisecondsPerSecond;
        m_keys.Start(m_run, m_runTime);
    }

    m_windowStart = m_run;
    m_windowTime = m_runTime;
    m_viewOverruled = false;
}

bb_command Bot::ThinkByTurns(const TurnNetwork &network, const bb_snapshot &snapshot) {
    if ((snapshot.players[snapshot.self].flags & BB_PLAYER_ALIVE) == 0) {
        Forget();
        return snapshot.fallback;
    }

    const bb_vec3 &view = snapshot.players[snapshot.self].view_angles;
    if (m_hasRun) {
        m_keys.Add(m_run, m_runTime);
    }

    if (m_clock.Due(snapshot.time, network.Seconds())) {
        Action done;
        TurnBins turn;
        float seconds = 0.0f;
        const bool known = DoneSince(done, turn, seconds);
        // Recordings hold no callouts, so the trainers hardly showed the network an enemy with an
        // unknown weapon, as one known by hearsay has. In the nearest enemy's slot that input counts
        // ten times over, the most the trainers scaled any by; in the others it counts nothing. With
        // callouts a slot held such an enemy in a third of the decisions.
        if (!m_observer.Observe(m_world, snapshot, done, known, m_features, nullptr)) {
            Forget();
            return snapshot.fallback;
        }

        // A person keeps to its ways: one of the file's, drawn at the start of a life and held through it.
        if (const std::uint32_t rows = network.HabitRows(); rows != 0) {
            if (m_habits == NoHabits) {
                const float drawn = m_random.Uniform() * static_cast<float>(rows);
                m_habits = static_cast<int>(std::min(static_cast<std::uint32_t>(drawn), rows - 1));
            }

            network.PutHabits(static_cast<std::uint32_t>(m_habits), m_features);
        }

        // The trainers knew of past turns only where the features have a previous decision: not at the
        // start of a life, nor after a gap.
        m_pastTurns.Follow(m_features, turn, seconds);
        float &steps = m_features[static_cast<std::size_t>(PreviousAgeFeature)];
        steps = std::min(steps, LongestToldSteps);
        const bool goesOn = m_pastTurns.Count() > 0;
        TurnNetwork::Thought thought;
        const PlaceTable &places = m_world.Places();
        network.Evaluate(m_features, m_pastTurns, places.Loaded() ? &places : nullptr, thought);
        m_action = DrawAction(network, thought, m_random, goesOn ? &done : nullptr, m_drawnTurn);
        if (m_hasRun) {
            FollowView(view);
        }

        OpenWindow(snapshot);
        m_basis = SeesEnemy(m_features) ? BB_BASIS_ENEMY_IN_SIGHT : 0u;
        m_glide.Start({ m_action.yawRate, m_action.pitchRate }, false);
        m_hasDecision = true;
        m_decisions++;
    } else if (m_hasRun) {
        FollowView(view);
    }

    m_run = CommandNow(snapshot);
    m_runTime = snapshot.time;
    m_hasRun = true;
    return m_run;
}

void Bot::BiasStops(const bb_player_state &self, float time, float roundStart, bool ownMoves, Bias &bias) {
    // People stand where few enemies would see them, and there for longer. The factors were found for
    // players with no enemy about. A bot knows of one for 5 s after it saw or heard it, but no longer
    // once it is dead: the simulated games that the factors were judged by were played like that. Waiting
    // 3 s after the last sight of a dead one too left the stands in the open as they were in 54 such games.
    if (!m_stops || !ownMoves || roundStart < 0.0f || KnowsEnemy(m_features)
        || (self.flags & BB_PLAYER_ON_LADDER) != 0 || IsGrenade(self.weapon_id)) {
        return;
    }

    const StopFactors factors = m_world.StopsAt(self.team, FeetPosition(self), time - roundStart);
    if (factors.begin == ModelOnset && factors.leave == ModelOnset) {
        return;
    }

    m_basis |= BB_BASIS_STOPS;
    bias.stopBegin = factors.begin;
    bias.stopLeave = factors.leave;
}

void Bot::WatchHeldUp(float time, bool ownMoves) {
    // Slower than this, a bot that presses keys counts as blocked. One that sets off is faster within a few
    // decisions, and the server helps one that pushes at something after 0.3 s.
    constexpr float SlowSpeed = 40.0f;
    constexpr float HeldUpSeconds = 0.25f;
    const bool pressed = m_action.forward != MoveNone || m_action.side != MoveNone;
    if (!ownMoves || !pressed || Speed(m_features) >= SlowSpeed) {
        m_pushes = false;
        return;
    }

    if (!m_pushes || time < m_pushesSince) {
        m_pushes = true;
        m_pushesSince = time;
    }

    if (time - m_pushesSince >= HeldUpSeconds) {
        m_wasHeldUp = true;
        m_heldUpTime = time;
    }
}

void Bot::BiasWay(const bb_snapshot &snapshot, bool ownMoves, Bias &bias) {
    // The policy is told where to go and runs there about half the time: against its way it did 28 % of its own
    // walking, and half of its turns back to where it had just been came after that. People who set off with
    // their way behind them go along it after 2, 3 and 5 s in 36, 40 and 45 % of cases, bots did in 29, 34 and 39,
    // and with this factor in 35, 40 and 44.
    constexpr float AlongWay = 2.5f;
    // Slower than this the bot stands, sets off or picks its way past something, which the policy does by itself.
    constexpr float RunningSpeed = 100.0f;
    // What held the bot up may still be in the way.
    constexpr float HeldUpPause = 3.0f;
    if (!m_keepsWay) {
        return;
    }

    WatchHeldUp(snapshot.time, ownMoves);
    const bb_player_state &self = snapshot.players[snapshot.self];
    const bool pauses =
        m_wasHeldUp && snapshot.time >= m_heldUpTime && snapshot.time - m_heldUpTime < HeldUpPause;
    if ((snapshot.intent.flags & BB_INTENT_WAY) == 0 || !ownMoves || pauses || KnowsEnemy(m_features)
        || (self.flags & BB_PLAYER_ON_LADDER) != 0 || IsGrenade(self.weapon_id)
        || Speed(m_features) < RunningSpeed || TeammateAhead(snapshot, snapshot.intent.way_yaw)) {
        return;
    }

    m_basis |= BB_BASIS_WAY;
    bias.wayYaw = YawBetween(self.view_angles.y, snapshot.intent.way_yaw);
    bias.way = AlongWay;
}

bb_command Bot::ThinkLearned(const bb_snapshot &snapshot, const std::vector<Callout> *callouts, float roundStart) {
    if (const TurnNetwork *network = m_model->GetTurnNetwork()) {
        return ThinkByTurns(*network, snapshot);
    }

    const bb_player_state &self = snapshot.players[snapshot.self];
    const bool due = !m_hasDecision || snapshot.time < m_decisionTime
        || snapshot.time - m_decisionTime >= DecisionSeconds;
    if (due) {
        // Observe returns false for the dead and players off the teams, who
        // run the host's command and start afresh when they live again.
        // The model sees the walk it drew: the demos' walks run in spells it
        // continues, and a bot shown only the walks it carried out would
        // seldom start one.
        Action observed = m_action;
        observed.walk = m_drawnWalk;
        if (!m_observer.Observe(m_world, snapshot, observed, m_hasDecision, m_features, callouts)) {
            Forget();
            return snapshot.fallback;
        }

        m_model->Evaluate(m_features, m_outputs);
        m_basis = SeesEnemy(m_features) ? BB_BASIS_ENEMY_IN_SIGHT : 0u;
        // Decisions keep a clock of their own, a DecisionSeconds step at a
        // time: hosts that command every 10 ms frame and waited a whole step
        // from the last decision decided every 40 ms. A decision late by a
        // step or more starts the clock again.
        const bool onClock = m_hasDecision && snapshot.time >= m_decisionTime
            && snapshot.time - m_decisionTime < 2.0f * DecisionSeconds;
        // The rules that say where to look, and the one against turning round
        // and round, would pull against a look the bot holds.
        constexpr std::uint32_t LookRules = BB_ODDS_THREAT | BB_ODDS_CORNER | BB_ODDS_SPIN;
        TurnRates lookRates;
        const bool looks = HoldLook(self, snapshot.time, roundStart, onClock, lookRates);
        const std::uint32_t oddsOff = m_oddsOff | (looks ? LookRules : 0u);
        // In a fight the bot reacts as the model learned: players turn to an
        // enemy they see at once.
        // Bots come to face a wall about as often as players, but stay
        // facing it two to three times as long, sliding along it with forward
        // held; a player lets go and turns away. With no enemy about, a bot
        // facing a wall starts to turn sooner, where and how fast the model
        // says, and presses forward less. On de_dust2 this cut the time bots
        // faced a wall by a fifth and their forward presses there by half;
        // pressing forward less alone only traded forward for strafing.
        constexpr float WallDistance = 80.0f;
        constexpr float WallYawOnset = 2.0f;
        constexpr float WallForward = 0.4f;
        const auto applies = [oddsOff](std::uint32_t odds) {
            return (oddsOff & odds) == 0;
        };
        const Action previous = m_action;
        Bias bias;
        bias.onset = SeesEnemy(m_features) ? ModelOnset : m_onset;
        bias.yawOnset = bias.onset;
        bias.forwardOnset = bias.onset;
        // Moving with a wall close ahead, bots looked at it about as often as
        // players but half again as long; such a bot also starts to turn
        // sooner.
        constexpr float MovingWallDistance = 150.0f;
        constexpr float MovingSpeed = 100.0f;
        const bool nearWall = !KnowsEnemy(m_features) && applies(BB_ODDS_WALL);
        if (nearWall && FacesWall(m_features, WallDistance)) {
            bias.yawOnset = WallYawOnset;
            bias.forward = WallForward;
        } else if (nearWall && Speed(m_features) > MovingSpeed && FacesWall(m_features, MovingWallDistance)) {
            bias.yawOnset = WallYawOnset;
        }

        // Players open fire once their crosshair is on the enemy; bots opened
        // fire 2 to 4 times as often as players at the same aim error beyond
        // a few degrees, and as often within one. A bot whose crosshair is
        // off the enemy it sees starts to fire less often.
        constexpr float SteadyAimDegrees = 1.0f;
        constexpr float LooseAimFireOnset = 0.45f;
        if (applies(BB_ODDS_LOOSE_FIRE) && VisibleEnemyAimError(m_features) > SteadyAimDegrees) {
            bias.attackOnset = LooseAimFireOnset;
        }

        // On the way to a goal with no enemy about, bots let go of every key
        // twice as often as players and stood longer once they had: the
        // model takes a stop it drew by chance for one a player meant. A bot
        // on its way lets go of forward less often, and once stopped starts
        // forward again as the model learned rather than at the onset that
        // keeps idle bots from fidgeting: with it, bots on their way stood
        // still in half their first 10 s of a round, players hardly ever.
        constexpr float TravelForwardRelease = 0.45f;
        if (applies(BB_ODDS_TRAVEL) && !KnowsEnemy(m_features) && Travelling(m_features)) {
            bias.forwardRelease = TravelForwardRelease;
            bias.forwardOnset = ModelOnset;
        }

        // With no enemy about, players moved their pitch less than bots: it
        // held still 72 per cent of the time against bots' 64, and moved
        // faster than 110 degrees a second 0.5 per cent against 1.3. Bots
        // that flicked their crosshair up and down looked like bots. A bot
        // with no enemy about moves its pitch less often, and fast less
        // often still.
        constexpr float QuietPitchMove = 0.85f;
        constexpr float QuietFastPitch = 0.6f;
        constexpr float QuietFastPitchRate = 110.0f;
        if (applies(BB_ODDS_QUIET_PITCH) && !KnowsEnemy(m_features)) {
            bias.pitchMove = QuietPitchMove;
            bias.fastPitch = QuietFastPitch;
            bias.fastPitchRate = QuietFastPitchRate;
        }

        // Players hold their crosshair where enemies show up: with no enemy
        // about, within 10 degrees of the nearest threat place holding 0.15
        // or more of an area's first sightings 41 per cent of the time, bots
        // 22. A bot with no enemy about turns toward that place more often
        // than elsewhere, one in its line of sight counting 30 degrees nearer
        // than it is, so a bot passing a doorway checks it; how often it
        // turns at all stays as learned. On de_dust2 that took bots to 30 per
        // cent and their crosshair closer to enemies they first saw; a factor
        // of 8 brought it no closer and made bots easier to tell from
        // players.
        constexpr float LookDegrees = 5.0f;
        constexpr float ThreatLook = 4.0f;
        constexpr float MinThreatShare = 0.15f;
        // Facing such a place more than 300 units away, players held their
        // crosshair within 1.5 degrees of the height of the heads first seen
        // there half the time, bots a quarter, mostly lower: 5 degrees is a
        // head and a chest at 1000 units. A bot facing the place lets its
        // pitch rest half as often while it is more than a degree off. With
        // places in sight preferred as well, on de_dust2 bots held their
        // crosshair within 1.5 degrees 38 per cent of the time rather than
        // 28, and saw enemies first within 5 degrees of it 26 per cent of
        // the time rather than 22 (players 39).
        constexpr float FacingThreatDegrees = 15.0f;
        constexpr float ThreatPitchDegrees = 1.0f;
        constexpr float ThreatPitchHold = 0.5f;
        // A bot of less skill looks less where enemies show up.
        const float threatPitchHold = PreaimFactor(ThreatPitchHold, m_skill.preaim_cut);
        // A place no enemy can be at is no place to watch: early in the
        // round one an enemy cannot yet have run to from its spawn, and one a
        // teammate near it sees. With those left out the nearest place left
        // can be far behind the bot; places more than MaxWatchDegrees off
        // the crosshair are left to the model. On de_dust2 bots then first
        // saw enemies more than 90 degrees off it 8.7 per cent of the time
        // rather than 10.1, within the spread of single games; leaving out
        // places beyond 45 degrees made it 11.2.
        constexpr float MaxWatchDegrees = 90.0f;
        bool watchThreat = false;
        float threatYaw = 0.0f;
        float threatPitch = 0.0f;
        if (applies(BB_ODDS_THREAT) && !KnowsEnemy(m_features)) {
            ThreatWatchInput watch;
            watch.team = self.team;
            watch.time = snapshot.time;
            watch.roundStart = roundStart;
            watch.self = &self;
            watch.maxDegrees = MaxWatchDegrees;
            for (std::uint32_t index = 0; index < snapshot.player_count; index++) {
                const bb_player_state &player = snapshot.players[index];
                if (index != snapshot.self && player.team == self.team && (player.flags & BB_PLAYER_ALIVE) != 0
                    && !Blinded(player)) {
                    watch.teammateEyes.push_back(EyePosition(player));
                }
            }

            Vec3 place;
            if (ThreatToWatch(m_world, watch, MinThreatShare, place)) {
                AimTowards(self, place, threatYaw, threatPitch);
                watchThreat = true;
            }
        }

        if (watchThreat) {
            m_basis |= BB_BASIS_THREAT_PLACE;
            bias.look = PreaimFactor(ThreatLook, m_skill.preaim_cut);
            bias.lookYaw = std::fabs(threatYaw) > LookDegrees ? threatYaw : 0.0f;
            bias.lookPitch = std::fabs(threatPitch) > LookDegrees ? threatPitch : 0.0f;
            if (std::fabs(threatYaw) < FacingThreatDegrees && std::fabs(threatPitch) > ThreatPitchDegrees) {
                bias.lookPitch = threatPitch;
                bias.lookPitchHold = threatPitchHold;
            }
        }

        // Players bring their crosshair onto an enemy they see within 2
        // degrees in about half the time bots took, turning more slowly on
        // the way. A bot that sees an enemy within FightLookRange turns
        // toward its head more often than elsewhere, at rates that would not
        // pass it within a tenth of a second. On de_dust2 bots then turned
        // onto enemies at players' speed and fired their first shot about 2.5
        // degrees off rather than 3 to 4.5 (players 1.4); a factor of 4 did
        // less.
        constexpr float FightLookDegrees = 1.0f;
        constexpr float FightLookRange = 45.0f;
        constexpr float FightLook = 8.0f;
        constexpr float FightLookSeconds = 0.1f;
        float enemyYaw = 0.0f;
        float enemyPitch = 0.0f;
        if (applies(BB_ODDS_FIGHT) && VisibleEnemyAim(m_features, enemyYaw, enemyPitch)
            && std::sqrt(enemyYaw * enemyYaw + enemyPitch * enemyPitch) <= FightLookRange) {
            bias.look = FightLook;
            SettleWithin(bias, FightLookSeconds, m_skill.settle);
            bias.lookPitchHold = ModelOnset;
            bias.lookYaw = std::fabs(enemyYaw) > FightLookDegrees ? enemyYaw : 0.0f;
            bias.lookPitch = std::fabs(enemyPitch) > FightLookDegrees ? enemyPitch : 0.0f;
        }

        // Players keep their crosshair on an enemy that goes behind a wall,
        // where it was heading, and fire through the wall if their weapon
        // goes through; bots that lost sight of an enemy for a tenth of a
        // second turned as if it had never been there. A bot that lost
        // sight of the enemy it fought within LostSeconds turns toward where
        // its head should be now, as it turns onto an enemy it sees.
        constexpr float LostSeconds = 1.5f;
        constexpr float LostLook = 4.0f;
        constexpr float LostLookSeconds = 0.15f;
        Vec3 lostHead;
        float lostAge = 0.0f;
        const bool lost = !SeesEnemy(m_features)
            && m_observer.LostEnemy(m_world, snapshot.time, LostSeconds, lostHead, lostAge);
        float lostYaw = 0.0f;
        float lostPitch = 0.0f;
        if (lost) {
            m_basis |= BB_BASIS_ENEMY_LOST;
            AimTowards(self, lostHead, lostYaw, lostPitch);
        }

        if (lost && applies(BB_ODDS_LOST)) {
            bias.look = LostLook;
            SettleWithin(bias, LostLookSeconds, m_skill.settle);
            bias.lookPitchHold = ModelOnset;
            bias.lookYaw = std::fabs(lostYaw) > FightLookDegrees ? lostYaw : 0.0f;
            bias.lookPitch = std::fabs(lostPitch) > FightLookDegrees ? lostPitch : 0.0f;
        }

        // Players who know of an enemy they cannot see hold their crosshair
        // where it would come into sight; bots looked as if it were not
        // there, the last place it was known to be a median 24 to 31 degrees
        // off their crosshair against players' 10, and walked backwards
        // towards it. A bot that knows of such an enemy turns toward the
        // corner it would come round, as toward a threat place but more
        // often.
        constexpr float KnownSeconds = 5.0f;
        constexpr float KnownLook = 6.0f;
        constexpr float KnownLookSeconds = 0.2f;
        Vec3 knownFeet;
        float knownAge = 0.0f;
        Vec3 corner;
        if (applies(BB_ODDS_CORNER) && !SeesEnemy(m_features) && !lost
            && m_observer.KnownEnemy(ToVec3(self.origin), snapshot.time, KnownSeconds, knownFeet, knownAge)
            && EnemyCorner(self, knownFeet, snapshot.time, corner)) {
            m_basis |= BB_BASIS_ENEMY_KNOWN;
            float cornerYaw = 0.0f;
            float cornerPitch = 0.0f;
            AimTowards(self, corner, cornerYaw, cornerPitch);
            bias.look = PreaimFactor(KnownLook, m_skill.preaim_cut);
            SettleWithin(bias, KnownLookSeconds, m_skill.settle);
            bias.lookYaw = std::fabs(cornerYaw) > LookDegrees ? cornerYaw : 0.0f;
            bias.lookPitch = std::fabs(cornerPitch) > LookDegrees ? cornerPitch : 0.0f;
            if (std::fabs(cornerYaw) < FacingThreatDegrees && std::fabs(cornerPitch) > ThreatPitchDegrees) {
                bias.lookPitch = cornerPitch;
                bias.lookPitchHold = threatPitchHold;
            }
        }

        // Once its crosshair is there, within WallbangSeconds, and its bullets
        // reach, it starts to fire through the wall more often than the
        // model, which learned little of it, would. Not blinded, nor when it lost
        // it to smoke.
        constexpr float WallbangAimDegrees = 2.5f;
        constexpr float WallbangFireOnset = 4.0f;
        const bool wallbang = lost && lostAge <= WallbangSeconds
            && std::sqrt(lostYaw * lostYaw + lostPitch * lostPitch) <= WallbangAimDegrees
            && !Blinded(self) && !m_world.Smoke().Blocks(EyePosition(self), lostHead)
            && BulletReaches(m_world, EyePosition(self), lostHead, self.weapon_id);
        if (wallbang && applies(BB_ODDS_WALLBANG)) {
            bias.attackOnset = WallbangFireOnset;
        }

        // With no enemy about, players turned more than 270 degrees within a
        // second about once an hour; bots did twice a minute, a fast turn
        // drawn by chance having no point to stop at. A bot with no enemy
        // about that turned more than SpinDegrees over the last second turns
        // further that way less often.
        constexpr float SpinDegrees = 150.0f;
        constexpr float SpinOn = 0.25f;
        const float turned = std::accumulate(m_turns.begin(), m_turns.end(), 0.0f);
        if (applies(BB_ODDS_SPIN) && !KnowsEnemy(m_features) && std::fabs(turned) > SpinDegrees) {
            bias.spin = SpinOn;
            bias.spinYaw = turned;
        }

        BiasStops(self, snapshot.time, roundStart, !m_moveOverruled, bias);
        BiasWay(snapshot, !m_moveOverruled, bias);
        m_moveOverruled = false;
        if (looks) {
            m_basis |= BB_BASIS_LOOK;
            if (m_looks.mode == BB_LOOKS_REIN) {
                bias.goalYaw = YawBetween(self.view_angles.y, m_look.target.yaw);
                bias.goalPitch = m_look.target.pitch - self.view_angles.x;
                bias.rein = m_looks.rein;
            }
        }

        Draw draw;
        m_action =
            SampleAction(m_outputs, m_random, m_temperature, m_hasDecision ? &previous : nullptr, bias, &draw);
        const bool steered = looks && m_looks.mode == BB_LOOKS_STEER;
        const bool byHand = steered && m_looks.model->Hand() != nullptr;
        if (steered) {
            m_action.yawRate = lookRates.yaw;
            m_action.pitchRate = lookRates.pitch;
        }

        if (m_looks.model != nullptr && !byHand) {
            m_hand.Moved({ m_action.yawRate, m_action.pitchRate });
        }

        const std::uint8_t drawnButtons = m_action.buttons;
        const float step = m_action.yawRate * DecisionSeconds;
        m_turns[static_cast<std::size_t>(m_turnIndex)] = step;
        m_turnIndex = (m_turnIndex + 1) % TurnHistory;
        const bool sameWay = step != 0.0f && m_sweep != 0.0f && (step > 0.0f) == (m_sweep > 0.0f);
        const float sweptBefore = sameWay ? std::fabs(m_sweep) : 0.0f;
        m_sweep = sameWay ? m_sweep + step : step;
        // What the policy pays for a turn counts from where it took over.
        if (steered) {
            m_sweep = 0.0f;
        }

        m_wasSteered = m_steered;
        m_steered = steered;

        // Players walk to keep their footsteps quiet, for seconds at a time.
        // The demos' walk labels, read from move speeds, flicker, and bots
        // walking whenever the model drew it walked a few steps and ran
        // again, and walked where everyone about was running anyway. A bot
        // walks when the model draws a walk and quiet has mattered for
        // QuietSeconds, keeps walking for at least MinWalkSeconds and until
        // the model has drawn no walk for WalkReleaseSeconds, and runs for at
        // least MinRunSeconds; it stops at once when quiet stops mattering.
        // On de_dust2 recordings of bots this walked 14 % of moving time
        // (players 16 %).
        constexpr float QuietSeconds = 0.5f;
        constexpr float MinWalkSeconds = 1.0f;
        constexpr float WalkReleaseSeconds = 0.4f;
        constexpr float MinRunSeconds = 0.5f;
        const bool drawnWalk = m_action.walk;
        const float now = snapshot.time;
        if (!m_hasDecision || now < m_walkChangeTime || now < m_loudTime || now < m_drawnWalkTime) {
            m_walking = false;
            m_walkChangeTime = now - MinRunSeconds;
            m_loudTime = now - QuietSeconds;
            m_drawnWalkTime = now - WalkReleaseSeconds;
        }

        m_drawnWalk = drawnWalk;
        if (drawnWalk) {
            m_drawnWalkTime = now;
        }

        if (!QuietMatters(m_features)) {
            m_loudTime = now;
        }

        const bool quietHeld = now - m_loudTime >= QuietSeconds;
        if (m_walking) {
            if (!quietHeld
                || (now - m_drawnWalkTime >= WalkReleaseSeconds && now - m_walkChangeTime >= MinWalkSeconds)) {
                m_walking = false;
                m_walkChangeTime = now;
            }
        } else if (quietHeld && drawnWalk && now - m_walkChangeTime >= MinRunSeconds) {
            m_walking = true;
            m_walkChangeTime = now;
        }

        m_action.walk = m_walking;

        // Players in the demos fire now and then with no enemy in sight,
        // which in a bot looks like shooting at walls. A bot fires only at an
        // enemy in its line of sight now or a moment ago, not at one its team
        // called out, or through a wall at the enemy it lost within
        // WallbangSeconds with its crosshair on where that enemy should be
        // and a weapon whose bullets reach it.
        constexpr float RecentSightSeconds = 0.5f;
        const bool fireHeld = !SeesEnemy(m_features) && !m_observer.SawEnemyWithin(snapshot.time, RecentSightSeconds)
            && !wallbang;
        if (fireHeld) {
            m_action.buttons = static_cast<std::uint8_t>(m_action.buttons & ~(1u << ActionAttack));
        }

        if (m_recorder != nullptr) {
            FinishRecord(false);
            if (!m_inEpisode) {
                m_inEpisode = true;
                m_episode = m_recorder->NextEpisode();
            }

            m_record = RolloutRecord();
            m_record.episode = m_episode;
            m_record.time = snapshot.time;
            m_record.temperature = m_temperature;
            m_record.yawBin = static_cast<std::uint8_t>(draw.yawBin);
            m_record.pitchBin = static_cast<std::uint8_t>(draw.pitchBin);
            m_record.forward = static_cast<std::uint8_t>(m_action.forward);
            m_record.side = static_cast<std::uint8_t>(m_action.side);
            m_record.walk = drawnWalk ? 1 : 0;
            m_record.buttons = drawnButtons;
            m_record.flags = fireHeld ? RolloutFireHeld : 0;
            // The rates drawn did not turn the view, so nothing is learned about them.
            m_record.overruled = steered ? BB_PART_VIEW : 0;
            m_record.features = m_features;
            for (std::size_t index = 0; index < m_record.offsets.size(); index++) {
                m_record.offsets[index] = draw.logits[index] - m_outputs[index];
            }

            // Nor do its keys pay for where looks turned the view, or had just turned it.
            if (!m_steered && !m_wasSteered) {
                m_record.reward -=
                    LookCost(m_features, IsGrenade(self.weapon_id), { sweptBefore, std::fabs(m_sweep) });
            }

            m_recording = true;
        }

        m_decisionTime = onClock ? m_decisionTime + DecisionSeconds : snapshot.time;
        m_hasDecision = true;
        // With no enemy in sight a player's turning speed rises and falls evenly;
        // bots', new at every decision, jumped half as much again. In a fight it
        // jumped no more than players', and a glide would only hold up the aim.
        // The view stood still while the bot was asked for no decision.
        if (byHand) {
            m_glide.Follow(lookRates, SpeedBetween(lookRates, m_handNext));
        } else {
            m_glide.Start({ m_action.yawRate, m_action.pitchRate }, onClock && !SeesEnemy(m_features));
        }

        m_decisions++;
    } else if ((self.flags & BB_PLAYER_ALIVE) == 0) {
        Forget();
        return snapshot.fallback;
    }

    return CommandNow(snapshot);
}

bb_command Bot::CommandNow(const bb_snapshot &snapshot) {
    // The decision's rates turn the view over the time since the last
    // command, as labels measure them; a command's msec is whole
    // milliseconds and would turn the view a little short.
    float seconds = static_cast<float>(snapshot.fallback.msec) / MillisecondsPerSecond;
    const float elapsed = snapshot.time - m_commandTime;
    if (m_hasCommandTime && elapsed > 0.0f && elapsed <= MaxCommandSeconds) {
        seconds = elapsed;
    }

    m_hasCommandTime = true;
    m_commandTime = snapshot.time;
    Action held = m_action;
    const TurnRates rates = m_glide.Advance(seconds);
    held.yawRate = rates.yaw;
    held.pitchRate = rates.pitch;
    bb_command command = CommandFor(held, snapshot.players[snapshot.self].view_angles, seconds);
    command.msec = snapshot.fallback.msec;
    return command;
}

} // namespace cse::botbrain
