#include "precompiled.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "bot_brain_grenade_log.h"
#include "bot_brain_grenades.h"
#include "bot_brain_senses.h"

namespace {

// Whether bots throw ahead of themselves and smoke only where an enemy is likely
// at that time of the round, by maps/<map>.bbpresence. cvar_t takes writable
// strings.
char g_presenceCVarName[] = "bot_brain_grenade_presence";
char g_presenceCVarDefault[] = "1";
cvar_t cv_bot_brain_grenade_presence = { g_presenceCVarName, g_presenceCVarDefault, 0, 0.0f, nullptr };
// Whether bots first look for a throw people made from where they are, in
// maps/<map>.bbnadeplaces.
char g_placesCVarName[] = "bot_brain_grenade_places";
char g_placesCVarDefault[] = "0";
cvar_t cv_bot_brain_grenade_places = { g_placesCVarName, g_placesCVarDefault, 0, 0.0f, nullptr };
// Whether bots plan a throw from where they will be with the pin out, not from
// where they stand.
char g_leadCVarName[] = "bot_brain_grenade_lead";
char g_leadCVarDefault[] = "1";
cvar_t cv_bot_brain_grenade_lead = { g_leadCVarName, g_leadCVarDefault, 0, 0.0f, nullptr };
// Whether a bot on its way runs on while it throws, one that stands stays, and a throw is
// given up as soon as the bot's brain sees an enemy. Off: in 36 games against 36 bots stood
// for 17 instead of 41 % of their throws, but threw less often, 0.45 instead of 0.49 a minute.
char g_runCVarName[] = "bot_brain_grenade_run";
char g_runCVarDefault[] = "0";
cvar_t cv_bot_brain_grenade_run = { g_runCVarName, g_runCVarDefault, 0, 0.0f, nullptr };

// How a thrown grenade flies, as CGrenade and the engine move it.
struct GrenadeKind {
    int weaponId;
    const char *className;
    const char *buyCommand;
    // Of sv_gravity.
    float gravity;
    // A bounce keeps 1 - friction of the speed into the surface.
    float friction;
    // A smoke grenade goes off on the ground once its fuse is out; the others
    // wherever they are.
    bool burstsOnGround;
};

constexpr GrenadeKind HeGrenade { WEAPON_HEGRENADE, "weapon_hegrenade", "hegren", 0.55f, 0.7f, false };
constexpr GrenadeKind Flashbang { WEAPON_FLASHBANG, "weapon_flashbang", "flash", 0.5f, 0.8f, false };
constexpr GrenadeKind SmokeGrenade { WEAPON_SMOKEGRENADE, "weapon_smokegrenade", "sgren", 0.5f, 0.8f, true };

// The weapons throw with a fuse of this long.
constexpr float FuseSeconds = 1.5f;
// A smoke grenade still in the air or rolling by then is no use.
constexpr float LongestSmokeSeconds = 4.0f;
constexpr float StepSeconds = 1.0f / 40.0f;
// The grenade leaves the hand this far ahead of the eye.
constexpr float ReleaseDistance = 16.0f;
// The game throws at (90 - pitch) * 6 units a second, at most 750, with the
// view's pitch lifted by 10 degrees and stretched to keep 90 up and down.
constexpr float RightAngle = 90.0f;
constexpr float ThrowLiftDegrees = 10.0f;
constexpr float ThrowSpeedPerDegree = 6.0f;
constexpr float MaxThrowSpeed = 750.0f;
// A surface this steep or flatter is a floor.
constexpr float FloorNormal = 0.7f;
// Off a floor a grenade keeps its speed along it and hops, each bounce
// keeping 1 - friction of the speed into it. Once it rises slower than
// gravity takes in a server frame it rolls: the grenade touches the floor
// every frame, each touch keeping 0.8 of its speed, so it slides a short way
// and stops. It stops at once below StopSpeed, or at a touch after
// MaxBounces.
constexpr float ServerFrameSeconds = 0.01f;
constexpr float SlideSeconds = 0.05f;
constexpr float StopSpeed = 30.0f;
constexpr int MaxBounces = 10;
// Off a surface it hit, so the next step's trace does not start inside it.
constexpr float SurfaceGap = 0.5f;

constexpr float DegreesPerRadian = 57.29578f;

// Throws tried: pitches from this far up to this far down, then nearby views.
constexpr float HighestPitch = -60.0f;
constexpr float LowestPitch = 25.0f;
constexpr float CoarsePitchStep = 5.0f;
constexpr float FinePitchReach = 4.0f;
constexpr float FinePitchStep = 1.0f;
constexpr std::array<float, 4> FineYawOffsets = { -3.0f, -1.5f, 1.5f, 3.0f };

// When bots think about throwing, and how long a plan may take.
constexpr float PlanIntervalSeconds = 0.5f;
constexpr float PlanSeconds = 4.0f;
// After the bot lets go of fire, how long it keeps its view and grenade
// while the grenade leaves its hand.
constexpr float ReleaseSeconds = 0.8f;
// The bot turns to the planned view, the gap shrinking by a factor of e every
// AimSeconds but closing at AimMinDegreesPerSecond at least.
constexpr float AimSeconds = 0.15f;
constexpr float AimMinDegreesPerSecond = 30.0f;
// Players move as they throw: holding a grenade they stood a quarter of the
// time and ran over 200 units a second two fifths of it, while bots that
// stood to throw stood four fifths. The game adds the thrower's velocity to
// the grenade's, so with the pin out a moving bot aims again every
// ReaimSeconds from where it is, for a burst within ReaimReach of the one it
// planned, and lets go once the view it has would burst within ReleaseReach
// of the best burst it found: waiting to come within half a degree of an aim
// that moved as the bot did, bots gave up two throws in five. A bot that
// finds no throw from where it has moved for BlockedSeconds, as when it walks
// into sight of where its flash would go off, puts the grenade away: holding
// the pin out until the plan ran out, bots gave up three flashes in five.
constexpr float ReaimSeconds = 0.1f;
constexpr float ReaimReach = 100.0f;
constexpr float ReleaseReach = 50.0f;
constexpr float BlockedSeconds = 0.5f;

// With bot_brain_grenade_lead a throw is planned from where the bot will be once the
// grenade is ready to leave the hand: 0.75 s to draw it, PinSeconds for the pin, and
// the commands between.
constexpr float ReadySeconds = 1.3f;
constexpr float PinSeconds = 0.5f;
// The bot is taken to go on at this share of its speed, up steps, down slopes and
// along walls, in steps of at most WalkStepSeconds. In 14,000 moments of recorded play
// on four maps, 1.3 s later a moving bot was 187 to 191 units from where it had stood,
// 140 to 155 from where its speed led through walls, 113 to 128 from where it led along
// them, and 111 to 121 at four fifths of its speed: some stop or turn.
constexpr float AheadShare = 0.8f;
constexpr float FullShare = 1.0f;
constexpr float WalkStepSeconds = 0.35f;
constexpr float StepHeight = 18.0f;
constexpr float StepDown = 42.0f;
// Before the grenade comes out, the throw has to work from these places too: half as
// far and as far as the bot can run. What fails there is not begun, and nobody sees it.
constexpr std::array<float, 2> DoubtShares = { 0.4f, FullShare };
// Until the pin is out the bot looks this often whether the throw still works from
// where it will be. The pin stays in while it does not, and after LeadBlockedSeconds
// the grenade goes away. Replayed on recorded ways before RunsNear was asked, bots that
// waited BlockedSeconds gave up 46 of a hundred throws instead of 37.
constexpr float RecheckSeconds = 0.2f;
constexpr float LeadBlockedSeconds = 1.5f;
// A plan not begun by then is dropped: a few commands decide, but none come while the bot's
// route holds it or it talks to a hostage, and the enemy is soon elsewhere.
constexpr float DoubtSeconds = 0.5f;
// The thrower runs on while the fuse burns. A flash has to stay out of its sight, and an
// explosive NearestThrow from it, at this many moments until it goes off.
constexpr int LaterEyes = 3;

// With bot_brain_grenade_run. The policy, whose self-play had no grenades, lets go of the
// movement keys once it holds one: in 997 throws of 18 games a fifth of the bots stood as the
// grenade came to hand and 44 per cent as it left, four in five of them without a key. Of 5331
// throws by professionals 18 per cent were made standing, no kind of grenade more than another.
// A bot at least this fast, in units per second, is on its way. So is one that the policy has
// set out, as half of the slower ones were when they planned a throw.
constexpr float OnTheWaySpeed = 50.0f;
// About what it runs until the grenade leaves.
constexpr float RunReach = 325.0f;
// A way is free if the map leaves the bot this share of its run. With half of it, 9 of 126
// running bots stood at a wall as the grenade left.
constexpr float FreeShare = 0.9f;
// Nearer its end than this a route shows no way any more.
constexpr float RouteEnd = 64.0f;
// One that gets nowhere for so long runs into something, and moves as it otherwise would.
constexpr float RunsIntoSeconds = 0.3f;

// An enemy the bot saw within RememberSeconds but not for HiddenSeconds has
// taken cover where the bot last saw it.
constexpr float HiddenSeconds = 0.5f;
constexpr float RememberSeconds = 4.0f;
constexpr float NearestThrow = 350.0f;
constexpr float FarthestThrow = 1300.0f;
// Below this health an enemy in cover gets an explosive rather than a flash.
constexpr float WeakEnemyHealth = 60.0f;
// An explosive goes off this near the enemy, this far from any teammate.
constexpr float ExplosiveReach = 120.0f;
constexpr float ExplosiveTeammateDistance = 300.0f;
// A flash goes off where the enemy's eyes see it and the thrower's do not,
// this near the enemy, and where no teammate this near sees it.
constexpr float FlashReach = 450.0f;
constexpr float FlashTeammateDistance = 1000.0f;
constexpr float StandingEyeHeight = 17.0f;
// Teammates leave a spot another teammate threw at alone this long.
constexpr float SharedTargetSeconds = 3.0f;
constexpr float SharedTargetDistance = 300.0f;

// A bot throws ahead of itself once it has seen no enemy for this long; a team
// throws ahead at a place once in EntrySharedSeconds.
constexpr float EntryQuietSeconds = 5.0f;
constexpr float EntrySharedSeconds = 15.0f;

// Smoke shuts off a likely place enemies show up from, in sight this far
// away, when the team contests the ground: terrorists where enemies show up
// often before the bomb is down, anyone with an enemy seen lately.
constexpr float SmokeShare = 0.25f;
constexpr float NearestSmoke = 500.0f;
constexpr float FarthestSmoke = 1800.0f;
constexpr float SmokeReach = 150.0f;
constexpr float ContestedRate = 2.0f;
constexpr float ContestedSeconds = 6.0f;
// A team smokes a place once while its last smoke there lasts.
constexpr float SmokeLastsSeconds = 18.0f;
constexpr float SmokeCoverDistance = 350.0f;
// Below the place's heads, its floor.
constexpr float FloorProbe = 200.0f;

// Throws ahead of an enemy and smokes, with the presence table on: a place is
// worth one if a living enemy was near it at that time in PresenceShare of
// people's games, or if the team saw one within SeenReach of it lately. On bots'
// own throws that refused 48 per cent of those thrown ahead, four fifths of
// which were wasted.
constexpr float PresenceShare = 0.5f;
constexpr float SeenReach = 1000.0f;
constexpr float SeenSeconds = 10.0f;
// From the plan to the burst: the grenade comes to hand and its pin out in
// 1.2 s, the bot turns, and the fuse burns.
constexpr float PlanToBurstSeconds = 3.35f;
// A throw begun and given up is none: with one of the settings on it may be
// begun again after this long.
constexpr float GivenUpSeconds = 3.0f;

// People's places, the most used first: a few are tried, each from the views
// people threw with there, then turned and tilted by these steps toward the
// place from the best view so far, a few flights at each command so that no
// frame waits for them all.
constexpr int PeoplePlaces = 4;
constexpr int PeopleFlightsPerCommand = 4;
constexpr float PeopleReach = 150.0f;
// A flight this near is good enough to stop looking.
constexpr float PeopleGoodReach = 60.0f;
struct ViewStep {
    float pitch;
    float yaw;
};
constexpr std::array<ViewStep, 8> PeopleSteps = { { { -4.0f, 0.0f }, { 4.0f, 0.0f }, { 0.0f, -3.0f }, { 0.0f, 3.0f },
    { -2.0f, 0.0f }, { 2.0f, 0.0f }, { 0.0f, -1.5f }, { 0.0f, 1.5f } } };

// Buying: once ZBot has had its time to buy, a bot with a primary weapon, or
// money enough for one later, buys its grenades in this order.
constexpr float BuyAfterSeconds = 2.0f;
constexpr int SavingAccount = 2500;
constexpr std::array<const GrenadeKind *, 4> TerroristBuys = { &Flashbang, &SmokeGrenade, &HeGrenade, &Flashbang };
constexpr std::array<const GrenadeKind *, 4> CounterTerroristBuys = { &HeGrenade, &Flashbang, &SmokeGrenade,
    &Flashbang };

// Where the thrower's eyes are and how it moves as the grenade leaves its hand, and
// where its eyes are after that: none without bot_brain_grenade_lead.
struct Stance {
    Vector eye;
    Vector velocity;
    std::array<Vector, LaterEyes> later {};
    int laterCount = 0;
};

struct Plan {
    const GrenadeKind *kind = nullptr;
    GrenadePlan why = GrenadePlan::Hidden;
    // The place the throw is for, as the plan was made for it and as the team's
    // memory has it.
    Vector target;
    Vector remembered;
    // The last aim was for the target instead of the planned burst.
    bool aimsAtTarget = false;
    // The log has it as given up.
    bool logged = false;
    // The view to throw from, as v_angle holds it, where that throw bursts,
    // and when the bot last aimed it.
    float pitch = 0.0f;
    float yaw = 0.0f;
    Vector burst;
    float aimedAt = 0.0f;
    // How far from burst the last aim bursts, and since when the bot has
    // found no throw from where it is, 0 while it has one.
    float aimedMiss = 0.0f;
    float blockedSince = 0.0f;
    // When it was planned, and when the bot began it, which it does once the plan has
    // worked from all of DoubtShares; doubts counts those tried.
    float plannedAt = 0.0f;
    float since = 0.0f;
    bool begun = false;
    int doubts = 0;
    bool selected = false;
    // When the bot let go of fire with the pin out, 0 before.
    float releasedAt = 0.0f;
};

// Looking for a throw at people's places, over several commands.
struct PeopleSearch {
    int count = 0;    // 0 while the bot does not look
    int place = 0;
    int flight = 0;   // of this place
    std::array<bb_nade_place, PeoplePlaces> places {};
    // The view that burst nearest the place, safe or not, and the best safe one.
    bool flew = false;
    float nearest = 0.0f;
    float pitch = 0.0f;
    float yaw = 0.0f;
    Vector burst;
    bool safe = false;
    float safeMiss = 0.0f;
    Plan plan;
};

// How the bot moves while it plans and makes a throw.
struct Feet {
    BotBrainGrenadeFeet move = BotBrainGrenadeFeet::Own;
    // With Run: whether it follows its route, the way it runs, and since when it has been
    // slower than OnTheWaySpeed, 0 while it is not.
    bool follows = false;
    float yaw = 0.0f;
    float slowSince = 0.0f;
};

struct GrenadeSlot {
    Plan plan;
    PeopleSearch search;
    BotBrainGrenadeFacts facts;
    Feet feet;
    float nextPlanTime = 0.0f;
    // When the log next counts that it carries the bomb.
    float carrierLogTime = 0.0f;
    // m_fRoundStartTime of the round the bot bought its grenades in, and of
    // the round it threw ahead of itself in.
    float boughtRound = -1.0f;
    float entryRound = -1.0f;
};

struct Recent {
    float time = -1.0f;
    Vector point;
};

constexpr int TeamCount = 2;
constexpr int RecentThrows = 4;

std::array<GrenadeSlot, MAX_CLIENTS + 1> g_grenadeSlots;
// Planned throws let go of since they were last asked for.
int g_throws = 0;
// Per team, the last smokes, and the last spots explosives and flashes were
// thrown at.
std::array<std::array<Recent, RecentThrows>, TeamCount> g_smokes;
std::array<std::array<Recent, RecentThrows>, TeamCount> g_targets;

int TeamIndex(const CCSBot *bot) {
    return bot->m_iTeam == TERRORIST ? 0 : 1;
}

bool RecentlyNear(const std::array<Recent, RecentThrows> &recent, const Vector &point, float seconds, float distance) {
    for (const Recent &entry : recent) {
        if (entry.time >= 0.0f && gpGlobals->time - entry.time < seconds && (entry.point - point).Length() < distance) {
            return true;
        }
    }

    return false;
}

bool LeadOn() {
    return cv_bot_brain_grenade_lead.value != 0.0f;
}

bool RunOn() {
    return cv_bot_brain_grenade_run.value != 0.0f;
}

// Whether one of the settings decides: today's rules stay as they are without.
bool SettingsOn() {
    return cv_bot_brain_grenade_presence.value != 0.0f || cv_bot_brain_grenade_places.value != 0.0f || LeadOn();
}

void Forget(std::array<Recent, RecentThrows> &recent, const Vector &point, float time) {
    for (Recent &entry : recent) {
        if (entry.time == time && entry.point == point) {
            entry = Recent();
        }
    }
}

void Remember(std::array<Recent, RecentThrows> &recent, const Vector &point) {
    auto oldest = std::min_element(recent.begin(), recent.end(),
        [](const Recent &left, const Recent &right) { return left.time < right.time; });
    oldest->time = gpGlobals->time;
    oldest->point = point;
}

Vector EyeOf(const CBaseEntity *entity) {
    return entity->pev->origin + entity->pev->view_ofs;
}

bool Clear(const Vector &from, const Vector &to, edict_t *ignore) {
    TraceResult trace;
    UTIL_TraceLine(from, to, ignore_monsters, ignore, &trace);
    return trace.flFraction >= 1.0f;
}

// Moves a player on the ground from origin at velocity for seconds. A wall turns both
// along it.
void Walk(CCSBot *bot, float seconds, Vector &origin, Vector &velocity) {
    const int hull = (bot->pev->flags & FL_DUCKING) != 0 ? head_hull : human_hull;
    TraceResult trace;
    const auto move = [&](const Vector &way) {
        UTIL_TraceHull(origin, origin + way, ignore_monsters, hull, bot->edict(), &trace);
        // The engine lets a hull that is stuck through everything.
        origin = trace.fAllSolid != 0 ? origin : trace.vecEndPos;
    };
    move(Vector(0.0f, 0.0f, StepHeight));
    move(velocity * seconds);
    if (trace.flFraction < 1.0f) {
        const float left = seconds * (1.0f - trace.flFraction);
        const Vector wall(trace.vecPlaneNormal.x, trace.vecPlaneNormal.y, 0.0f);
        velocity = velocity - wall * DotProduct(velocity, wall);
        move(velocity * left);
    }

    move(Vector(0.0f, 0.0f, -StepHeight - StepDown));
}

Vector VelocityAt(float yaw, float speed) {
    return Vector(std::cos(yaw / DegreesPerRadian), std::sin(yaw / DegreesPerRadian), 0.0f) * speed;
}

// Whether the map leaves a run of seconds toward yaw free.
bool RunsFree(CCSBot *bot, float yaw, float seconds) {
    Vector origin = bot->pev->origin;
    Vector velocity = VelocityAt(yaw, bot->pev->maxspeed);
    const int steps = static_cast<int>(std::ceil(seconds / WalkStepSeconds));
    for (int step = 0; step < steps; step++) {
        Walk(bot, seconds / static_cast<float>(steps), origin, velocity);
    }

    return (origin - bot->pev->origin).Length2D() >= bot->pev->maxspeed * seconds * FreeShare;
}

// How a bot without a throw would move if it planned one now: one that stands stays, and one on
// its way follows its route. Where that is about to end, is missing or leads back, as it did in
// two plans of five, the bot goes on the way it runs, if the map leaves it free.
Feet FeetFor(CCSBot *bot, const BotBrainGrenadeFacts &facts) {
    Feet feet;
    if (!RunOn()) {
        return feet;
    }

    const bool runs = bot->pev->velocity.Length2D() >= OnTheWaySpeed;
    if (!runs && !facts.wantsToMove) {
        feet.move = BotBrainGrenadeFeet::Stand;
        return feet;
    }

    feet.yaw = UTIL_VecToYaw(bot->pev->velocity);
    const bool leads = facts.hasWay && facts.wayLeft >= RunReach;
    const bool back =
        runs && std::fabs(static_cast<float>(NormalizeAngle(facts.wayYaw - feet.yaw))) > RightAngle;
    if (leads && !back) {
        feet.move = BotBrainGrenadeFeet::Run;
        feet.follows = true;
        feet.yaw = facts.wayYaw;
        return feet;
    }

    const bool free = runs && RunsFree(bot, feet.yaw, ReadySeconds);
    if (free || leads) {
        feet.move = BotBrainGrenadeFeet::Run;
        feet.follows = !free;
        feet.yaw = free ? feet.yaw : facts.wayYaw;
    }

    return feet;
}

// Has a standing bot set out once its policy does, turns a running one with its route, has one
// whose own way ends at a wall take the route, and leaves one that runs into something to its
// other rules.
void KeepMoving(CCSBot *bot, const BotBrainGrenadeFacts &facts, Feet &feet) {
    // Held on its place, a bot whose policy pressed a key passed for a stuck one after 0.3 s:
    // ZBot walked 42 of 69 such bots away for a second, and most then had to stand again.
    if (feet.move == BotBrainGrenadeFeet::Stand && facts.wantsToMove) {
        feet = FeetFor(bot, facts);
    }

    if (feet.move != BotBrainGrenadeFeet::Run) {
        return;
    }

    const bool leads = facts.hasWay && facts.wayLeft > RouteEnd;
    feet.follows = leads && (feet.follows || !RunsFree(bot, feet.yaw, WalkStepSeconds));
    if (feet.follows) {
        feet.yaw = facts.wayYaw;
    }

    if (bot->pev->velocity.Length2D() >= OnTheWaySpeed) {
        feet.slowSince = 0.0f;
    } else if (feet.slowSince == 0.0f) {
        feet.slowSince = gpGlobals->time;
    } else if (gpGlobals->time - feet.slowSince >= RunsIntoSeconds) {
        feet = Feet();
    }
}

// The bot's stance in seconds, going on at share of its speed, or of a run where feet has it
// run; as it is now without bot_brain_grenade_lead. It takes some 25 traces, less than half a
// flight.
Stance StanceIn(CCSBot *bot, const Feet &feet, float seconds, float share) {
    Stance stance;
    stance.eye = EyeOf(bot);
    stance.velocity = bot->pev->velocity;
    if (!LeadOn()) {
        return stance;
    }

    const Vector level = feet.move == BotBrainGrenadeFeet::Run
        ? VelocityAt(feet.yaw, bot->pev->maxspeed)
        : Vector(bot->pev->velocity.x, bot->pev->velocity.y, 0.0f);
    Vector origin = bot->pev->origin;
    Vector velocity = level * share;
    const int steps = static_cast<int>(std::ceil(seconds / WalkStepSeconds));
    for (int step = 0; step < steps; step++) {
        Walk(bot, seconds / static_cast<float>(steps), origin, velocity);
    }

    if (steps > 0) {
        stance.eye = origin + bot->pev->view_ofs;
        stance.velocity = velocity;
    }

    // From here on at full speed: what the bot sees on the way it sees sooner.
    velocity = steps > 0 ? velocity * (FullShare / share) : level;
    for (Vector &eye : stance.later) {
        Walk(bot, FuseSeconds / static_cast<float>(LaterEyes), origin, velocity);
        eye = origin + bot->pev->view_ofs;
        stance.laterCount++;
    }

    return stance;
}

// The same where it most likely is by then: one that is led there runs at full speed.
Stance StanceIn(CCSBot *bot, const Feet &feet, float seconds) {
    return StanceIn(bot, feet, seconds, feet.move == BotBrainGrenadeFeet::Run ? FullShare : AheadShare);
}

// Whether the thrower sees a burst from its stance or from where it is after it.
bool SeesBurst(CCSBot *bot, const Stance &stance, const Vector &burst) {
    const auto later = stance.later.begin();
    return Clear(stance.eye, burst, bot->edict())
        || std::any_of(later, later + stance.laterCount,
            [&](const Vector &eye) { return Clear(eye, burst, bot->edict()); });
}

// Whether a burst is within NearestThrow of where the thrower is after its stance. Replayed
// on recorded ways, bots that asked only where they let go ran near their own explosives
// half as often again as without bot_brain_grenade_lead.
bool RunsNear(const Stance &stance, const Vector &burst) {
    const auto later = stance.later.begin();
    return std::any_of(later, later + stance.laterCount,
        [&](const Vector &eye) { return (burst - eye).Length() < NearestThrow; });
}

// How long until the grenade of kind can leave the bot's hand.
float SecondsToReady(const CCSBot *bot, const GrenadeKind &kind) {
    const CBasePlayerWeapon *weapon = static_cast<CBasePlayerWeapon *>(bot->m_pActiveItem);
    if (weapon == nullptr || weapon->m_iId != kind.weaponId) {
        return ReadySeconds;
    }

    if (weapon->m_flStartThrow == 0.0f) {
        return std::clamp(bot->m_flNextAttack + PinSeconds, PinSeconds, ReadySeconds);
    }

    return std::clamp(weapon->m_flTimeWeaponIdle - UTIL_WeaponTimeBase(), 0.0f, PinSeconds);
}

// The pitch and speed a grenade leaves the hand with, for a view's pitch.
void ThrowAt(float pitch, float &lifted, float &speed) {
    lifted = pitch < 0.0f ? -ThrowLiftDegrees + pitch * (RightAngle - ThrowLiftDegrees) / RightAngle
                          : -ThrowLiftDegrees + pitch * (RightAngle + ThrowLiftDegrees) / RightAngle;
    speed = std::min((RightAngle - lifted) * ThrowSpeedPerDegree, MaxThrowSpeed);
}

// How far beside bearing, in degrees of yaw, a thrower moving at carried has to
// throw for the grenade to fly along it. A bot that ran across its throw
// mostly found none: the grenade went up to 375 units off to the side in 1.5 s.
float Lead(const Vector &carried, float bearing, float pitch) {
    float lifted = 0.0f;
    float speed = 0.0f;
    ThrowAt(pitch, lifted, speed);
    const float along = std::hypot(carried.x, carried.y);
    const float across = along * std::sin((UTIL_VecToYaw(carried) - bearing) / DegreesPerRadian);
    const float level = std::max(speed * std::cos(lifted / DegreesPerRadian), 1.0f);
    return -std::asin(std::clamp(across / level, -1.0f, 1.0f)) * DegreesPerRadian;
}

// Where a grenade thrown from eye with the view at pitch and yaw, by a
// thrower moving at carried, goes off; false when the throw cannot be made, flies
// into the sky or is a smoke that would not settle.
bool Burst(const GrenadeKind &kind, edict_t *thrower, const Vector &eye, const Vector &carried, float pitch, float yaw,
    Vector &burst) {
    float lifted = 0.0f;
    float speed = 0.0f;
    ThrowAt(pitch, lifted, speed);
    UTIL_MakeVectors(Vector(lifted, yaw, 0.0f));
    const Vector forward = gpGlobals->v_forward;
    Vector position = eye + forward * ReleaseDistance;
    if (!Clear(eye, position, thrower)) {
        return false;
    }

    const float gravity = kind.gravity * g_psv_gravity->value;
    Vector velocity = forward * speed + carried;
    bool resting = false;
    int bounces = 0;
    for (float time = 0.0f; time < LongestSmokeSeconds; time += StepSeconds) {
        if (time >= FuseSeconds && (resting || !kind.burstsOnGround)) {
            burst = position;
            return true;
        }

        if (resting) {
            continue;
        }

        velocity.z -= gravity * StepSeconds * 0.5f;
        TraceResult trace;
        UTIL_TraceLine(position, position + velocity * StepSeconds, ignore_monsters, thrower, &trace);
        if (trace.fAllSolid) {
            return false;
        }

        position = trace.vecEndPos;
        // Traces pass through the sky, but a grenade stalls in it and drops
        // short.
        if (UTIL_PointContents(position) == CONTENTS_SKY) {
            return false;
        }

        if (trace.flFraction < 1.0f) {
            const Vector normal = trace.vecPlaneNormal;
            velocity = velocity - normal * (DotProduct(velocity, normal) * (2.0f - kind.friction));
            position = position + normal * SurfaceGap;
            if (bounces >= MaxBounces) {
                resting = true;
                continue;
            }

            bounces++;
            if (normal.z > FloorNormal) {
                const bool rolls = velocity.z < g_psv_gravity->value * ServerFrameSeconds;
                if (rolls && velocity.Length() >= StopSpeed) {
                    const Vector slide = position + Vector(velocity.x, velocity.y, 0.0f) * SlideSeconds;
                    UTIL_TraceLine(position, slide, ignore_monsters, thrower, &trace);
                    position = trace.vecEndPos;
                }

                if (rolls || velocity.Length() < StopSpeed) {
                    velocity = g_vecZero;
                    resting = true;
                    continue;
                }
            }
        }

        velocity.z -= gravity * StepSeconds * 0.5f;
    }

    return false;
}

// The view to throw from in stance at which miss, of a burst point, is least: a
// coarse sweep of pitches toward target, then nearby views. miss is negative for a
// burst no good at all.
template <typename Miss>
bool ChooseThrow(const GrenadeKind &kind, CCSBot *bot, const Stance &stance, const Vector &target, float reach,
    Miss miss, Plan &plan) {
    const Vector eye = stance.eye;
    const Vector carried = stance.velocity;
    const float direction = UTIL_VecToYaw(target - eye);
    const auto bearingAt = [&](float pitch) {
        return SettingsOn() ? direction + Lead(carried, direction, pitch) : direction;
    };
    bool found = false;
    float best = 0.0f;
    float bestPitch = 0.0f;
    float bestYaw = direction;
    Vector bestBurst;
    const auto consider = [&](float pitch, float yaw) {
        Vector burst;
        if (!Burst(kind, bot->edict(), eye, carried, pitch, yaw, burst)) {
            return;
        }

        const float score = miss(burst);
        if (score >= 0.0f && (!found || score < best)) {
            found = true;
            best = score;
            bestPitch = pitch;
            bestYaw = yaw;
            bestBurst = burst;
        }
    };

    for (float pitch = HighestPitch; pitch <= LowestPitch; pitch += CoarsePitchStep) {
        consider(pitch, bearingAt(pitch));
    }

    if (!found) {
        return false;
    }

    const float coarsePitch = bestPitch;
    for (float pitch = coarsePitch - FinePitchReach; pitch <= coarsePitch + FinePitchReach; pitch += FinePitchStep) {
        consider(pitch, bearingAt(pitch));
    }

    const float finePitch = bestPitch;
    for (const float offset : FineYawOffsets) {
        consider(finePitch, bearingAt(finePitch) + offset);
    }

    if (best > reach) {
        return false;
    }

    plan.kind = &kind;
    plan.pitch = bestPitch;
    plan.yaw = bestYaw;
    plan.burst = bestBurst;
    plan.aimedAt = gpGlobals->time;
    return true;
}

// How far from the planned burst a throw from stance bursts, negative for a flash in
// the thrower's sight and an explosive it runs near.
float ReplanMiss(CCSBot *bot, const Stance &stance, const Plan &plan, const Vector &burst) {
    if ((plan.kind->weaponId == WEAPON_FLASHBANG && SeesBurst(bot, stance, burst))
        || (plan.kind->weaponId == WEAPON_HEGRENADE && RunsNear(stance, burst))) {
        return -1.0f;
    }

    return (burst - plan.burst).Length();
}

bool AimAtTarget(CCSBot *bot, const Stance &stance, Plan &plan);

// Aims the plan's throw again from stance, for a burst near the planned one, and
// notes when there is none.
void Reaim(CCSBot *bot, const Stance &stance, Plan &plan) {
    // The plan was made 1.2 s ago, some 250 units away for a running bot. Asking
    // only for a burst near the one it found there, bots in self-play put two in
    // five of the grenades they had taken out away again. Any burst that would
    // have done for the plan will do; the two are tried in turn, so that no command
    // takes more flights than before.
    plan.aimsAtTarget = SettingsOn() && plan.blockedSince != 0.0f && !plan.aimsAtTarget;
    if (plan.aimsAtTarget) {
        if (AimAtTarget(bot, stance, plan)) {
            plan.blockedSince = 0.0f;
        }

        plan.aimedAt = gpGlobals->time;
        return;
    }

    const auto miss = [&](const Vector &burst) {
        return ReplanMiss(bot, stance, plan, burst);
    };

    Plan aimed = plan;
    const float now = gpGlobals->time;
    plan.aimedAt = now;
    if (!ChooseThrow(*plan.kind, bot, stance, plan.burst, ReaimReach, miss, aimed)) {
        if (plan.blockedSince == 0.0f) {
            plan.blockedSince = now;
        }

        return;
    }

    plan.pitch = aimed.pitch;
    plan.yaw = aimed.yaw;
    plan.aimedMiss = (aimed.burst - plan.burst).Length();
    plan.blockedSince = 0.0f;
}

// Whether a living teammate of bot is within distance of point, and, when
// sight is asked for, sees it.
bool TeammateNear(CCSBot *bot, const Vector &point, float distance, bool sight) {
    for (int index = 1; index <= gpGlobals->maxClients; index++) {
        CBasePlayer *player = UTIL_PlayerByIndex(index);
        if (!UTIL_IsValidPlayer(player) || player == bot || !player->IsAlive() || player->m_iTeam != bot->m_iTeam) {
            continue;
        }

        if ((player->pev->origin - point).Length() < distance
            && (!sight || Clear(EyeOf(player), point, player->edict()))) {
            return true;
        }
    }

    return false;
}

// kind if the bot carries one, else nullptr.
const GrenadeKind *Carried(CCSBot *bot, const GrenadeKind &kind) {
    for (CBasePlayerItem *item = bot->m_rgpPlayerItems[GRENADE_SLOT]; item != nullptr; item = item->m_pNext) {
        if (item->m_iId == kind.weaponId) {
            return &kind;
        }
    }

    return nullptr;
}

// Begins a throw at target, which the team remembers as remembered; with
// bot_brain_grenade_lead only once Doubt has tried it.
void Start(GrenadeSlot &slot, const Plan &plan, GrenadePlan why, const Vector &target, const Vector &remembered) {
    slot.plan = plan;
    slot.plan.why = why;
    slot.plan.target = target;
    slot.plan.remembered = remembered;
    slot.plan.plannedAt = gpGlobals->time;
    slot.plan.since = gpGlobals->time;
    slot.plan.begun = !LeadOn();
}

// Tells the log, once, that plan came to no throw.
void LogGivenUp(CCSBot *bot, Plan &plan, GrenadeReason reason) {
    if (plan.logged) {
        return;
    }

    const CBasePlayerWeapon *weapon = static_cast<CBasePlayerWeapon *>(bot->m_pActiveItem);
    const bool pinOut = weapon != nullptr && weapon->m_iId == plan.kind->weaponId && weapon->m_flStartThrow != 0.0f;
    GrenadeLog_GivenUp(bot, plan.why, plan.kind->weaponId, reason, gpGlobals->time - plan.since, pinOut);
    plan.logged = true;
}

// Gives a throw up before the grenade has left the hand.
void GiveUp(CCSBot *bot, GrenadeSlot &slot, GrenadeReason reason) {
    Plan plan = slot.plan;
    slot.plan = Plan();
    if (plan.kind == nullptr || plan.releasedAt != 0.0f) {
        return;
    }

    if (plan.begun) {
        LogGivenUp(bot, plan, reason);
    }

    // A plan not begun is none, also when its setting has just gone off.
    if (plan.begun && !SettingsOn()) {
        return;
    }

    // Nothing was thrown there: neither the bot nor its team is done with it,
    // but the grenade it puts away does not come straight out again.
    const int team = TeamIndex(bot);
    Forget(plan.kind->burstsOnGround ? g_smokes[team] : g_targets[team], plan.remembered, plan.plannedAt);
    if (plan.why == GrenadePlan::Entry || plan.why == GrenadePlan::People) {
        slot.entryRound = -1.0f;
    }

    if (plan.begun) {
        slot.nextPlanTime = gpGlobals->time + GivenUpSeconds;
    }
}

// Tries a plan not yet begun from one more place the bot may be at by then, a sweep of
// flights at a command. The bot begins it once it has worked from all of them.
void Doubt(CCSBot *bot, GrenadeSlot &slot) {
    Plan &plan = slot.plan;
    Plan tried = plan;
    Reaim(bot, StanceIn(bot, slot.feet, ReadySeconds, DoubtShares[static_cast<std::size_t>(plan.doubts)]), tried);
    if (tried.blockedSince != 0.0f) {
        if (tried.aimsAtTarget) {
            GrenadeLog_Refused(bot, plan.why, GrenadeReason::Narrow);
            GiveUp(bot, slot, GrenadeReason::Blocked);
            return;
        }

        // The target itself is next.
        plan.blockedSince = tried.blockedSince;
        return;
    }

    plan.blockedSince = 0.0f;
    plan.aimsAtTarget = false;
    plan.doubts++;
    plan.begun = plan.doubts == static_cast<int>(DoubtShares.size());
    plan.since = gpGlobals->time;
}

// Whether an enemy is likely enough near point when a grenade planned now goes
// off there. Without the table every place is worth a throw.
bool LikelyThere(CCSBot *bot, const bb_world *world, const bb_coordinator *team, const Vector &point) {
    const int brainTeam = bot->m_iTeam == TERRORIST ? BB_TEAM_TERRORIST : BB_TEAM_CT;
    const bb_vec3 place = { point.x, point.y, point.z };
    const float burstAt = gpGlobals->time - CSGameRules()->m_fRoundStartTime + PlanToBurstSeconds;
    float share = 0.0f;
    if (cv_bot_brain_grenade_presence.value == 0.0f
        || bb_world_enemy_share(world, brainTeam, place, burstAt, &share) == 0 || share >= PresenceShare) {
        return true;
    }

    return bb_coordinator_saw_enemy(team, place, SeenReach, SeenSeconds, gpGlobals->time) != 0;
}

void BuyGrenades(CCSBot *bot, GrenadeSlot &slot) {
    const float roundStart = CSGameRules()->m_fRoundStartTime;
    if (slot.boughtRound == roundStart || bot->IsBuying() || gpGlobals->time - roundStart < BuyAfterSeconds
        || !bot->CanPlayerBuy(false)) {
        return;
    }

    slot.boughtRound = roundStart;
    if (bot->m_rgpPlayerItems[PRIMARY_WEAPON_SLOT] == nullptr && bot->m_iAccount < SavingAccount) {
        return;
    }

    GrenadeLog_BeforeBuying(bot);

    const auto &order = bot->m_iTeam == TERRORIST ? TerroristBuys : CounterTerroristBuys;
    for (const GrenadeKind *kind : order) {
        bot->ClientCommand(kind->buyCommand);
    }

    GrenadeLog_AfterBuying(bot);
}

// A flash that goes off where an enemy's eyes at enemyEye see it and the
// bot's do not, with no teammate near seeing it.
bool PlanFlash(CCSBot *bot, const Stance &stance, const GrenadeKind &flash, const Vector &enemyEye, Plan &plan) {
    const auto miss = [&](const Vector &burst) {
        if (SeesBurst(bot, stance, burst) || !Clear(burst, enemyEye, bot->edict())
            || TeammateNear(bot, burst, FlashTeammateDistance, true)) {
            return -1.0f;
        }

        return (burst - enemyEye).Length();
    };

    return ChooseThrow(flash, bot, stance, enemyEye, FlashReach, miss, plan);
}

// An explosive that goes off at target, away from the bot and its teammates.
bool PlanExplosive(CCSBot *bot, const Stance &stance, const GrenadeKind &explosive, const Vector &target,
    Plan &plan) {
    const auto miss = [&](const Vector &burst) {
        if ((burst - stance.eye).Length() < NearestThrow || RunsNear(stance, burst)
            || TeammateNear(bot, burst, ExplosiveTeammateDistance, false)) {
            return -1.0f;
        }

        return (burst - target).Length();
    };

    return ChooseThrow(explosive, bot, stance, target, ExplosiveReach, miss, plan);
}

// An enemy that took cover gets an explosive if it is weak or the bot has no
// flash, else a flash that goes off around its corner, for the bot to
// follow up.
bool PlanForHiddenEnemy(CCSBot *bot, GrenadeSlot &slot, const Stance &stance) {
    CBasePlayer *enemy = bot->GetEnemy();
    const float since = bot->GetTimeSinceLastSawEnemy();
    if (enemy == nullptr || !enemy->IsAlive() || since < HiddenSeconds || since > RememberSeconds) {
        return false;
    }

    const Vector target = bot->GetLastKnownEnemyPosition();
    const float distance = (target - stance.eye).Length();
    const int team = TeamIndex(bot);
    const auto refuse = [bot](GrenadeReason reason) {
        GrenadeLog_Refused(bot, GrenadePlan::Hidden, reason);
        return false;
    };
    if (distance < NearestThrow || distance > FarthestThrow) {
        return refuse(GrenadeReason::Distance);
    }

    if (bot->IsVisible(&target)) {
        return refuse(GrenadeReason::Sight);
    }

    if (RecentlyNear(g_targets[team], target, SharedTargetSeconds, SharedTargetDistance)) {
        return refuse(GrenadeReason::Shared);
    }

    const GrenadeKind *explosive = Carried(bot, HeGrenade);
    const GrenadeKind *flash = Carried(bot, Flashbang);
    if (explosive == nullptr && flash == nullptr) {
        return refuse(GrenadeReason::NoneCarried);
    }

    Plan plan;
    const Vector enemyEye = target + Vector(0.0f, 0.0f, StandingEyeHeight);
    if (flash != nullptr && (explosive == nullptr || enemy->pev->health > WeakEnemyHealth)
        && PlanFlash(bot, stance, *flash, enemyEye, plan)) {
        Start(slot, plan, GrenadePlan::Hidden, enemyEye, target);
        Remember(g_targets[team], target);
        return true;
    }

    if (explosive != nullptr && PlanExplosive(bot, stance, *explosive, target, plan)) {
        Start(slot, plan, GrenadePlan::Hidden, target, target);
        Remember(g_targets[team], target);
        return true;
    }

    return refuse(GrenadeReason::NoFlight);
}

// Players carry a flash or an explosive out ahead of ground where enemies
// show up and throw it where those enemies would stand before they look:
// in the demos a grenade held over a second was thrown 63 per cent of the
// time, and 92 per cent of those holds began with no enemy known. Learned
// bots held one 0.5 per cent of the time away from fights, against players'
// 10. A bot that has seen no enemy for a while throws once a round at the
// likeliest place enemies are first seen from where it stands, a flash if
// it has one, unless a teammate threw there lately or no enemy can have run
// there yet: before that was asked, three throws in five came within 10 s of
// the round's start, mostly with the nearest enemy over 1500 units from them.
bool PlanEntry(CCSBot *bot, GrenadeSlot &slot, const Stance &stance, const bb_world *world,
    const bb_coordinator *shared) {
    // First sightings per minute where the bot stands: players began to
    // hold such grenades where the median was 1.4.
    constexpr float EntryRate = 1.0f;
    // The least share of the first sightings from here a place must hold.
    constexpr float EntryShare = 0.25f;
    const float roundStart = CSGameRules()->m_fRoundStartTime;
    const auto refuse = [bot](GrenadeReason reason) {
        GrenadeLog_Refused(bot, GrenadePlan::Entry, reason);
        return false;
    };
    if (world == nullptr) {
        return false;
    }

    if (slot.entryRound == roundStart) {
        return refuse(GrenadeReason::Done);
    }

    if (bot->GetTimeSinceLastSawEnemy() < EntryQuietSeconds) {
        return refuse(GrenadeReason::Quiet);
    }

    const GrenadeKind *flash = Carried(bot, Flashbang);
    const GrenadeKind *explosive = Carried(bot, HeGrenade);
    const int brainTeam = bot->m_iTeam == TERRORIST ? BB_TEAM_TERRORIST : BB_TEAM_CT;
    const bb_vec3 origin = { bot->pev->origin.x, bot->pev->origin.y, bot->pev->origin.z };
    if (flash == nullptr && explosive == nullptr) {
        return refuse(GrenadeReason::NoneCarried);
    }

    if (bb_world_threat_rate(world, brainTeam, origin) < EntryRate) {
        return refuse(GrenadeReason::Rate);
    }

    const Vector eye = stance.eye;
    const int team = TeamIndex(bot);
    bool favoured = false;
    for (int place = 0; place < BB_THREAT_PLACES; place++) {
        bb_vec3 point {};
        float share = 0.0f;
        if (bb_world_threat_place(world, brainTeam, origin, place, &point, &share) == 0 || share < EntryShare) {
            continue;
        }

        favoured = true;

        const Vector heads(point.x, point.y, point.z);
        const float distance = (heads - eye).Length();
        if (distance < NearestThrow || distance > FarthestThrow) {
            refuse(GrenadeReason::Distance);
            continue;
        }

        if (RecentlyNear(g_targets[team], heads, EntrySharedSeconds, SharedTargetDistance)) {
            refuse(GrenadeReason::Shared);
            continue;
        }

        // Where enemies show up over a whole round, none may be yet. The bot
        // asks again, so it may still throw there later in the round.
        if (bb_world_enemy_can_reach(world, brainTeam, point, gpGlobals->time - roundStart) == 0) {
            refuse(GrenadeReason::Reach);
            continue;
        }

        if (!LikelyThere(bot, world, shared, heads)) {
            refuse(GrenadeReason::Presence);
            continue;
        }

        Plan plan;
        const Vector body = heads - Vector(0.0f, 0.0f, StandingEyeHeight);
        const bool flashes = flash != nullptr && PlanFlash(bot, stance, *flash, heads, plan);
        if (flashes || (explosive != nullptr && PlanExplosive(bot, stance, *explosive, body, plan))) {
            Start(slot, plan, GrenadePlan::Entry, flashes ? heads : body, heads);
            Remember(g_targets[team], heads);
            slot.entryRound = roundStart;
            return true;
        }

        refuse(GrenadeReason::NoFlight);
    }

    return favoured ? false : refuse(GrenadeReason::Place);
}

// How far from the people's place at target a throw of kind bursts, negative for
// one that is not safe: the thrower and its teammates near must not see a flash
// or stand near an explosive.
float PeopleMiss(CCSBot *bot, const Stance &stance, const GrenadeKind &kind, const Vector &target,
    const Vector &burst) {
    const bool flash = kind.weaponId == WEAPON_FLASHBANG;
    const bool explosive = kind.weaponId == WEAPON_HEGRENADE;
    if ((flash && (SeesBurst(bot, stance, burst) || TeammateNear(bot, burst, FlashTeammateDistance, true)))
        || (explosive
            && ((burst - stance.eye).Length() < NearestThrow || RunsNear(stance, burst)
                || TeammateNear(bot, burst, ExplosiveTeammateDistance, false)))) {
        return -1.0f;
    }

    return (burst - target).Length();
}

// Aims the plan's throw again for the place it was made for rather than for the
// burst it had found, under the same conditions.
bool AimAtTarget(CCSBot *bot, const Stance &stance, Plan &plan) {
    Plan aimed = plan;
    const Vector target = plan.target;
    bool found = false;
    if (plan.why == GrenadePlan::People) {
        const auto miss = [&](const Vector &burst) {
            return PeopleMiss(bot, stance, *plan.kind, target, burst);
        };
        found = ChooseThrow(*plan.kind, bot, stance, target, PeopleReach, miss, aimed);
    } else if (plan.kind->weaponId == WEAPON_FLASHBANG) {
        found = PlanFlash(bot, stance, *plan.kind, target, aimed);
    } else if (plan.kind->weaponId == WEAPON_HEGRENADE) {
        found = PlanExplosive(bot, stance, *plan.kind, target, aimed);
    } else {
        const auto miss = [&](const Vector &burst) {
            return (burst - target).Length();
        };
        found = ChooseThrow(*plan.kind, bot, stance, target, SmokeReach, miss, aimed);
    }

    if (found) {
        aimed.aimedMiss = 0.0f;
        plan = aimed;
    }

    return found;
}

const GrenadeKind *KindOf(int weaponId) {
    for (const GrenadeKind *kind : { &HeGrenade, &Flashbang, &SmokeGrenade }) {
        if (kind->weaponId == weaponId) {
            return kind;
        }
    }

    return nullptr;
}

// Takes the places people threw at from here at about this time that the bot
// has the grenade for and nothing speaks against, to look for a throw at them. It
// is asked when PlanEntry is, and what it throws is the round's throw ahead.
bool FindPeoplePlaces(CCSBot *bot, GrenadeSlot &slot, const Stance &stance, const bb_world *world,
    const bb_coordinator *shared) {
    const float roundStart = CSGameRules()->m_fRoundStartTime;
    // PlanEntry logs these.
    if (cv_bot_brain_grenade_places.value == 0.0f || world == nullptr || slot.entryRound == roundStart
        || bot->GetTimeSinceLastSawEnemy() < EntryQuietSeconds) {
        return false;
    }

    const auto refuse = [bot](GrenadeReason reason) {
        GrenadeLog_Refused(bot, GrenadePlan::People, reason);
        return false;
    };
    const int brainTeam = bot->m_iTeam == TERRORIST ? BB_TEAM_TERRORIST : BB_TEAM_CT;
    const bb_vec3 origin = { bot->pev->origin.x, bot->pev->origin.y, bot->pev->origin.z };
    const float roundSeconds = gpGlobals->time - roundStart;
    const CCSBotManager *manager = TheCSBots();
    const bool planted = manager != nullptr && manager->IsBombPlanted();
    PeopleSearch &search = slot.search;
    search = PeopleSearch();
    if (bot->m_rgpPlayerItems[GRENADE_SLOT] == nullptr) {
        return refuse(GrenadeReason::NoneCarried);
    }

    std::array<bb_nade_place, PeoplePlaces> places {};
    const int found = bb_world_nade_places(world, brainTeam, origin, roundSeconds, planted ? 1 : 0, places.data(),
        PeoplePlaces);
    if (found == 0) {
        return refuse(GrenadeReason::Place);
    }

    const Vector eye = stance.eye;
    const int team = TeamIndex(bot);
    for (int index = 0; index < found; index++) {
        const bb_nade_place &place = places[index];
        const GrenadeKind *kind = KindOf(place.weapon_id);
        const Vector target(place.burst.x, place.burst.y, place.burst.z);
        if (kind == nullptr || Carried(bot, *kind) == nullptr) {
            refuse(GrenadeReason::NoneCarried);
            continue;
        }

        const bool smoke = kind->burstsOnGround;
        if (!smoke && (target - eye).Length() < NearestThrow) {
            refuse(GrenadeReason::Distance);
            continue;
        }

        if (smoke ? RecentlyNear(g_smokes[team], target, SmokeLastsSeconds, SmokeCoverDistance)
                  : RecentlyNear(g_targets[team], target, EntrySharedSeconds, SharedTargetDistance)) {
            refuse(GrenadeReason::Shared);
            continue;
        }

        // Smoke is for before they come.
        const bb_vec3 head = { target.x, target.y, target.z + StandingEyeHeight };
        if (!smoke && bb_world_enemy_can_reach(world, brainTeam, head, roundSeconds) == 0) {
            refuse(GrenadeReason::Reach);
            continue;
        }

        if (!LikelyThere(bot, world, shared, target)) {
            refuse(GrenadeReason::Presence);
            continue;
        }

        search.places[search.count] = place;
        search.count++;
    }

    return search.count > 0;
}

// The next view to try at a people's place; false when there is none left.
bool NextPeopleView(const PeopleSearch &search, const bb_nade_place &place, const Vector &eye, float &pitch,
    float &yaw) {
    if (search.flight < place.view_count) {
        pitch = place.views[search.flight].x;
        yaw = place.views[search.flight].y;
        return true;
    }

    const Vector target(place.burst.x, place.burst.y, place.burst.z);
    int step = search.flight - place.view_count;
    // Where none of people's views gives a flight from here, toward the place at
    // least.
    if (!search.flew) {
        pitch = place.view_count > 0 ? place.views[0].x : 0.0f;
        yaw = UTIL_VecToYaw(target - eye);
        return step == 0;
    }

    // The nearest burst turned onto the place, then the steps around it.
    pitch = search.pitch;
    yaw = search.yaw;
    if (step == 0) {
        yaw += UTIL_VecToYaw(target - eye) - UTIL_VecToYaw(search.burst - eye);
        return true;
    }

    step--;
    if (step >= static_cast<int>(PeopleSteps.size())) {
        return false;
    }

    pitch = std::clamp(pitch + PeopleSteps[step].pitch, -RightAngle, RightAngle);
    yaw += PeopleSteps[step].yaw;
    return true;
}

enum class SearchState {
    Looking,
    Found,
    Nothing,
};

// Goes on looking for a throw at people's places, by a few flights.
SearchState SearchPeoplePlaces(CCSBot *bot, GrenadeSlot &slot, const Stance &stance) {
    PeopleSearch &search = slot.search;
    const Vector eye = stance.eye;
    for (int flights = 0; flights < PeopleFlightsPerCommand && search.place < search.count;) {
        const bb_nade_place &place = search.places[search.place];
        const GrenadeKind &kind = *KindOf(place.weapon_id);
        const Vector target(place.burst.x, place.burst.y, place.burst.z);
        float pitch = 0.0f;
        float yaw = 0.0f;
        const bool more = NextPeopleView(search, place, eye, pitch, yaw);
        if (more) {
            search.flight++;
            flights++;
            Vector burst;
            if (Burst(kind, bot->edict(), eye, stance.velocity, pitch, yaw, burst)) {
                const float distance = (burst - target).Length();
                if (!search.flew || distance < search.nearest) {
                    search.flew = true;
                    search.nearest = distance;
                    search.pitch = pitch;
                    search.yaw = yaw;
                    search.burst = burst;
                }

                const bool better = distance <= PeopleReach && (!search.safe || distance < search.safeMiss);
                if (better && PeopleMiss(bot, stance, kind, target, burst) >= 0.0f) {
                    search.safe = true;
                    search.safeMiss = distance;
                    search.plan.kind = &kind;
                    search.plan.pitch = pitch;
                    search.plan.yaw = yaw;
                    search.plan.burst = burst;
                    search.plan.aimedAt = gpGlobals->time;
                }
            }
        }

        if (more && (!search.safe || search.safeMiss > PeopleGoodReach)) {
            continue;
        }

        if (search.safe) {
            Start(slot, search.plan, GrenadePlan::People, target, target);
            Remember(kind.burstsOnGround ? g_smokes[TeamIndex(bot)] : g_targets[TeamIndex(bot)], target);
            slot.entryRound = CSGameRules()->m_fRoundStartTime;
            search = PeopleSearch();
            return SearchState::Found;
        }

        GrenadeLog_Refused(bot, GrenadePlan::People, GrenadeReason::NoFlight);
        search.place++;
        search.flight = 0;
        search.flew = false;
    }

    if (search.place < search.count) {
        return SearchState::Looking;
    }

    search = PeopleSearch();
    return SearchState::Nothing;
}

bool PlanSmoke(CCSBot *bot, GrenadeSlot &slot, const Stance &stance, const bb_world *world,
    const bb_coordinator *shared) {
    const auto refuse = [bot](GrenadeReason reason) {
        GrenadeLog_Refused(bot, GrenadePlan::Smoke, reason);
        return false;
    };
    const GrenadeKind *smoke = Carried(bot, SmokeGrenade);
    if (smoke == nullptr) {
        return refuse(GrenadeReason::NoneCarried);
    }

    if (world == nullptr) {
        return false;
    }

    const int brainTeam = bot->m_iTeam == TERRORIST ? BB_TEAM_TERRORIST : BB_TEAM_CT;
    const bb_vec3 origin = { bot->pev->origin.x, bot->pev->origin.y, bot->pev->origin.z };
    const CCSBotManager *manager = TheCSBots();
    const bool planted = manager != nullptr && manager->IsBombPlanted();
    const bool enemySeen = bot->GetTimeSinceLastSawEnemy() < ContestedSeconds;
    const bool pushing = bot->m_iTeam == TERRORIST && !planted
        && bb_world_threat_rate(world, brainTeam, origin) >= ContestedRate;
    if (!enemySeen && !pushing) {
        return refuse(GrenadeReason::Contested);
    }

    const Vector eye = stance.eye;
    const int team = TeamIndex(bot);
    bool favoured = false;
    for (int place = 0; place < BB_THREAT_PLACES; place++) {
        bb_vec3 point {};
        float share = 0.0f;
        if (bb_world_threat_place(world, brainTeam, origin, place, &point, &share) == 0 || share < SmokeShare) {
            continue;
        }

        favoured = true;
        const Vector heads(point.x, point.y, point.z);
        const float distance = (heads - eye).Length();
        if (distance < NearestSmoke || distance > FarthestSmoke) {
            refuse(GrenadeReason::Distance);
            continue;
        }

        if (!Clear(eye, heads, bot->edict())) {
            refuse(GrenadeReason::Sight);
            continue;
        }

        if (RecentlyNear(g_smokes[team], heads, SmokeLastsSeconds, SmokeCoverDistance)) {
            refuse(GrenadeReason::Shared);
            continue;
        }

        if (!LikelyThere(bot, world, shared, heads)) {
            refuse(GrenadeReason::Presence);
            continue;
        }

        TraceResult trace;
        UTIL_TraceLine(heads, heads - Vector(0.0f, 0.0f, FloorProbe), ignore_monsters, bot->edict(), &trace);
        const Vector floor = trace.vecEndPos;
        const auto miss = [&](const Vector &burst) {
            return (burst - floor).Length();
        };

        Plan plan;
        if (ChooseThrow(*smoke, bot, stance, floor, SmokeReach, miss, plan)) {
            Start(slot, plan, GrenadePlan::Smoke, floor, heads);
            Remember(g_smokes[team], heads);
            return true;
        }

        refuse(GrenadeReason::NoFlight);
    }

    return favoured ? false : refuse(GrenadeReason::Place);
}

// Whether the bot has the grenade of plan in hand with its pin out, or coming
// out: letting go of fire throws it.
bool PinPulled(const CCSBot *bot, const Plan &plan) {
    const CBasePlayerWeapon *weapon = static_cast<CBasePlayerWeapon *>(bot->m_pActiveItem);
    return weapon != nullptr && weapon->m_iId == plan.kind->weaponId && weapon->m_flStartThrow != 0.0f;
}

// Whether the bot's brain sees an enemy, where bot_brain_grenade_run asks it.
bool SeesEnemy(const GrenadeSlot &slot) {
    return RunOn() && slot.facts.seesEnemy;
}

void CarryOut(CCSBot *bot, GrenadeSlot &slot, bool climbs) {
    Plan &plan = slot.plan;
    const float now = gpGlobals->time;
    CBasePlayerWeapon *weapon = static_cast<CBasePlayerWeapon *>(bot->m_pActiveItem);
    const bool holding = weapon != nullptr && weapon->m_iId == plan.kind->weaponId;
    if (plan.releasedAt != 0.0f) {
        if (now - plan.releasedAt >= ReleaseSeconds) {
            plan = Plan();
            if (holding) {
                bot->EquipBestWeapon(MUST_EQUIP);
            }
        }

        return;
    }

    // An enemy in sight, getting away from the bomb and a ladder come first, and
    // a plan does not wait for ever.
    const float patience = LeadOn() ? LeadBlockedSeconds : BlockedSeconds;
    const bool blocked = plan.blockedSince != 0.0f && now - plan.blockedSince >= patience;
    // ZBot takes no enemy while it holds a grenade, so its own word almost never came: an enemy
    // had a clear line to the bot in the last second of 18 throws in a hundred. A grenade whose
    // pin is out cannot be put away, and is thrown as planned.
    const bool enemy = bot->IsEnemyVisible() || (SeesEnemy(slot) && !PinPulled(bot, plan));
    if (now - plan.since > PlanSeconds || blocked || enemy || bot->IsEscapingFromBomb()
        || (climbs && !PinPulled(bot, plan))) {
        const GrenadeReason reason = enemy   ? GrenadeReason::Enemy
            : bot->IsEscapingFromBomb()      ? GrenadeReason::Bomb
            : blocked                        ? GrenadeReason::Blocked
            : now - plan.since > PlanSeconds ? GrenadeReason::TooLong
                                             : GrenadeReason::Ladder;
        GiveUp(bot, slot, reason);
        if (bot->IsUsingGrenade()) {
            bot->EquipBestWeapon(MUST_EQUIP);
        }

        return;
    }

    if (!holding && !plan.selected) {
        bot->SelectItem(plan.kind->className);
        plan.selected = true;
    }
}

// Turns angle toward target as AimSeconds and AimMinDegreesPerSecond allow
// in seconds; returns the degrees left.
float Turn(float &angle, float target, float seconds) {
    const float gap = static_cast<float>(NormalizeAngle(target - angle));
    const float share = std::fabs(gap) * (1.0f - std::exp(-seconds / AimSeconds));
    const float step = std::min(std::fabs(gap), std::max(share, AimMinDegreesPerSecond * seconds));
    angle += std::copysign(step, gap);
    return std::fabs(gap) - step;
}

} // namespace

void BotBrainGrenades_RegisterCVars() {
    CVAR_REGISTER(&cv_bot_brain_grenade_presence);
    CVAR_REGISTER(&cv_bot_brain_grenade_places);
    CVAR_REGISTER(&cv_bot_brain_grenade_lead);
    CVAR_REGISTER(&cv_bot_brain_grenade_run);
    GrenadeLog_RegisterCVars();
}

void BotBrainGrenades_OnEvent(int event, CBaseEntity *entity, CBaseEntity *other) {
    GrenadeLog_OnEvent(event, entity, other);
}

void BotBrainGrenades_Frame() {
    GrenadeLog_Frame();
    const bool ends = GrenadeLog_On() || SettingsOn();
    for (int index = 1; ends && index <= gpGlobals->maxClients; index++) {
        // The dead ask for nothing: a throw they had begun ends here.
        GrenadeSlot &slot = g_grenadeSlots[index];
        CBasePlayer *player = slot.plan.kind != nullptr ? UTIL_PlayerByIndex(index) : nullptr;
        if (UTIL_IsValidPlayer(player) && player->IsBot() && !player->IsAlive() && slot.plan.releasedAt == 0.0f) {
            // The log only watches: without the settings the plan stays as it is.
            if (SettingsOn()) {
                GiveUp(static_cast<CCSBot *>(player), slot, GrenadeReason::Died);
            } else {
                LogGivenUp(static_cast<CCSBot *>(player), slot.plan, GrenadeReason::Died);
            }
        }
    }
}

void BotBrainGrenades_Drop(CCSBot *bot) {
    const int index = bot->entindex();
    if (index <= 0 || index >= static_cast<int>(g_grenadeSlots.size())) {
        return;
    }

    GrenadeSlot &slot = g_grenadeSlots[index];
    slot.search = PeopleSearch();
    GiveUp(bot, slot, GrenadeReason::Blocked);
}

int BotBrainGrenades_TakeThrows() {
    const int throws = g_throws;
    g_throws = 0;
    return throws;
}

void BotBrainGrenades_Reset() {
    GrenadeLog_Reset();
    g_throws = 0;
    g_grenadeSlots.fill(GrenadeSlot());
    for (auto &team : g_smokes) {
        team.fill(Recent());
    }

    for (auto &team : g_targets) {
        team.fill(Recent());
    }
}

void BotBrainGrenades_Update(CCSBot *bot, const bb_world *world, const bb_coordinator *shared, bool climbs,
    const BotBrainGrenadeFacts &facts) {
    const int index = bot->entindex();
    if (index <= 0 || index >= static_cast<int>(g_grenadeSlots.size())) {
        return;
    }

    GrenadeSlot &slot = g_grenadeSlots[index];
    slot.facts = facts;
    GrenadeLog_Live(bot);
    BuyGrenades(bot, slot);
    if (CSGameRules()->IsFreezePeriod()) {
        GiveUp(bot, slot, GrenadeReason::RoundOver);
        slot.search = PeopleSearch();
        return;
    }

    if (BotBrainGrenades_Throwing(bot)) {
        KeepMoving(bot, facts, slot.feet);
        CarryOut(bot, slot, climbs);
        return;
    }

    // ZBot takes a grenade out in the early part of the round and throws it
    // along its path when that part is over; the bot puts it away.
    if (bot->IsUsingGrenade() && !bot->IsThrowingGrenade()) {
        bot->EquipBestWeapon(MUST_EQUIP);
        return;
    }

    // ZBot stays in its attack state a while after the enemy takes cover,
    // when a grenade is most use. A blind bot plans none, but goes on with one.
    const float now = gpGlobals->time;
    if (slot.plan.kind != nullptr && (!LeadOn() || now - slot.plan.plannedAt > DoubtSeconds)) {
        GiveUp(bot, slot, GrenadeReason::Blocked);
    }

    const bool doubts = slot.plan.kind != nullptr;
    const bool looks = slot.search.count > 0 || doubts;
    const bool enemy = bot->IsEnemyVisible() || SeesEnemy(slot);
    if (climbs || (!looks && now < slot.nextPlanTime) || bot->IsThrowingGrenade() || enemy
        || bot->IsDefusingBomb() || bot->IsEscapingFromBomb() || bot->IsCarryingBomb()
        || BotBrainSenses_Blind(bot)) {
        slot.search = PeopleSearch();
        GiveUp(bot, slot, GrenadeReason::Blocked);
        if (GrenadeLog_On() && now >= slot.carrierLogTime && bot->IsCarryingBomb() && !bot->IsEnemyVisible()) {
            slot.carrierLogTime = now + PlanIntervalSeconds;
            GrenadeLog_Refused(bot, GrenadePlan::Entry, GrenadeReason::BombCarrier);
        }

        return;
    }

    if (doubts) {
        KeepMoving(bot, facts, slot.feet);
        Doubt(bot, slot);
        return;
    }

    slot.feet = FeetFor(bot, facts);
    const Stance stance = StanceIn(bot, slot.feet, ReadySeconds);
    if (!looks) {
        slot.nextPlanTime = now + PlanIntervalSeconds;
        GrenadeLog_Asked(bot);
        if (PlanForHiddenEnemy(bot, slot, stance) || PlanSmoke(bot, slot, stance, world, shared)) {
            return;
        }

        if (!FindPeoplePlaces(bot, slot, stance, world, shared)) {
            PlanEntry(bot, slot, stance, world, shared);
            return;
        }
    }

    if (SearchPeoplePlaces(bot, slot, stance) == SearchState::Nothing) {
        PlanEntry(bot, slot, stance, world, shared);
    }
}

bool BotBrainGrenades_Throwing(CCSBot *bot) {
    const int index = bot->entindex();
    return index > 0 && index < static_cast<int>(g_grenadeSlots.size())
        && g_grenadeSlots[index].plan.kind != nullptr && g_grenadeSlots[index].plan.begun;
}

bool BotBrainGrenades_KeepsFromZBot(CCSBot *bot) {
    return RunOn() && BotBrainGrenades_Throwing(bot);
}

BotBrainGrenadeFeet BotBrainGrenades_Feet(CCSBot *bot, float &yaw) {
    if (!RunOn() || !BotBrainGrenades_Throwing(bot)) {
        return BotBrainGrenadeFeet::Own;
    }

    const Feet &feet = g_grenadeSlots[bot->entindex()].feet;
    yaw = feet.yaw;
    return feet.move;
}

bool BotBrainGrenades_Command(CCSBot *bot, const Vector &view, float seconds, bool climbs, usercmd_t &cmd) {
    if (!BotBrainGrenades_Throwing(bot)) {
        return false;
    }

    Plan &plan = g_grenadeSlots[bot->entindex()].plan;
    const Feet &feet = g_grenadeSlots[bot->entindex()].feet;
    if (climbs) {
        cmd.buttons = static_cast<unsigned short>(cmd.buttons & ~(IN_ATTACK | IN_ATTACK2));
        if (plan.releasedAt == 0.0f && PinPulled(bot, plan)) {
            cmd.buttons = static_cast<unsigned short>(cmd.buttons | IN_ATTACK);
        }

        return true;
    }

    // A jump or a duck would throw from elsewhere than the bot aimed from.
    cmd.upmove = 0.0f;
    cmd.buttons = static_cast<unsigned short>(cmd.buttons & ~(IN_ATTACK | IN_ATTACK2 | IN_JUMP | IN_DUCK));
    const Vector planned(plan.pitch, plan.yaw, 0.0f);
    if (plan.releasedAt != 0.0f) {
        cmd.viewangles = planned;
        return true;
    }

    // The pin comes out once the grenade is in hand, and the grenade leaves
    // along the view of the command that lets go of fire, once the pin has
    // been out long enough.
    CBasePlayerWeapon *weapon = static_cast<CBasePlayerWeapon *>(bot->m_pActiveItem);
    const bool inHand = weapon != nullptr && weapon->m_iId == plan.kind->weaponId && bot->m_flNextAttack <= 0.0f
        && weapon->m_flNextPrimaryAttack <= 0.0f;
    const bool pinOut = inHand && weapon->m_flStartThrow != 0.0f
        && weapon->m_flTimeWeaponIdle <= UTIL_WeaponTimeBase();
    const float now = gpGlobals->time;
    // A throw that fails near its burst is tried at its target at the next command.
    const bool triesTarget = LeadOn() && plan.blockedSince != 0.0f && !plan.aimsAtTarget;
    const float interval = pinOut ? ReaimSeconds : RecheckSeconds;
    if ((pinOut || LeadOn()) && (triesTarget || now - plan.aimedAt >= interval)) {
        Reaim(bot, StanceIn(bot, feet, SecondsToReady(bot, *plan.kind)), plan);
    }

    Vector turned(view.x, view.y, 0.0f);
    Turn(turned.x, plan.pitch, seconds);
    Turn(turned.y, plan.yaw, seconds);
    cmd.viewangles = turned;
    if (!inHand) {
        return true;
    }

    Vector burst;
    const bool lands =
        pinOut && Burst(*plan.kind, bot->edict(), EyeOf(bot), bot->pev->velocity, turned.x, turned.y, burst);
    const float miss = lands ? ReplanMiss(bot, StanceIn(bot, feet, 0.0f), plan, burst) : -1.0f;
    if (miss >= 0.0f && miss <= plan.aimedMiss + ReleaseReach) {
        // The view the grenade left along is the one the bot keeps a moment.
        plan.pitch = turned.x;
        plan.yaw = turned.y;
        plan.releasedAt = now;
        g_throws++;
        GrenadeLog_Released(bot, plan.why, plan.kind->weaponId, plan.burst, plan.target);
    } else if (!LeadOn() || weapon->m_flStartThrow != 0.0f || plan.blockedSince == 0.0f) {
        cmd.buttons = static_cast<unsigned short>(cmd.buttons | IN_ATTACK);
    }

    return true;
}
