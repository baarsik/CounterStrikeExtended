#include "precompiled.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "bot_brain_grenades.h"
#include "bot_brain_senses.h"

namespace {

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

// Buying: once ZBot has had its time to buy, a bot with a primary weapon, or
// money enough for one later, buys its grenades in this order.
constexpr float BuyAfterSeconds = 2.0f;
constexpr int SavingAccount = 2500;
constexpr std::array<const GrenadeKind *, 4> TerroristBuys = { &Flashbang, &SmokeGrenade, &HeGrenade, &Flashbang };
constexpr std::array<const GrenadeKind *, 4> CounterTerroristBuys = { &HeGrenade, &Flashbang, &SmokeGrenade,
    &Flashbang };

struct Plan {
    const GrenadeKind *kind = nullptr;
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
    float since = 0.0f;
    bool selected = false;
    // When the bot let go of fire with the pin out, 0 before.
    float releasedAt = 0.0f;
};

struct GrenadeSlot {
    Plan plan;
    float nextPlanTime = 0.0f;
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

// Where a grenade thrown from eye with the view at pitch and yaw, by a
// thrower moving at carried, goes off; false when the throw cannot be made, flies
// into the sky or is a smoke that would not settle.
bool Burst(const GrenadeKind &kind, edict_t *thrower, const Vector &eye, const Vector &carried, float pitch, float yaw,
    Vector &burst) {
    const float lifted = pitch < 0.0f ? -ThrowLiftDegrees + pitch * (RightAngle - ThrowLiftDegrees) / RightAngle
                                      : -ThrowLiftDegrees + pitch * (RightAngle + ThrowLiftDegrees) / RightAngle;
    const float speed = std::min((RightAngle - lifted) * ThrowSpeedPerDegree, MaxThrowSpeed);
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

// The view to throw from, as the bot stands and moves now, at which miss, of
// a burst point, is least: a coarse sweep of pitches toward target, then
// nearby views. miss is negative for a burst no good at all.
template <typename Miss>
bool ChooseThrow(const GrenadeKind &kind, CCSBot *bot, const Vector &target, float reach, Miss miss, Plan &plan) {
    const Vector eye = EyeOf(bot);
    const Vector carried = bot->pev->velocity;
    const float bearing = UTIL_VecToYaw(target - eye);
    bool found = false;
    float best = 0.0f;
    float bestPitch = 0.0f;
    float bestYaw = bearing;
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
        consider(pitch, bearing);
    }

    if (!found) {
        return false;
    }

    const float coarsePitch = bestPitch;
    for (float pitch = coarsePitch - FinePitchReach; pitch <= coarsePitch + FinePitchReach; pitch += FinePitchStep) {
        consider(pitch, bearing);
    }

    const float finePitch = bestPitch;
    for (const float offset : FineYawOffsets) {
        consider(finePitch, bearing + offset);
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

// How far from the planned burst a throw from where the bot is and how it
// moves now bursts, negative for a flash in the thrower's sight.
float ReplanMiss(CCSBot *bot, const Plan &plan, const Vector &burst) {
    if (plan.kind->weaponId == WEAPON_FLASHBANG && Clear(EyeOf(bot), burst, bot->edict())) {
        return -1.0f;
    }

    return (burst - plan.burst).Length();
}

// Aims the plan's throw again from where the bot is and how it moves now, for
// a burst near the planned one, and notes when there is none.
void Reaim(CCSBot *bot, Plan &plan) {
    const auto miss = [&](const Vector &burst) {
        return ReplanMiss(bot, plan, burst);
    };

    Plan aimed = plan;
    const float now = gpGlobals->time;
    plan.aimedAt = now;
    if (!ChooseThrow(*plan.kind, bot, plan.burst, ReaimReach, miss, aimed)) {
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

void Start(GrenadeSlot &slot, const Plan &plan) {
    slot.plan = plan;
    slot.plan.since = gpGlobals->time;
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

    const auto &order = bot->m_iTeam == TERRORIST ? TerroristBuys : CounterTerroristBuys;
    for (const GrenadeKind *kind : order) {
        bot->ClientCommand(kind->buyCommand);
    }
}

// A flash that goes off where an enemy's eyes at enemyEye see it and the
// bot's do not, with no teammate near seeing it.
bool PlanFlash(CCSBot *bot, const GrenadeKind &flash, const Vector &enemyEye, Plan &plan) {
    const Vector eye = EyeOf(bot);
    const auto miss = [&](const Vector &burst) {
        if (Clear(eye, burst, bot->edict()) || !Clear(burst, enemyEye, bot->edict())
            || TeammateNear(bot, burst, FlashTeammateDistance, true)) {
            return -1.0f;
        }

        return (burst - enemyEye).Length();
    };

    return ChooseThrow(flash, bot, enemyEye, FlashReach, miss, plan);
}

// An explosive that goes off at target, away from the bot and its teammates.
bool PlanExplosive(CCSBot *bot, const GrenadeKind &explosive, const Vector &target, Plan &plan) {
    const Vector eye = EyeOf(bot);
    const auto miss = [&](const Vector &burst) {
        if ((burst - eye).Length() < NearestThrow || TeammateNear(bot, burst, ExplosiveTeammateDistance, false)) {
            return -1.0f;
        }

        return (burst - target).Length();
    };

    return ChooseThrow(explosive, bot, target, ExplosiveReach, miss, plan);
}

// An enemy that took cover gets an explosive if it is weak or the bot has no
// flash, else a flash that goes off around its corner, for the bot to
// follow up.
bool PlanForHiddenEnemy(CCSBot *bot, GrenadeSlot &slot) {
    CBasePlayer *enemy = bot->GetEnemy();
    const float since = bot->GetTimeSinceLastSawEnemy();
    if (enemy == nullptr || !enemy->IsAlive() || since < HiddenSeconds || since > RememberSeconds) {
        return false;
    }

    const Vector eye = EyeOf(bot);
    const Vector target = bot->GetLastKnownEnemyPosition();
    const float distance = (target - eye).Length();
    const int team = TeamIndex(bot);
    if (distance < NearestThrow || distance > FarthestThrow || bot->IsVisible(&target)
        || RecentlyNear(g_targets[team], target, SharedTargetSeconds, SharedTargetDistance)) {
        return false;
    }

    const GrenadeKind *explosive = Carried(bot, HeGrenade);
    const GrenadeKind *flash = Carried(bot, Flashbang);
    Plan plan;
    if (flash != nullptr && (explosive == nullptr || enemy->pev->health > WeakEnemyHealth)
        && PlanFlash(bot, *flash, target + Vector(0.0f, 0.0f, StandingEyeHeight), plan)) {
        Start(slot, plan);
        Remember(g_targets[team], target);
        return true;
    }

    if (explosive != nullptr && PlanExplosive(bot, *explosive, target, plan)) {
        Start(slot, plan);
        Remember(g_targets[team], target);
        return true;
    }

    return false;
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
bool PlanEntry(CCSBot *bot, GrenadeSlot &slot, const bb_world *world) {
    // First sightings per minute where the bot stands: players began to
    // hold such grenades where the median was 1.4.
    constexpr float EntryRate = 1.0f;
    // The least share of the first sightings from here a place must hold.
    constexpr float EntryShare = 0.25f;
    constexpr float EntryQuietSeconds = 5.0f;
    // A team throws ahead at a place once in this long.
    constexpr float EntrySharedSeconds = 15.0f;
    const float roundStart = CSGameRules()->m_fRoundStartTime;
    if (world == nullptr || slot.entryRound == roundStart || bot->GetTimeSinceLastSawEnemy() < EntryQuietSeconds) {
        return false;
    }

    const GrenadeKind *flash = Carried(bot, Flashbang);
    const GrenadeKind *explosive = Carried(bot, HeGrenade);
    const int brainTeam = bot->m_iTeam == TERRORIST ? BB_TEAM_TERRORIST : BB_TEAM_CT;
    const bb_vec3 origin = { bot->pev->origin.x, bot->pev->origin.y, bot->pev->origin.z };
    if ((flash == nullptr && explosive == nullptr) || bb_world_threat_rate(world, brainTeam, origin) < EntryRate) {
        return false;
    }

    const Vector eye = EyeOf(bot);
    const int team = TeamIndex(bot);
    for (int place = 0; place < BB_THREAT_PLACES; place++) {
        bb_vec3 point {};
        float share = 0.0f;
        if (bb_world_threat_place(world, brainTeam, origin, place, &point, &share) == 0 || share < EntryShare) {
            continue;
        }

        const Vector heads(point.x, point.y, point.z);
        const float distance = (heads - eye).Length();
        if (distance < NearestThrow || distance > FarthestThrow
            || RecentlyNear(g_targets[team], heads, EntrySharedSeconds, SharedTargetDistance)) {
            continue;
        }

        // Where enemies show up over a whole round, none may be yet. The bot
        // asks again, so it may still throw there later in the round.
        if (bb_world_enemy_can_reach(world, brainTeam, point, gpGlobals->time - roundStart) == 0) {
            continue;
        }

        Plan plan;
        const Vector body = heads - Vector(0.0f, 0.0f, StandingEyeHeight);
        if ((flash != nullptr && PlanFlash(bot, *flash, heads, plan))
            || (explosive != nullptr && PlanExplosive(bot, *explosive, body, plan))) {
            Start(slot, plan);
            Remember(g_targets[team], heads);
            slot.entryRound = roundStart;
            return true;
        }
    }

    return false;
}

bool PlanSmoke(CCSBot *bot, GrenadeSlot &slot, const bb_world *world) {
    const GrenadeKind *smoke = Carried(bot, SmokeGrenade);
    if (smoke == nullptr || world == nullptr) {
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
        return false;
    }

    const Vector eye = EyeOf(bot);
    const int team = TeamIndex(bot);
    for (int place = 0; place < BB_THREAT_PLACES; place++) {
        bb_vec3 point {};
        float share = 0.0f;
        if (bb_world_threat_place(world, brainTeam, origin, place, &point, &share) == 0 || share < SmokeShare) {
            continue;
        }

        const Vector heads(point.x, point.y, point.z);
        const float distance = (heads - eye).Length();
        if (distance < NearestSmoke || distance > FarthestSmoke || !Clear(eye, heads, bot->edict())
            || RecentlyNear(g_smokes[team], heads, SmokeLastsSeconds, SmokeCoverDistance)) {
            continue;
        }

        TraceResult trace;
        UTIL_TraceLine(heads, heads - Vector(0.0f, 0.0f, FloorProbe), ignore_monsters, bot->edict(), &trace);
        const Vector floor = trace.vecEndPos;
        const auto miss = [&](const Vector &burst) {
            return (burst - floor).Length();
        };

        Plan plan;
        if (ChooseThrow(*smoke, bot, floor, SmokeReach, miss, plan)) {
            Start(slot, plan);
            Remember(g_smokes[team], heads);
            return true;
        }
    }

    return false;
}

// Whether the bot has the grenade of plan in hand with its pin out, or coming
// out: letting go of fire throws it.
bool PinPulled(const CCSBot *bot, const Plan &plan) {
    const CBasePlayerWeapon *weapon = static_cast<CBasePlayerWeapon *>(bot->m_pActiveItem);
    return weapon != nullptr && weapon->m_iId == plan.kind->weaponId && weapon->m_flStartThrow != 0.0f;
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
    const bool blocked = plan.blockedSince != 0.0f && now - plan.blockedSince >= BlockedSeconds;
    if (now - plan.since > PlanSeconds || blocked || bot->IsEnemyVisible() || bot->IsEscapingFromBomb()
        || (climbs && !PinPulled(bot, plan))) {
        plan = Plan();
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

int BotBrainGrenades_TakeThrows() {
    const int throws = g_throws;
    g_throws = 0;
    return throws;
}

void BotBrainGrenades_Reset() {
    g_throws = 0;
    g_grenadeSlots.fill(GrenadeSlot());
    for (auto &team : g_smokes) {
        team.fill(Recent());
    }

    for (auto &team : g_targets) {
        team.fill(Recent());
    }
}

void BotBrainGrenades_Update(CCSBot *bot, const bb_world *world, bool climbs) {
    const int index = bot->entindex();
    if (index <= 0 || index >= static_cast<int>(g_grenadeSlots.size())) {
        return;
    }

    GrenadeSlot &slot = g_grenadeSlots[index];
    BuyGrenades(bot, slot);
    if (CSGameRules()->IsFreezePeriod()) {
        slot.plan = Plan();
        return;
    }

    if (slot.plan.kind != nullptr) {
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
    if (climbs || now < slot.nextPlanTime || bot->IsThrowingGrenade() || bot->IsEnemyVisible() || bot->IsDefusingBomb()
        || bot->IsEscapingFromBomb() || bot->IsCarryingBomb() || BotBrainSenses_Blind(bot)) {
        return;
    }

    slot.nextPlanTime = now + PlanIntervalSeconds;
    if (!PlanForHiddenEnemy(bot, slot) && !PlanSmoke(bot, slot, world)) {
        PlanEntry(bot, slot, world);
    }
}

bool BotBrainGrenades_Throwing(CCSBot *bot) {
    const int index = bot->entindex();
    return index > 0 && index < static_cast<int>(g_grenadeSlots.size())
        && g_grenadeSlots[index].plan.kind != nullptr;
}

bool BotBrainGrenades_Command(CCSBot *bot, const Vector &view, float seconds, bool climbs, usercmd_t &cmd) {
    if (!BotBrainGrenades_Throwing(bot)) {
        return false;
    }

    Plan &plan = g_grenadeSlots[bot->entindex()].plan;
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
    if (pinOut && now - plan.aimedAt >= ReaimSeconds) {
        Reaim(bot, plan);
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
    const float miss = lands ? ReplanMiss(bot, plan, burst) : -1.0f;
    if (miss >= 0.0f && miss <= plan.aimedMiss + ReleaseReach) {
        // The view the grenade left along is the one the bot keeps a moment.
        plan.pitch = turned.x;
        plan.yaw = turned.y;
        plan.releasedAt = now;
        g_throws++;
    } else {
        cmd.buttons = static_cast<unsigned short>(cmd.buttons | IN_ATTACK);
    }

    return true;
}
