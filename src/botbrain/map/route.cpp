#include "map/route.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace cse::botbrain {

namespace {

// A route is replanned when its goal moves this far, when the bot strays
// this far from it or falls this far below it, and every few seconds, so it
// stays the quickest way from where the bot is. Without a way, planning is
// tried again after a pause.
constexpr float GoalMoveDistance = 64.0f;
constexpr float StrayDistance = 96.0f;
constexpr float FallDistance = 72.0f;
constexpr float ReplanSeconds = 3.0f;
constexpr float RetrySeconds = 1.0f;
// A walking point is reached this near it.
constexpr float ArriveDistance = 24.0f;
constexpr float ArriveHeight = 48.0f;
// So is one before a corner that is still in the way, or the bot's line, off which a
// wall keeps it from its next point.
constexpr float CornerReached = 4.0f;
// How far ahead a bot on foot looks for a wall in its way: as far as it runs in a quarter
// of a second, at the default speed.
constexpr float WallLookahead = 64.0f;
// Where a wall is in the way to every place of its line, a new way leads the bot out, at
// most so often.
constexpr float WallSeconds = 0.5f;
// A move that lands this often, each time so soon after the one before, leads to where the bot
// falls off again: up a ledge, off it and back takes 2 to 10 s. The next time it may take the
// same ledge some way aside. The last so many are remembered.
constexpr int VainLandings = 2;
constexpr float LandingAgainSeconds = 15.0f;
constexpr float TwinDistance = 48.0f;
constexpr std::size_t MaxLandings = 4;
// A bot that walks, no slower than this, and does not come so much nearer to its goal for so
// long runs to and fro between two ways round a corner, each of which looks better from the
// other's side. It is led straight from point to point then for a while, as walls lead it on too.
constexpr float VainSpeed = 60.0f;
constexpr float HeadwayDistance = 32.0f;
constexpr float VainSeconds = 1.25f;
constexpr float PlainSeconds = 2.0f;
// A way this much longer than the one before is another one.
constexpr float OtherWayDistance = 256.0f;
// Along a wall to an opening in it, or to its end, a bot this near presses into the wall too,
// that many times as much as along it: so it slides in, where one that turned only once it is
// there would run past a doorway by all it runs until it reacts, turn back and run past again.
constexpr float LeanDistance = 40.0f;
constexpr float LeanShare = 1.0f;
// But not where that takes it back: of what it presses at least so much goes toward the opening.
constexpr float LeastLeanGain = 0.35f;
// A special move starts this near its takeoff.
constexpr float TakeoffDistance = 48.0f;
constexpr float TakeoffHeight = 40.0f;
// A gap jump is taken once the bot is at its takeoff.
constexpr float GapLead = 2.0f;
// A jump onto something higher that nobody led for this long begins anew.
constexpr float HopGapSeconds = 0.25f;
// A bot that has been under a takeoff this long, too low for the jump, was not on
// steps up to it.
constexpr float UnderSeconds = 0.5f;
// Before a gap's takeoff the bot heads for the line through it this far
// ahead of itself.
constexpr float GapLineLead = 32.0f;
// A special move ends on the ground this near its landing, or fails after
// some seconds.
constexpr float LandingDistance = 48.0f;
constexpr float LandingHeight = 20.0f;
constexpr float MoveSeconds = 2.5f;
constexpr float LadderSeconds = 8.0f;
// A drop the bot stays ducked in takes longer: near a ledge friction all but
// stops a ducked player, until it hops off or, where a hop would make the landing hurt,
// has crept over the edge.
// This long at the default speed, in proportion longer for slower players,
// up to a bound.
constexpr float DuckedDropSeconds = 7.0f;
constexpr float MaxDuckedDropSeconds = 12.0f;
// A failed move is planned around this long: planned again at once, a bot
// that could not make a jump tried the same one for good.
constexpr float FailureSeconds = 20.0f;
// One that rests before a gap brakes with this speed while it is faster than that.
constexpr float RestBrakeAbove = 60.0f;
constexpr float RestBrakeSpeed = 100.0f;
constexpr float MillisecondsPerSecond = 1000.0f;
// A bot on a learned way that moved less than this in this time is held up, for
// the most part by others that want to begin where it does.
constexpr float WayHeldDistance = 8.0f;
constexpr float WayHeldSeconds = 0.4f;
// It asks for its turn on the run-up from this far on, and one that comes in
// another's turn counts on it for this long.
constexpr float WayTurnDistance = 96.0f;
constexpr float WayTurnSeconds = 2.0f;
// The special links of one area whose ends are this near each other are the
// same move to a bot, and are closed together.
constexpr float SameMoveDistance = 8.0f;
// No closure lasts longer: one that ends later is from before the clock
// went back.
constexpr float MaxClosureSeconds = 60.0f;
// Closures a route keeps; the one that ends first makes room.
constexpr std::size_t MaxClosures = 16;
// A route not updated this long lost its bot: hosts update it at every
// command of a living one.
constexpr float LostSeconds = 1.0f;
// Feet that moved faster than this, beyond a margin, were put there.
constexpr float MaxTravelSpeed = 2000.0f;
constexpr float TeleportMargin = 64.0f;
// The forward key alone climbs a ladder for who looks this far up at it, and down
// it for who looks this far down away from it: what it pushes into the ladder's
// face becomes speed up, what it pushes away from it speed down. The route wants
// to move as that would.
constexpr float LadderPitch = 60.0f;
// The view on a ladder is not what steers: bots look up at it or down away from it,
// level out where they get off, and press the keys that take them their way from
// there. The median pitch of people, over the rows of 150 recordings a map in which
// they are on a ladder, is -38 on de_nuke, -8 on de_train and -11 on de_inferno going
// up, and 62, 55 and 43 going down.
constexpr float LookUpPitch = -45.0f;
constexpr float LookDownPitch = 60.0f;
// From this far below or above the landing on the view levels out. People begin
// 0.2 s before they get off; as early, the climb through de_nuke's hatch took a
// bot 0.15 s longer.
constexpr float LookOffHeight = 30.0f;
// How fast it turns, in degrees a second for each degree still to go, and the
// slowest and fastest turns, as the host turns bots elsewhere. In nine of ten
// climbs people never turned up or down faster than 354 degrees a second, and to
// the sides no faster than 731.
constexpr float LookGain = 8.0f;
constexpr float LeastLookRate = 20.0f;
constexpr float MostPitchRate = 350.0f;
constexpr float MostYawRate = 540.0f;
// The game climbs at this speed for each key (MAX_CLIMB_SPEED). Looking LadderPitch
// up or down adds this share to it.
constexpr float LadderKeySpeed = 200.0f;
constexpr float LadderShare = 0.37f;
// A key to the side is pressed for the climb's line when that is further off than
// half of this many commands take the bot, so that it does not go to and fro.
constexpr float StepsToLine = 3.0f;
constexpr float LeastLineSeconds = 0.01f;
// The longest time between two updates that the view turns for.
constexpr float MostLookSeconds = 0.1f;
// A climber gets off at least this far above its landing going up, so that the
// floor's edge does not stop it, as nobody steps up from a ladder; going down
// between that floor and this far above it, which is more than it climbs between
// two commands of a slow server.
constexpr float LevelUp = 1.0f;
constexpr float LevelDown = 12.0f;
// A jump throws a climber away from the face this fast. A flight longer than this
// is not reckoned with: it would begin far above the landing.
constexpr float LadderJumpSpeed = 270.0f;
constexpr float MostFlightSeconds = 0.2f;
// It jumps to landings more than 30 degrees out of the plane of the ladder's
// face; to others it leaves the ladder by its side. This is the tangent.
constexpr float JumpSlope = 0.577f;
// A landing this far behind the ladder's face is reached over the top.
constexpr float BehindDistance = 8.0f;
// To get onto a ladder a player walks to this far before its box: its hull, 16
// to each side, then overlaps the box by 4.
constexpr float MountInset = 12.0f;
// To climb down a player walks over the edge to where its hull clears that,
// this far before the box: half its width and a little. Hatches are narrow.
constexpr float OverEdge = 20.0f;
// It gets there no faster than this many units a second for each unit still to
// go: at a run it would fly past the ladder. Nor slower than the least.
constexpr float EdgeSlowdown = 6.0f;
constexpr float LeastEdgeSpeed = 100.0f;
// The friction near a ledge holds a player that stands there and wants to go at
// 120 or less, so one slower than this runs until it moves.
constexpr float HeldSpeed = 50.0f;
// In the air a player that presses back stops after about this share of a
// second at its speed: it loses 10 times its top speed of 250 a second.
constexpr float AirBrakeSeconds = 0.055f;
// A climb begins at its takeoff, unless the way to the ladder is free from where
// the bot is. The bot goes there no faster than this many units a second for each
// unit still to go, and for at most this long.
constexpr float TakeoffSlowdown = 8.0f;
constexpr float LeastTakeoffSpeed = 40.0f;
constexpr float TakeoffSeconds = 1.0f;
// A player this far below a ladder's top stands on another floor beside it, not
// at its top.
constexpr float LadderFloorGap = 36.0f;
// A bot that hangs on a ladder this long with no climb under way climbs to the
// ladder's nearest end: it slipped onto it or fell there, and only goes on from
// the ground. Moving more than this up or down it is under way by itself.
constexpr float HangSeconds = 0.5f;
constexpr float HangHeight = 10.0f;
// One that goes up and down without getting off is helped after this long, which
// is enough for the highest ladders.
constexpr float WanderSeconds = 3.0f;
// After a climb the bot goes on along its way until it is this far from where it
// got off, a player's width and a half, and looks up or down no more than this,
// for at most some time: one that stayed there was in the way of the next.
constexpr float LeaveDistance = 48.0f;
constexpr float LevelPitch = 10.0f;
constexpr float LeaveSeconds = 1.0f;
// It steps off the ladder's face where there is ground this far from it.
constexpr float OffFaceDistance = 16.0f;
// The climb's line is not known yet.
constexpr float NoClimbLine = std::numeric_limits<float>::infinity();
constexpr float StandingHalfHeight = 36.0f;
// A player this near the climb's line is on it.
constexpr float LineReached = 1.0f;
// Lines along a ladder are looked at from this far above where the climber
// stands, so that the ground there does not count.
constexpr float LineLift = 2.0f;
// A climber ducks this near below what it would hit its head on: more than it
// climbs between two commands.
constexpr float HeadRoom = 16.0f;
// Ducked ground ahead this far on the route is ducked for already.
constexpr float CrouchLookahead = 32.0f;
// With a gun a breakable is shot from this near the takeoff before it: half of
// the players who shot vent grates open did so within 104 units. With a knife
// there is nothing to do before the takeoff.
constexpr float ShootDistance = 128.0f;
// The bot aims this far inside a breakable's sides.
constexpr float AimInset = 4.0f;
// A breakable that does not fill its box is looked for at points around the way
// through it, first at one, last at this many along each side of the space the
// player's hull needs. On the maps at hand that finds every one of them. A
// search that found nothing is made again this much later.
constexpr int AimPointsPerSide = 4;
constexpr float SearchSeconds = 0.1f;
// How long a bot that has come to a breakable may be without a view of it.
constexpr float HiddenSeconds = 3.0f;
// Nearer the takeoff than this the bot goes on toward the breakable, which
// stops it; with a gun it stands once its eye is this near what it aims at.
constexpr float PassTakeoffDistance = 16.0f;
constexpr float BreakStandOff = 40.0f;
// A slash reaches 48 units from the eye; the margin is for a brush's edge.
constexpr float KnifeReach = 40.0f;
// The attack button goes down and up this long each: held, a pistol fires once.
constexpr float AttackSeconds = 0.1f;
// A breakable is given up after twice the slowest way to break it, and this
// long for turning to it and drawing a weapon.
constexpr float BreakPatience = 3.0f;
constexpr float BreakSlowness = 2.0f;
// How long the bot waits for a teammate to leave its line of fire: a little
// more than 19 in 20 players waited for one on a ladder. The breakable then
// counts as opening this much later.
constexpr float CrowdSeconds = 5.0f;
constexpr float CrowdDelaySeconds = 10.0f;
// The time spent on a breakable counts until it was left alone this long.
constexpr float BreakMemorySeconds = 20.0f;
// Keys this near the way's direction push the bot along it.
constexpr float OnWayDegrees = 45.0f;
// A bot this near the border of an area, half a cell of the graph, is at it.
constexpr float BorderDistance = 8.0f;
// Of the time between two pushes no more than this counts, so a hitch of the
// server is no standing.
constexpr float MaxPushSeconds = 0.1f;
// A bot that pushed against the map this long is stuck: three times as long as
// the host waits before it helps a blocked bot along.
constexpr float StuckSeconds = 1.0f;
// People and moving brushes go away: they have longer, and the route then
// plans around them only for as long as a bot waits for its team.
constexpr float PersonSeconds = 3.0f;
constexpr float PersonDelaySeconds = 10.0f;
// Links whose time a route keeps, and how long after the last push in vain: a
// host that helps a bot every 0.3 s for a second lets it push for StuckSeconds
// in about 5 s.
constexpr std::size_t MaxStuckClocks = 4;
constexpr float ForgetSeconds = 10.0f;
// How far from a ladder's takeoff a bot asks for its turn: from the last waiting
// place and a quarter second of running before that.
constexpr float AskDistance = 240.0f;
// It waits this far from the takeoff, where one that gets off no longer moves,
// and a player's width: people that wait for a teammate stand at 87 to 98. The
// next in line stand a player and a half further back each, up to a number. Those
// behind them share the last place: they stand once they are that near it.
constexpr float LadderStandOff = 80.0f;
constexpr float LineSpacing = 48.0f;
constexpr int MostInLine = 2;
// It comes to its place no faster than this many units a second for each unit
// still to go, the share of its speed that friction takes in a second.
constexpr float PlaceSlowdown = 4.0f;
// Places to wait beside the way are looked for in this many directions from the
// takeoff, over ground without steps higher than a player walks.
constexpr int WaitDirections = 8;
constexpr float WalkProbe = 16.0f;
constexpr float StepHeight = 18.0f;
// The longest a bot waits for a ladder: as long as one waits for its team, and
// longer than any person was seen to. Then it plans without the ladder for
// FailureSeconds.
constexpr float MaxWaitSeconds = 10.0f;
// The time it waited counts until it has not waited for this long, and it still
// waits when its goal was gone for less than this.
constexpr float WaitMemorySeconds = 20.0f;
constexpr float WaitGapSeconds = 0.5f;
// A climber keeps this far behind a teammate: a body, and what it climbs between
// two commands of a slow server.
constexpr float HoldGap = 84.0f;
constexpr float BodyHeight = 72.0f;
// One that stands on the ladder is waited for this long: nine in ten pauses of
// people are shorter.
constexpr float HoldSeconds = 2.0f;
// Gone for less than this, it was not gone.
constexpr float HoldGapSeconds = 0.5f;
// Half a player's width. All of it is over a lift this far from the sides of its
// box.
constexpr float HullHalfWidth = 16.0f;
constexpr float RideMargin = 17.0f;
// A bot walks onto a lift only if it gets there at this speed before that leaves:
// a run of 250 less a fifth for turning and getting going.
constexpr float BoardSpeed = 200.0f;
// It goes on to the next place of its way onto or off a lift this near the last.
constexpr float GateDistance = SideRoom;
// Places to get on and off this near each other are one: who gets off at one has
// come to the other.
constexpr float GateSpread = 40.0f;
// It walks to a place at so many times what is left a second, less than its speed
// near that, and stands this near it, nearer on a lift to leave room for the next;
// or where it has been slower than this for that
// long: somebody else is there, and pushing would only look odd. Pushed this far
// from there it goes back.
constexpr float StandSlowdown = 10.0f;
constexpr float StandDistance = 16.0f;
constexpr float RideDistance = 4.0f;
constexpr float StandSpeed = 20.0f;
constexpr float StandSeconds = 0.3f;
constexpr float StandStray = 32.0f;
// A runner that turns its keys against its movement stops in about this share of
// a second at its speed.
constexpr float BrakeSeconds = 0.25f;
// Without all of itself on a lift after this long it finds no room there.
constexpr float BoardSeconds = 1.0f;
// It watches the lift this long when it has come to wait and before that comes.
constexpr float WatchSeconds = 1.0f;
// The use key works what is this near the player's middle and within 45 degrees of
// the view; less leaves room for a slow server. A press has failed when nothing
// moved this much after the button's delay, and a bot presses no faster than this.
constexpr float UseDistance = 64.0f;
constexpr float UseDegrees = 20.0f;
constexpr float PressSlack = 0.5f;
constexpr float LeastPressSeconds = 1.0f;
constexpr int MaxFailedPresses = 3;
// A bot that does not get to the button in this long leaves it to a teammate.
constexpr float CallSeconds = 2.0f;
// Before it sends the lift off it lets teammates get on for this long.
constexpr float HoldLiftSeconds = 3.0f;
constexpr float GetOffSeconds = 3.0f;
// So long a lift is left to teammates where it is.
constexpr float YieldSeconds = 6.0f;
// Who did not press gets onto a lift only with this much time to spare: another may
// hold it up.
constexpr float BoardSpareSeconds = 0.3f;
// So long before it starts it counts how fast the bot is, and not how fast it can be.
constexpr float LastSeconds = 0.7f;
// A ride may take one trip of the lift missed and one made, with this much for
// the rest. Then its lift is closed for longer than any walk around one takes.
constexpr float RidePatience = 5.0f;
constexpr float RideFailureSeconds = 60.0f;
// A lift that stands between its stops this long is stuck.
constexpr float StrandedSeconds = 0.5f;
// What the bot knows of a lift counts until it has not been by it for this long.
constexpr float RideMemorySeconds = 20.0f;
constexpr float DegreesPerRadian = 57.2957795f;

float YawTo(const Vec3 &from, const Vec3 &to) {
    return std::atan2(to.y - from.y, to.x - from.x) * DegreesPerRadian;
}

// The fraction along the segment from a to b of the point nearest p, on the
// ground plane.
float Along(const Vec3 &a, const Vec3 &b, const Vec3 &p) {
    const Vec3 segment(b.x - a.x, b.y - a.y, 0.0f);
    const float lengthSquared = Dot(segment, segment);
    return lengthSquared > 0.0f ? Dot(Vec3(p.x - a.x, p.y - a.y, 0.0f), segment) / lengthSquared : 1.0f;
}

bool Special(NavMove move) {
    return move != NavMove::Walk && move != NavMove::Crouch;
}

// Whether a move is a jump the route steers from its run-up on.
bool Leaps(NavMove move) {
    return IsHop(move) || move == NavMove::Gap;
}

constexpr float Never = std::numeric_limits<float>::infinity();

// Where the ray from start along the unit vector direction enters a box, in
// units from start: 0 from inside it, infinite when it does not or is not
// finite.
float EntersBox(const Vec3 &start, const Vec3 &direction, const Vec3 &mins, const Vec3 &maxs) {
    float enters = 0.0f;
    float leaves = Never;
    for (int axis = 0; axis < 3; axis++) {
        if (!std::isfinite(start[axis]) || !std::isfinite(direction[axis])) {
            return Never;
        }

        if (direction[axis] == 0.0f) {
            if (!(start[axis] >= mins[axis] && start[axis] <= maxs[axis])) {
                return Never;
            }

            continue;
        }

        const float low = (mins[axis] - start[axis]) / direction[axis];
        const float high = (maxs[axis] - start[axis]) / direction[axis];
        enters = std::max(enters, std::min(low, high));
        leaves = std::min(leaves, std::max(low, high));
    }

    return enters <= leaves ? enters : Never;
}

// The point of a breakable to look at from an eye at this height on the way
// from one point to another.
Vec3 AimPoint(const Breakable &breakable, const Vec3 &from, const Vec3 &to, float eyeZ) {
    const auto within = [](float value, float low, float high) {
        const float inset = std::min(AimInset, (high - low) * 0.5f);
        return std::max(low + inset, std::min(value, high - inset));
    };
    const Vec3 middle = (from + to) * 0.5f;
    return Vec3(within(middle.x, breakable.mins.x, breakable.maxs.x),
        within(middle.y, breakable.mins.y, breakable.maxs.y), within(eyeZ, breakable.mins.z, breakable.maxs.z));
}

Vec3 Direction(const Vec3 &from, const Vec3 &to) {
    const float length = Length(to - from);
    return length > 0.0f ? (to - from) * (1.0f / length) : Vec3(1.0f, 0.0f, 0.0f);
}

// How far from start the ray along the unit vector direction meets a breakable,
// infinite when it misses it or something else stops it before. Other
// breakables do not count: they break first.
float Meets(const Bsp &map, const Breakable &breakable, const Vec3 &start, const Vec3 &direction) {
    // The trace ends short of what it hits.
    constexpr float TraceSlack = 1.0f;
    const float enters = EntersBox(start, direction, breakable.mins, breakable.maxs);
    if (enters == Never) {
        return Never;
    }

    // To beyond the box: the brush may fill only a part of it.
    const float length = enters + Length(breakable.maxs - breakable.mins) + TraceSlack;
    const Vec3 end = start + direction * length;
    const ExtraBrush whole { breakable.model, Vec3() };
    const TraceResult hit = map.Trace(start, end, Hull::Point, TraceMask::Broken, &whole);
    if (hit.startSolid || hit.fraction >= 1.0f || hit.fraction * length < enters - TraceSlack) {
        return Never;
    }

    const TraceResult open = map.Trace(start, end, Hull::Point, TraceMask::Broken);
    return hit.fraction < open.fraction ? hit.fraction * length : Never;
}

// Looks for a breakable from eye where it stands in the way of a player's hull
// from one point to another. Returns how far off it is with a point on it,
// infinite when none of the points tried shows it.
float SearchAim(const Bsp &map, const Breakable &breakable, const Vec3 &from, const Vec3 &to, const Vec3 &eye,
    Vec3 &aim) {
    constexpr float HullHeight = 72.0f;
    // Not std::clamp: a map may have the sides of a model the wrong way round.
    const auto within = [&breakable](float x, float y, float z) {
        return Vec3(std::max(breakable.mins.x, std::min(x, breakable.maxs.x)),
            std::max(breakable.mins.y, std::min(y, breakable.maxs.y)),
            std::max(breakable.mins.z, std::min(z, breakable.maxs.z)));
    };
    const Vec3 low = within(std::min(from.x, to.x) - HullHalfWidth, std::min(from.y, to.y) - HullHalfWidth,
        std::min(from.z, to.z));
    const Vec3 high = within(std::max(from.x, to.x) + HullHalfWidth, std::max(from.y, to.y) + HullHalfWidth,
        std::max(from.z, to.z) + HullHeight);
    for (int side = 1; side <= AimPointsPerSide; side++) {
        const Vec3 cell = (high - low) * (1.0f / static_cast<float>(side));
        for (int index = 0; index < side * side * side; index++) {
            constexpr float Middle = 0.5f;
            const Vec3 point = low
                + Vec3(cell.x * (static_cast<float>(index % side) + Middle),
                    cell.y * (static_cast<float>(index / side % side) + Middle),
                    cell.z * (static_cast<float>(index / (side * side)) + Middle));
            const Vec3 direction = Direction(eye, point);
            const float distance = Meets(map, breakable, eye, direction);
            if (distance != Never) {
                // On its face, so that it is there from other places too.
                aim = eye + direction * distance;
                return distance;
            }
        }
    }

    return Never;
}

// A ladder on the ground plane, as a player on one of its links meets it.
struct Climb {
    // Of the ladder's box, at height zero.
    Vec3 middle;
    // Unit vectors: from the box to the side a climber hangs on, and along the
    // ladder's face.
    Vec3 out;
    Vec3 across;
    // Half the box's depth and width.
    float halfDepth = 0.0f;
    float halfWidth = 0.0f;
    float top = 0.0f;
    bool up = false;
};

Climb FaceLadder(const LadderShape &ladder, const Vec3 &takeoff, const Vec3 &landing) {
    Climb climb;
    climb.middle = Vec3((ladder.mins.x + ladder.maxs.x) * 0.5f, (ladder.mins.y + ladder.maxs.y) * 0.5f, 0.0f);
    climb.top = ladder.maxs.z;
    climb.up = landing.z > takeoff.z;
    const bool facesX = ladder.FacesX();
    const float sizeX = ladder.maxs.x - ladder.mins.x;
    const float sizeY = ladder.maxs.y - ladder.mins.y;
    climb.halfDepth = (facesX ? sizeX : sizeY) * 0.5f;
    climb.halfWidth = (facesX ? sizeY : sizeX) * 0.5f;
    const Vec3 axis = facesX ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f);
    // A ladder with as much room on both sides is climbed on that of its lower
    // end.
    const Vec3 &low = climb.up ? takeoff : landing;
    const bool lowInFront = Dot(low - climb.middle, axis) >= 0.0f;
    climb.out = axis * (ladder.front != 0 ? static_cast<float>(ladder.front) : (lowInFront ? 1.0f : -1.0f));
    climb.across = Vec3(axis.y, axis.x, 0.0f);
    return climb;
}

// Whether place, a player's middle, is before the face of a ladder that leans away from its
// climbers. Higher up they are inside its box, and at its top above that, but not on it.
bool IsBeforeLean(const LadderShape &ladder, const Climb &climb, const Vec3 &place) {
    if (ladder.lean <= 0.0f) {
        return false;
    }

    const float share = std::clamp((place.z - ladder.mins.z) / (ladder.maxs.z - ladder.mins.z), 0.0f, 1.0f);
    return Dot(place - climb.middle, climb.out) > climb.halfDepth - ladder.lean * share;
}

// Whether a player at feet touches a ladder's box, standing or ducked, or is no
// more than slack from it.
constexpr float TouchSlack = 1.0f;
bool Touches(const LadderShape &ladder, const Vec3 &feet, float slack = TouchSlack) {
    const float side = HullHalfWidth + slack;
    return feet.x >= ladder.mins.x - side && feet.x <= ladder.maxs.x + side && feet.y >= ladder.mins.y - side
        && feet.y <= ladder.maxs.y + side && feet.z >= ladder.mins.z - 2.0f * StandingHalfHeight - slack
        && feet.z <= ladder.maxs.z + slack;
}

// The side of a ladder's box that a player at feet is on, as the engine sees it:
// that through which a line from the player to the box's middle goes in.
Vec3 SideOf(const LadderShape &ladder, const Vec3 &feet) {
    const float x = feet.x - (ladder.mins.x + ladder.maxs.x) * 0.5f;
    const float y = feet.y - (ladder.mins.y + ladder.maxs.y) * 0.5f;
    const float shareX = std::fabs(x) * (ladder.maxs.y - ladder.mins.y);
    const float shareY = std::fabs(y) * (ladder.maxs.x - ladder.mins.x);
    return shareX >= shareY ? Vec3(x < 0.0f ? -1.0f : 1.0f, 0.0f, 0.0f) : Vec3(0.0f, y < 0.0f ? -1.0f : 1.0f, 0.0f);
}

// The face of the ladder's box that the game has a player with its middle at
// place climb: SideOf, or the top or bottom when the line goes in there. Zero
// from inside the box.
Vec3 FaceOf(const LadderShape &ladder, const Vec3 &place) {
    const Vec3 middle = (ladder.mins + ladder.maxs) * 0.5f;
    Vec3 face;
    float enters = 0.0f;
    for (int axis = 0; axis < 3; axis++) {
        const float half = (ladder.maxs[axis] - ladder.mins[axis]) * 0.5f;
        const float offset = place[axis] - middle[axis];
        const float fraction = std::fabs(offset) > half ? 1.0f - half / std::fabs(offset) : 0.0f;
        if (fraction > enters) {
            enters = fraction;
            const float side = offset < 0.0f ? -1.0f : 1.0f;
            face = Vec3(axis == 0 ? side : 0.0f, axis == 1 ? side : 0.0f, axis == 2 ? side : 0.0f);
        }
    }

    return face;
}

// How a push on a ladder moves a player, by the game's PM_LadderMove, both as
// shares of the climbing speed: what goes into the face becomes speed up, what
// goes away from it speed down, and with ground below it also takes the player off.
Vec3 LadderVelocity(const Vec3 &push, const Vec3 &face, bool onGround) {
    const float away = Dot(push, face);
    Vec3 velocity = push - face * away;
    velocity.z -= face.z == 0.0f ? away : 0.0f;
    return onGround && away > 0.0f ? velocity + face : velocity;
}

// The unit vector a view of these angles (degrees) looks along.
Vec3 ViewAlong(float pitch, float yaw) {
    const float tilt = pitch / DegreesPerRadian;
    const float turn = yaw / DegreesPerRadian;
    return Vec3(std::cos(tilt) * std::cos(turn), std::cos(tilt) * std::sin(turn), -std::sin(tilt));
}

float WrapDegrees(float degrees) {
    constexpr float FullTurn = 360.0f;
    return std::remainder(degrees, FullTurn);
}

// Which way (degrees) a player that looks pitch and yaw has to press its movement
// keys on a ladder to go most nearly as wanted. They are bits there, so there are
// eight ways. held is the way pressed last, of these, or less than 0: nobody
// changes keys for hardly anything.
float KeysAlong(const Vec3 &wanted, float pitch, float yaw, const Vec3 &face, bool onGround, int &held) {
    constexpr int Ways = 8;
    constexpr float WayDegrees = 45.0f;
    constexpr float HeldBonus = 0.2f;
    // What is a pressed key of a way: more than nothing.
    static constexpr float Held = 0.1f;
    // Two keys at once climb at up to twice the climbing speed: too fast to get off
    // where it has to. The forward key alone reaches 1.41 of it.
    constexpr float MostClimbShare = 1.45f;
    constexpr float HurryCost = 100.0f;
    const Vec3 ahead = ViewAlong(pitch, yaw);
    const Vec3 left = ViewAlong(0.0f, yaw + 2.0f * WayDegrees);
    int best = 0;
    float least = std::numeric_limits<float>::infinity();
    for (int way = 0; way < Ways; way++) {
        const float turn = WayDegrees * static_cast<float>(way);
        const Vec3 share = ViewAlong(0.0f, turn);
        const auto key = [](float value) {
            return std::fabs(value) > Held ? std::copysign(1.0f, value) : 0.0f;
        };
        const Vec3 velocity = LadderVelocity(ahead * key(share.x) + left * key(share.y), face, onGround);
        const Vec3 off = velocity - wanted;
        const float hurry = std::max(0.0f, std::fabs(velocity.z) - MostClimbShare);
        const float error = Dot(off, off) + hurry * hurry * HurryCost - (way == held ? HeldBonus : 0.0f);
        if (error < least) {
            least = error;
            best = way;
        }
    }

    held = best;
    return WrapDegrees(yaw + WayDegrees * static_cast<float>(best));
}

// Turns an angle (degrees) toward another for some seconds, quickly at first and
// easing in.
float EaseToward(float from, float to, float mostRate, float seconds) {
    const float error = WrapDegrees(to - from);
    const float rate = std::clamp(std::fabs(error) * LookGain, LeastLookRate, mostRate);
    return from + std::copysign(std::min(std::fabs(error), rate * seconds), error);
}

// Whether a player standing at feet gets straight to a place of the same height.
bool IsWayFree(const Vec3 &feet, const Vec3 &place, const Bsp *map) {
    if (map == nullptr) {
        return true;
    }

    const float height = feet.z + StandingHalfHeight + LineLift;
    const TraceResult way = map->Trace(Vec3(feet.x, feet.y, height), Vec3(place.x, place.y, height), Hull::Standing,
        TraceMask::Navigation);
    return !way.startSolid && way.fraction >= 1.0f;
}

// Whether only a side of a player at feet stands on something.
bool IsOverEdge(const Vec3 &feet, const Bsp *map) {
    constexpr float Below = 1.0f;
    return map != nullptr && map->PointContents(feet - Vec3(0.0f, 0.0f, Below)) != ContentsSolid;
}

constexpr float DuckingHalfHeight = 18.0f;

// Whether two places are nearer to each other than aside, and neither is more than a step above.
bool IsBeside(const Vec3 &left, const Vec3 &right, float aside) {
    return Length(left - right) < aside && std::fabs(left.z - right.z) <= StepHeight;
}

// Whether a wall keeps a player at feet, standing or ducked, from going straight
// to a place; a step does not.
bool IsWalledOff(const Vec3 &feet, const Vec3 &place, const Bsp *map) {
    if (map == nullptr) {
        return false;
    }

    const auto isBlocked = [&feet, &place, map](float height) {
        const Vec3 lift(0.0f, 0.0f, height + DuckingHalfHeight);
        const TraceResult way = map->Trace(feet + lift, place + lift, Hull::Ducking, TraceMask::Navigation);
        return way.startSolid || way.fraction < 1.0f;
    };
    return isBlocked(LineLift) && isBlocked(StepHeight);
}

// Whether a player at feet can walk toward a place, as far as it looks ahead.
bool IsClearAhead(const Vec3 &feet, const Vec3 &place, Hull body, const Bsp *map, const NavBrushes *brushes) {
    Vec3 end;
    return map == nullptr
        || WalkStraight(*map, feet, place, WallLookahead, body, end, brushes) == WalkStop::Nothing;
}

// Where a player at feet heads for on its way to a place from which it goes on toward another:
// there, or if a wall is beside its way that ends there, a little into that.
Vec3 LeanIn(const Vec3 &feet, const Vec3 &place, const Vec3 &beyond, Hull body, const Bsp *map,
    const NavBrushes *brushes) {
    const Vec3 toward = place - feet;
    const Vec3 on = beyond - place;
    const float distance = Length2D(toward);
    const float length = Length2D(on);
    if (map == nullptr || !(distance > 0.0f && distance <= LeanDistance) || !(length > 0.0f)) {
        return place;
    }

    const Vec3 lean = place + on * (LeanShare * distance / length);
    const Vec3 pressed = lean - feet;
    if (toward.x * pressed.x + toward.y * pressed.y < LeastLeanGain * distance * Length2D(pressed)) {
        return place;
    }

    Vec3 end;
    const bool slides = IsClearAhead(feet, place, body, map, brushes)
        && WalkStraight(*map, feet, lean, WallLookahead, body, end, brushes) == WalkStop::Wall;
    return slides ? lean : place;
}

// Finds where a player at feet gets on toward the next point of its way, where a wall is in
// the way beside its line, which goes round that: back onto the line as far on as it can.
bool FindClearPlace(const Vec3 &feet, const Vec3 &corner, const Vec3 &next, Hull body, const Bsp *map,
    const NavBrushes *brushes, Vec3 &place) {
    const float length = Length2D(next - corner);
    const float along = std::clamp(Along(corner, next, feet), 0.0f, 1.0f);
    const float step = length > 0.0f ? WallLookahead / length : 1.0f;
    for (const float share : { along + step, along + step * 0.5f, along }) {
        place = corner + (next - corner) * std::min(share, 1.0f);
        if (Length2D(place - feet) > CornerReached && IsClearAhead(feet, place, body, map, brushes)) {
            place = LeanIn(feet, place, next, body, map, brushes);
            return true;
        }
    }

    return false;
}

// For a player at feet whom a wall stops on its way to a place: the least step aside from which
// it gets on, and on along that. For the last inches by the edge of an opening, where it
// would press against the wall and stand.
bool FindSidestep(const Vec3 &feet, const Vec3 &next, Hull body, const Bsp &map, const NavBrushes *brushes,
    Vec3 &place) {
    constexpr float Touch = 1.0f;
    constexpr float GoesOn = 16.0f;
    const float length = Length2D(next - feet);
    Vec3 end;
    if (!(length > 0.0f) || WalkStraight(map, feet, next, GoesOn, body, end, brushes) != WalkStop::Wall
        || Length2D(end - feet) > Touch) {
        return false;
    }

    const Vec3 ahead = Vec3(next.x - feet.x, next.y - feet.y, 0.0f) * (1.0f / length);
    const Vec3 aside(-ahead.y, ahead.x, 0.0f);
    for (const float off : { 2.0f, 4.0f, 8.0f, 16.0f }) {
        for (const float side : { off, -off }) {
            const Vec3 from = feet + aside * side;
            if (WalkStraight(map, feet, from, off, body, end, brushes) == WalkStop::Nothing
                && WalkStraight(map, end, end + ahead * GoesOn, GoesOn, body, place, brushes) == WalkStop::Nothing) {
                place = from + ahead * (off * LeanShare);
                return true;
            }
        }
    }

    return false;
}

// How long a player at rest may take for its first bit of way. With nothing before it, it has
// gone several units by then.
constexpr float StartSeconds = 0.1f;
constexpr float StartedDistance = 0.5f;
// Nearer than this to what is before it, a player touches it.
constexpr float TouchDistance = 1.0f;
// A run-up for a step takes no longer than this, and the run over it no longer than that.
constexpr float RunUpSeconds = 0.35f;
constexpr float RunOnSeconds = 0.6f;
// From one run-up to the next: the time for one, and to run into the step again.
constexpr float RunUpGapSeconds = 1.0f;

// Moves a player by its keys for some seconds, or until it is far enough from where along
// ahead, of length 1. Returns whether it got that far.
bool RunsAhead(const PlayerMover &mover, PlayerMoveState &player, const Vec3 &where, const Vec3 &ahead, float enough,
    float seconds) {
    MoveInput keys;
    keys.heading = ahead;
    keys.forward = mover.Params().maxSpeed;
    const int frames = static_cast<int>(std::lround(seconds / mover.Params().frameSeconds));
    for (int frame = 0; frame < frames; frame++) {
        mover.Step(player, keys);
        if (Dot(player.origin - where, ahead) >= enough) {
            return true;
        }
    }

    return false;
}

// Whether a standing player at rest does not get going along ahead, of length 1, though nothing it
// could not walk over is there. A step whose face is a little off upright does that: the player's
// first moves are so short that they end on the face and are taken back, for good.
bool IsHeld(const PlayerMover &mover, const PlayerMoveState &player, const Vec3 &ahead, const Bsp &map) {
    const TraceResult touch =
        map.Trace(player.origin, player.origin + ahead * TouchDistance, Hull::Standing, TraceMask::Navigation);
    PlayerMoveState starts = player;
    return !touch.startSolid && touch.fraction < 1.0f
        && !RunsAhead(mover, starts, player.origin, ahead, StartedDistance, StartSeconds);
}

// Finds how such a player runs up for the step, on which it then is over the face in one move:
// the shortest run-up that does it, straight back or, with a wall there, to a side.
bool FindRunUp(const PlayerMover &mover, const PlayerMoveState &standing, const Vec3 &ahead, float distance,
    float &yaw, float &seconds) {
    // On the step past its edge, or at the end of the way before that.
    constexpr float Over = 16.0f;
    constexpr float Diagonal = 0.70710678f;
    constexpr int Parts = 3;
    constexpr float Endless = std::numeric_limits<float>::infinity();
    const float enough = std::min(Over, std::max(distance, 2.0f * TouchDistance));
    const Vec3 aside(-ahead.y, ahead.x, 0.0f);
    const Vec3 ways[] = { ahead * -1.0f, (aside - ahead) * Diagonal, (aside + ahead) * -Diagonal, aside,
        aside * -1.0f };
    for (const Vec3 &back : ways) {
        PlayerMoveState player = standing;
        for (int part = 1; part <= Parts; part++) {
            RunsAhead(mover, player, standing.origin, back, Endless, RunUpSeconds / static_cast<float>(Parts));
            // Not off a ledge.
            if (!player.onGround || std::fabs(player.origin.z - standing.origin.z) > StepHeight) {
                break;
            }

            PlayerMoveState runs = player;
            if (RunsAhead(mover, runs, standing.origin, ahead, enough, RunOnSeconds) && runs.onGround) {
                yaw = YawTo(Vec3(), back);
                seconds = RunUpSeconds * static_cast<float>(part) / static_cast<float>(Parts);
                return true;
            }
        }
    }

    return false;
}

// Whether the map has a floor under a player at feet, standing or ducked, not
// under bottom.
bool HasFloor(const Vec3 &feet, float bottom, const Bsp *map) {
    if (map == nullptr) {
        return false;
    }

    const Vec3 start(feet.x, feet.y, feet.z + DuckingHalfHeight + LineLift);
    const Vec3 end(feet.x, feet.y, bottom + DuckingHalfHeight);
    const TraceResult trace = map->Trace(start, end, Hull::Ducking, TraceMask::Navigation);
    return !trace.startSolid && trace.fraction < 1.0f;
}

// The place by a landing that a player comes down on: one on a ledge's very edge
// is moved away from that. Walls are no edges.
Vec3 InsideLedge(const Vec3 &landing, const Bsp *map) {
    constexpr float Reach = 8.0f;
    const auto isDrop = [&landing, map](const Vec3 &offset) {
        const Vec3 above = landing + offset + Vec3(0.0f, 0.0f, DuckingHalfHeight + LineLift);
        return !HasFloor(landing + offset, landing.z - LandingHeight, map)
            && !map->Trace(above, above, Hull::Ducking, TraceMask::Navigation).startSolid;
    };
    if (map == nullptr) {
        return landing;
    }

    Vec3 offsets;
    int count = 0;
    for (const float x : { -Reach, 0.0f, Reach }) {
        for (const float y : { -Reach, 0.0f, Reach }) {
            const Vec3 offset(x, y, 0.0f);
            if (!isDrop(offset)) {
                offsets = offsets + offset;
                count++;
            }
        }
    }

    const Vec3 inside = count > 0 ? landing + offsets * (1.0f / static_cast<float>(count)) : landing;
    return HasFloor(inside, landing.z - LandingHeight, map) ? inside : landing;
}

// Whether a player that walks from feet along a unit vector has ground until it
// is this far.
bool HasGroundAlong(const Vec3 &feet, const Vec3 &along, float distance, const Bsp *map) {
    // Of the ladder's hole, a player falls only into the middle.
    constexpr float Step = 1.0f;
    for (float ahead = Step; map != nullptr && ahead <= distance; ahead += Step) {
        if (!HasFloor(feet + along * ahead, feet.z - LandingHeight, map)) {
            return false;
        }
    }

    return true;
}

// Which way a player that stands at feet touching a ladder gets off it, or zero:
// away from its face, but with no world under its middle, over the ladder's hole
// or on an entity, a player only moves along the face, so to the nearer side.
Vec3 WayOffFace(const LadderShape &ladder, const Vec3 &feet, const Bsp *map) {
    constexpr float Step = 4.0f;
    const Vec3 away = SideOf(ladder, feet);
    if (map == nullptr || !IsOverEdge(feet, map)) {
        const bool leads = map == nullptr || HasFloor(feet + away * OffFaceDistance, feet.z - LandingHeight, map);
        return leads ? away : Vec3();
    }

    const auto isGround = [map](const Vec3 &place) {
        const Vec3 below(place.x, place.y, place.z - LandingHeight);
        return map->Trace(place + Vec3(0.0f, 0.0f, LineLift), below, Hull::Point, TraceMask::Navigation).fraction
            < 1.0f;
    };
    const Vec3 across(away.y, away.x, 0.0f);
    for (float aside = Step; aside <= LeaveDistance; aside += Step) {
        for (const float side : { 1.0f, -1.0f }) {
            const Vec3 place = feet + across * (side * aside);
            const bool getsOff = !IsOverEdge(place, map) || !Touches(ladder, place);
            if (getsOff && isGround(place) && IsWayFree(feet, place, map)) {
                return across * side;
            }
        }
    }

    return Vec3();
}

// Where along the ladder's face, from its middle, a player at feet climbs to its
// landing: where that lies, unless something is in the way there and it gets
// further elsewhere. A line with room for straying a little is better.
float FindClimbLine(const Climb &climb, const Vec3 &feet, const Vec3 &landing, const Bsp *map) {
    const float landingAt = std::clamp(Dot(landing - climb.middle, climb.across), -climb.halfWidth, climb.halfWidth);
    if (map == nullptr) {
        return landingAt;
    }

    constexpr float Stray = 4.0f;
    // At the climber's distance from the ladder.
    const float depth = Dot(feet - climb.middle, climb.out);
    // How much of the way up or down is free there, or -1 where nobody fits.
    const auto free = [&](float line) {
        const Vec3 place = climb.middle + climb.out * depth + climb.across * line;
        const Vec3 start(place.x, place.y, feet.z + StandingHalfHeight + LineLift);
        const Vec3 end(place.x, place.y, landing.z + StandingHalfHeight + LineLift);
        const TraceResult way = map->Trace(start, end, Hull::Standing, TraceMask::Navigation);
        return way.startSolid ? -1.0f : way.fraction;
    };
    float best = landingAt;
    float farthest = 0.0f;
    bool bestHasRoom = false;
    for (const float line : { landingAt, 0.0f, landingAt * 0.5f, -climb.halfWidth * 0.5f, climb.halfWidth * 0.5f }) {
        const float reaches = free(line);
        const bool hasRoom = reaches == 1.0f && free(line - Stray) == 1.0f && free(line + Stray) == 1.0f;
        if (reaches > farthest || (reaches == farthest && hasRoom && !bestHasRoom)) {
            farthest = reaches;
            best = line;
            bestHasRoom = hasRoom;
        }
    }

    return best;
}

// Whether a climber has to duck to get on up: something is right above its
// head. Ducking off the ground lifts its feet, and its head comes down.
bool NeedsDuck(const RouteInput &input, const Bsp *map) {
    if (map == nullptr) {
        return false;
    }

    // Ducked already it stays so until it has room to stand.
    const Vec3 origin = input.feet + Vec3(0.0f, 0.0f, StandingHalfHeight);
    const Vec3 above = origin + Vec3(0.0f, 0.0f, HeadRoom);
    const TraceResult room = map->Trace(origin, above, Hull::Standing, TraceMask::Navigation);
    return room.startSolid || room.fraction < 1.0f;
}

// How long a special move may take a player of this top speed; creeps: it is a
// drop that began ducked.
float LimitSeconds(NavMove move, bool creeps, float maxSpeed) {
    if (move == NavMove::Ladder) {
        return LadderSeconds;
    }

    if (!creeps) {
        return MoveSeconds;
    }

    const float slowness = MovementParams().maxSpeed / std::max(maxSpeed, 1.0f);
    return std::min(DuckedDropSeconds * slowness, MaxDuckedDropSeconds);
}

// Whether standing does not fit in the area.
bool CrouchOnly(const NavGraph &graph, int area) {
    return area >= 0 && static_cast<std::size_t>(area) < graph.Areas().size()
        && (graph.Areas()[static_cast<std::size_t>(area)].flags & NavCrouchOnly) != 0;
}

// Whether the bot plans around what others found blocked, and tells them.
bool SharesBlocks(const RouteInput &input, const NavLive *live) {
    return live != nullptr && (input.flags & BB_MOVEMENT_SHARES_BLOCKS) != 0;
}

// Tells the others of a move or a brush the bot could not get past, or did.
void Report(const RouteInput &input, NavLive *live, const NavKey &key) {
    if (SharesBlocks(input, live)) {
        live->blocks.Report(key, input.entity, input.time);
    }
}

void Pass(const RouteInput &input, NavLive *live, const NavKey &key) {
    if (SharesBlocks(input, live)) {
        live->blocks.Pass(key);
    }
}

// Whether the bot takes turns with its team on ladders.
bool TakesTurns(const RouteInput &input, const NavLive *live) {
    return live != nullptr && (input.flags & BB_MOVEMENT_LADDER_TURNS) != 0 && live->ladders.Active(input.time);
}

// Whether the feet are on a mover, whose floor is at this height, or a little
// over it, and at most so far beyond its sides.
bool IsOnMover(const NavMover &mover, float floorZ, const Vec3 &feet, float over, float beyond = 0.0f) {
    return mover.IsOver(feet, -beyond) && feet.z >= floorZ - StepHeight && feet.z <= floorZ + over;
}

// Where a bot goes on its way through a gate and on to a place behind it: to the
// gate until it is about between the two.
const Vec3 &Through(const Vec3 &feet, const Vec3 &gate, const Vec3 &beyond) {
    const float along = std::clamp(Along(gate, beyond, feet), 0.0f, 1.0f);
    return Length2D(gate + (beyond - gate) * along - feet) <= GateDistance ? beyond : gate;
}

// The place to get onto or off a lift that is nearest to feet, of those at a stop
// that are about as good as place: two that go to each other's side meet there. Not
// one between narrow posts when another has room.
Vec3 NearestGate(const NavMover &mover, std::size_t stop, const Vec3 &place, const Vec3 &feet) {
    const bool on = mover.IsOver(feet, 0.0f);
    const auto isNear = [&place](const NavBoarding &boarding) {
        return Length2D(boarding.feet - place) <= GateSpread;
    };
    const std::vector<NavBoarding> &gates = mover.stops[stop].boardings;
    const bool wide = std::any_of(gates.begin(), gates.end(),
        [&isNear](const NavBoarding &boarding) { return boarding.wide && isNear(boarding); });
    Vec3 nearest = place;
    float least = Never;
    for (const NavBoarding &boarding : gates) {
        const float away = Length2D(feet - (on ? mover.Inside(boarding.feet) : boarding.feet));
        if (away < least && isNear(boarding) && (boarding.wide || !wide)) {
            nearest = boarding.feet;
            least = away;
        }
    }

    return nearest;
}

// Runs toward a place.
void RunTo(const Vec3 &place, const RouteInput &input, RouteOutput &output) {
    output.moveYaw = YawTo(input.feet, place);
    output.moveSpeed = input.movement.maxSpeed;
}

// Runs to next on the way from gate to beyond, or back, without the speed it has
// across that way: it would run off beside the lift.
void RunAlong(const Vec3 &next, const Vec3 &gate, const Vec3 &beyond, const RouteInput &input, RouteOutput &output) {
    const Vec3 along = Direction(Vec3(gate.x, gate.y, 0.0f), Vec3(beyond.x, beyond.y, 0.0f));
    const Vec3 velocity(input.velocity.x, input.velocity.y, 0.0f);
    const Vec3 across = velocity - along * Dot(velocity, along);
    RunTo(next - across * BrakeSeconds, input, output);
}

bool Hangs(const RouteInput &input) {
    return input.onLadder && !input.onGround;
}

// The middle of the bot's hull.
Vec3 MiddleOf(const RouteInput &input) {
    return input.feet + Vec3(0.0f, 0.0f, input.ducked ? DuckingHalfHeight : StandingHalfHeight);
}

// The ladder a player at feet touches, or null.
const LadderShape *LadderAt(const NavGraph &graph, const Vec3 &feet) {
    const auto &ladders = graph.Ladders();
    const auto touched = std::find_if(
        ladders.begin(), ladders.end(), [&feet](const LadderShape &ladder) { return Touches(ladder, feet); });
    return touched != ladders.end() ? &*touched : nullptr;
}

// The bot as a hop's steering sees it.
PlayerMoveState PlayerOf(const RouteInput &input) {
    PlayerMoveState player;
    player.origin = MiddleOf(input);
    player.velocity = input.velocity;
    player.onGround = input.onGround;
    player.ducked = input.ducked;
    player.staminaMs = input.staminaMs;
    return player;
}

// Delays every link of a ladder: whoever is on it is in the way of all of them.
void DelayLadder(const NavGraph &graph, int ladder, float seconds, std::vector<NavDelay> &delays) {
    for (std::size_t area = 0; area < graph.Areas().size(); area++) {
        const std::vector<NavLink> &links = graph.Areas()[area].links;
        for (std::size_t index = 0; index < links.size(); index++) {
            if (links[index].move == NavMove::Ladder && links[index].record == ladder) {
                AddDelay(delays, { static_cast<int>(area), static_cast<int>(index) }, seconds);
            }
        }
    }
}

// Whether the area has a climb down a ladder that a player falling along the drop
// catches: the drop is that climb out of turn.
bool FallsDownLadder(const NavGraph &graph, const NavNode &area, const NavLink &drop) {
    // Half a player, and as much as it strays from the mesh's places.
    constexpr float Side = 32.0f;
    return std::any_of(area.links.begin(), area.links.end(), [&](const NavLink &link) {
        if (link.move != NavMove::Ladder || link.to.z >= link.from.z || link.record < 0) {
            return false;
        }

        const LadderShape &ladder = graph.Ladders()[static_cast<std::size_t>(link.record)];
        return drop.to.x >= ladder.mins.x - Side && drop.to.x <= ladder.maxs.x + Side
            && drop.to.y >= ladder.mins.y - Side && drop.to.y <= ladder.maxs.y + Side;
    });
}

// Leaves those drops out: a player that takes turns takes the ladder instead.
void ShutDropsDownLadders(const NavGraph &graph, std::vector<NavDelay> &delays) {
    for (std::size_t area = 0; area < graph.Areas().size(); area++) {
        const NavNode &node = graph.Areas()[area];
        for (std::size_t index = 0; index < node.links.size(); index++) {
            if (node.links[index].move == NavMove::Drop && FallsDownLadder(graph, node, node.links[index])) {
                AddDelay(delays, { static_cast<int>(area), static_cast<int>(index) },
                    std::numeric_limits<float>::infinity());
            }
        }
    }
}

// Whether a player gets from a place to another straight over ground without
// coming nearer to keepOff than it is, or under a lift it is not under yet; puts
// to on the ground there.
bool IsOpenGround(const NavGraph &graph, const NavBrushes &brushes, const Vec3 &from, const Vec3 &keepOff, Vec3 &to) {
    // Rounding brings nobody nearer.
    constexpr float Slack = 0.1f;
    const float nearest = Length2D(from - keepOff) - Slack;
    const int steps = std::max(1, static_cast<int>(std::ceil(Length2D(to - from) / WalkProbe)));
    const int start = graph.AreaAt(from, &brushes);
    const int under = start >= 0 ? graph.Areas()[static_cast<std::size_t>(start)].under : -1;
    Vec3 last = from;
    for (int step = 1; step <= steps; step++) {
        Vec3 place = from + (to - from) * (static_cast<float>(step) / static_cast<float>(steps));
        place.z = last.z;
        const int area = graph.AreaAt(place, &brushes);
        if (area < 0 || Length2D(place - keepOff) < nearest) {
            return false;
        }

        const NavNode &node = graph.Areas()[static_cast<std::size_t>(area)];
        place.z = node.GroundZ(place.x, place.y);
        const bool entersUnder = node.under >= 0 && node.under != under;
        if ((node.flags & NavHazard) != 0 || entersUnder || std::fabs(place.z - last.z) > StepHeight) {
            return false;
        }

        last = place;
    }

    to = last;
    return true;
}

// The link a key names, or null.
const NavLink *LinkOf(const NavGraph &graph, const NavKey &key) {
    if (key.area < 0 || key.link < 0 || static_cast<std::size_t>(key.area) >= graph.Areas().size()) {
        return nullptr;
    }

    const std::vector<NavLink> &links = graph.Areas()[static_cast<std::size_t>(key.area)].links;
    return static_cast<std::size_t>(key.link) < links.size() ? &links[static_cast<std::size_t>(key.link)] : nullptr;
}

// Whether feet are where players wait for the lift of a ride, or at its button: a
// ride may begin there too. No is what other links get.
bool IsByLift(const NavGraph &graph, const NavKey &key, const Vec3 &feet, const Bsp *map) {
    const NavLink *link = LinkOf(graph, key);
    if (link == nullptr || link->move != NavMove::Ride) {
        return false;
    }

    const NavStop &stop = graph.Movers()[static_cast<std::size_t>(link->record)].stops[link->stop];
    const auto isAt = [&feet](const Vec3 &place) {
        return Length2D(feet - place) <= TakeoffDistance && std::fabs(feet.z - place.z) <= TakeoffHeight;
    };
    return (isAt(stop.button.feet) || std::any_of(stop.waits.begin(), stop.waits.end(), isAt))
        && IsWayFree(feet, link->from, map);
}

// The area a link leads to, or -1 for a key that names no link.
int TargetOf(const NavGraph &graph, const NavKey &key) {
    const NavLink *link = LinkOf(graph, key);
    return link != nullptr ? link->target : -1;
}

// Whether feet are at the stretch of border a walk crosses.
bool IsAtBorder(const NavStep &step, const Vec3 &feet) {
    const float along = std::clamp(Along(step.edgeA, step.edgeB, feet), 0.0f, 1.0f);
    return Length2D(step.edgeA + (step.edgeB - step.edgeA) * along - feet) <= BorderDistance;
}

// Whether a step is a walk with nothing to break before it: a special move has
// its own time limit, and so has a breakable.
bool IsOpenWalk(const NavStep &step, const NavBrushes &brushes) {
    return !Special(step.move) && std::none_of(step.breaks.begin(), step.breaks.end(), [&brushes](int model) {
        return model != 0 && !brushes.Gone(model);
    });
}

// The walks that lead back over the border a walk crosses: what stands there
// is in their way too.
std::vector<NavKey> WaysBack(const NavGraph &graph, const NavKey &key) {
    std::vector<NavKey> keys;
    const int target = TargetOf(graph, key);
    if (target < 0) {
        return keys;
    }

    const std::vector<NavLink> &links = graph.Areas()[static_cast<std::size_t>(target)].links;
    for (std::size_t index = 0; index < links.size(); index++) {
        if (links[index].target == key.area && !Special(links[index].move)) {
            keys.push_back({ target, static_cast<int>(index) });
        }
    }

    return keys;
}

} // namespace

void Route::SetGoal(const Vec3 &goal) {
    m_hasGoal = true;
    m_goal = goal;
}

void Route::Clear() {
    m_hasGoal = false;
    if (m_held) {
        return;
    }

    Drop();
    if (!m_hasLive) {
        m_closures.clear();
    }
}

void Route::Drop() {
    m_points.clear();
    m_path.clear();
    m_step = 0;
    m_next = 0;
    m_special = false;
    m_held = false;
    m_getsOff = false;
    m_turnsBack = false;
    m_asks = false;
    m_plannedAt = std::numeric_limits<float>::lowest();
}

void Route::Begin(float time) {
    m_special = true;
    m_specialSince = time;
    m_leftGround = false;
    m_hop = HopPlan();
    m_hopProgress = HopProgress();
    m_hopSeenAt = time;
    m_hopRun = NoHopRun;
    m_way = WayProgress();
    m_creeps = false;
    m_climbed = false;
    m_climbLine = NoClimbLine;
    m_climbDucks = false;
    m_looksOn = false;
    m_ladderKeys = -1;
    m_climbTo = m_points[m_next].point;
    m_jumpedOff = false;
    m_turnsBack = false;
    m_holds = false;
    // A ride goes on after a fight. Who stood in that was not held up on its way.
    m_ride.slowSince = time;
    const float rise = m_points[m_next].point.z - m_points[m_next - 1].point.z;
    m_flight.counts = false;
    m_tries = Tries();
    m_tries.fromZ = m_points[m_next - 1].point.z;
    m_tries.rises = rise > 0.0f;
    m_tries.falls = rise < 0.0f;
}

void Route::FollowFlight(const RouteInput &input) {
    if (!input.onGround && !m_flight.open) {
        m_tries.told = ToldTry();
        m_flight = Flight();
        m_flight.open = true;
        m_flight.seen = m_onGround;
        m_flight.asked = m_askedJump;
        m_flight.tookOff = m_lastFeet;
        m_flight.speed = Length2D(input.velocity);
        m_flight.rest = std::min(input.time - m_groundSince, BB_LONG_REST);
        m_flight.highest = input.feet.z;
        m_flight.lowest = input.feet.z;
    }

    if (m_flight.open) {
        m_flight.highest = std::max(m_flight.highest, input.feet.z);
        m_flight.lowest = std::min(m_flight.lowest, input.feet.z);
    }

    if (input.onGround && m_flight.open) {
        m_flight.open = false;
        m_flight.touched = true;
        m_flight.touch = input.feet;
    }

    // Until it stands the time on the ground has not begun.
    if (!input.onGround || !m_onGround) {
        m_groundSince = input.time;
    }

    m_onGround = input.onGround;
}

void Route::FollowAttempt() {
    // Stepping off an edge as it lines up for a hop is no try of it.
    const bool hop = Leaps(m_points[m_next].move);
    if (m_flight.open && m_flight.seen && !m_flight.counts && (m_flight.asked || !hop)) {
        m_flight.counts = true;
        m_tries.count++;
    }
}

Route::Flight Route::ToldTry() const {
    // A later try has to rise this much higher to be the one worth telling of.
    constexpr float HigherBy = 1.0f;
    const bool first = !m_tries.told.counts;
    const bool higher = m_tries.rises && m_flight.highest > m_tries.told.highest + HigherBy;
    return m_flight.counts && (first || higher) ? m_flight : m_tries.told;
}

void Route::EndMove(bb_route_event_kind kind, bb_route_cause cause, float time, bb_route_event &event) {
    m_special = false;
    m_held = false;
    m_goes = false;
    m_asks = false;
    if (!m_getsOff) {
        TellMove(kind, cause, time, event);
        if (kind == BB_ROUTE_EVENT_LANDED) {
            CountLanding(time);
        }
    }
}

void Route::CountLanding(float time) {
    const NavWaypoint &landed = m_points[m_next];
    if (landed.move == NavMove::Ride || landed.move == NavMove::Teleport) {
        return;
    }

    m_landings.erase(std::remove_if(m_landings.begin(), m_landings.end(),
                         [time](const Landing &landing) {
                             return landing.lastAt > time || landing.lastAt < time - LandingAgainSeconds;
                         }),
        m_landings.end());
    const Vec3 &from = m_points[m_next - 1].point;
    const auto same = std::find_if(m_landings.begin(), m_landings.end(), [&](const Landing &landing) {
        return IsBeside(landing.from, from, TwinDistance) && IsBeside(landing.to, landed.point, TwinDistance);
    });
    if (same != m_landings.end()) {
        same->key = landed.key;
        same->count++;
        same->lastAt = time;
        return;
    }

    if (m_landings.size() >= MaxLandings) {
        m_landings.erase(m_landings.begin());
    }

    m_landings.push_back({ landed.key, from, landed.point, 1, time });
}

void Route::ShutVainMoves(const NavGraph &graph, float time) {
    for (Landing &landing : m_landings) {
        if (landing.count >= VainLandings) {
            // It works, so the bot takes it again where it is the only way, or any other is
            // longer than that.
            Shut(graph, landing.key, time, FailureSeconds, TwinDistance, false);
            // The next one like it, if another area has that, does not get as many tries.
            landing.count = VainLandings - 1;
        }
    }
}

void Route::TellMove(bb_route_event_kind kind, bb_route_cause cause, float time, bb_route_event &event) const {
    event.kind = kind;
    event.move = static_cast<std::int32_t>(m_points[m_next].move);
    event.cause = cause;
    // One that turned back went the other way.
    event.from = ToBbVec3(m_points[m_turnsBack ? m_next : m_next - 1].point);
    event.to = ToBbVec3(m_points[m_turnsBack ? m_next - 1 : m_next].point);
    event.seconds = time - m_specialSince;
    event.at = ToBbVec3(m_feet);
    const NavMove move = m_points[m_next].move;
    if (move == NavMove::Ride || move == NavMove::Teleport) {
        return;
    }

    bb_route_attempt &attempt = event.attempt;
    attempt.known = 1;
    attempt.tries = m_tries.count;
    if (m_tries.count == 0) {
        return;
    }

    const Flight told = ToldTry();
    attempt.touched = told.touched ? 1 : 0;
    attempt.took_off = ToBbVec3(told.tookOff);
    attempt.touch = ToBbVec3(told.touch);
    attempt.speed = told.speed;
    attempt.rest = told.rest;
    attempt.rose = (m_tries.falls ? told.lowest : told.highest) - m_tries.fromZ;
}

void Route::FailMove(const NavGraph &graph, const RouteInput &input, NavLive *live, bb_route_cause cause,
    bb_route_event &event) {
    const NavKey key = m_points[m_next].key;
    const NavLink *link = LinkOf(graph, key);
    if (cause == BB_ROUTE_CAUSE_TIME || link == nullptr) {
        Shut(graph, key, input.time, FailureSeconds, SameMoveDistance, true);
        if (!m_getsOff) {
            Report(input, live, key);
        }
    } else {
        // Teammates are no fact of the map: the others are not told.
        Close({ NavKey(), input.time + FailureSeconds, true, link->record, false });
    }

    EndMove(BB_ROUTE_EVENT_FAILED, cause, input.time, event);
    Drop();
}

void Route::Shut(const NavGraph &graph, const NavKey &key, float time, float seconds, float aside, bool shut) {
    if (key.area < 0 || static_cast<std::size_t>(key.area) >= graph.Areas().size()) {
        return;
    }

    const std::vector<NavLink> &links = graph.Areas()[static_cast<std::size_t>(key.area)].links;
    if (key.link < 0 || static_cast<std::size_t>(key.link) >= links.size()) {
        return;
    }

    const NavLink &failed = links[static_cast<std::size_t>(key.link)];
    for (std::size_t index = 0; index < links.size(); index++) {
        const NavLink &link = links[index];
        if (!Special(link.move) || !IsBeside(link.from, failed.from, aside)
            || !IsBeside(link.to, failed.to, aside)) {
            continue;
        }

        Close({ key.area, static_cast<int>(index) }, time + seconds, shut);
    }
}

void Route::Close(const NavKey &key, float until, bool shut) {
    Close({ key, until, shut, -1, false });
}

void Route::Close(const Closure &closure) {
    m_closures.push_back(closure);
    if (m_closures.size() > MaxClosures) {
        m_closures.erase(std::min_element(m_closures.begin(), m_closures.end(),
            [](const Closure &left, const Closure &right) { return left.until < right.until; }));
    }
}

void Route::Plan(const NavGraph &graph, const RouteInput &input, const Bsp *map, const NavLive *live) {
    m_points.clear();
    m_path.clear();
    m_step = 0;
    m_next = 0;
    m_plannedAt = input.time;
    m_plannedGoal = m_goal;
    m_closures.erase(std::remove_if(m_closures.begin(), m_closures.end(),
                         [&input](const Closure &closure) {
                             return closure.until <= input.time || closure.until > input.time + MaxClosureSeconds;
                         }),
        m_closures.end());
    ShutVainMoves(graph, input.time);
    // Whether the bot is by what it breaks is found out anew.
    m_break.active = false;
    NavAbility ability = NavAbility::From(input.movement);
    ability.ways = (input.flags & BB_MOVEMENT_WAYS) != 0;
    ability.rides = live != nullptr && (input.flags & BB_MOVEMENT_RIDES) != 0;
    ability.escorts = live != nullptr && (input.flags & BB_MOVEMENT_ESCORTS) != 0;
    m_plannedEscorts = ability.escorts;
    NavQuery query;
    if (live != nullptr) {
        m_plannedVersion = live->brushes.Version();
        query.brushes = &live->brushes;
        ability.breaks = map != nullptr && (input.flags & BB_MOVEMENT_BREAKS) != 0;
    }

    for (const Closure &closure : m_closures) {
        const bool turnsRound = closure.left && m_waits && closure.ladder != m_waitedLadder;
        const float seconds =
            closure.shut || turnsRound ? std::numeric_limits<float>::infinity() : closure.until - input.time;
        if (closure.ladder >= 0) {
            DelayLadder(graph, closure.ladder, seconds, query.delays);
        } else {
            AddDelay(query.delays, closure.key, seconds);
        }
    }

    if (m_waits) {
        DelayLadder(graph, m_waitedLadder, m_freeIn, query.delays);
    }

    if (TakesTurns(input, live)) {
        ShutDropsDownLadders(graph, query.delays);
    }

    if (SharesBlocks(input, live)) {
        live->blocks.Delays(input.time, query.delays);
    }

    if (live != nullptr && PlanFromMover(graph, input, ability, query)) {
        return;
    }

    if (!graph.FindPath(input.feet, m_goal, ability, m_path, query)) {
        return;
    }

    NavGraph::Smooth(input.feet, m_goal, m_path, m_points, IsLedPlainly(input.time) ? nullptr : map, query.brushes);
    m_next = std::min<std::size_t>(1, m_points.size());
}

bool Route::PlanFromMover(const NavGraph &graph, const RouteInput &input, const NavAbility &ability,
    const NavQuery &query) {
    // A platform that lies on ground of the graph is walked over like that.
    const int under = graph.AreaAt(input.feet, query.brushes);
    if (under >= 0
        && input.feet.z - graph.Areas()[static_cast<std::size_t>(under)].GroundZ(input.feet.x, input.feet.y)
            <= StepHeight) {
        return false;
    }

    for (const NavMover &mover : graph.Movers()) {
        const NavBrushState *state = query.brushes->Find(mover.model);
        const float floorZ = state != nullptr
            ? mover.stops[0].floorZ + mover.Offset(*state) - mover.stops[0].offset
            : 0.0f;
        if (state == nullptr || state->gone || !IsOnMover(mover, floorZ, input.feet, BodyHeight, HullHalfWidth)) {
            continue;
        }

        // While it moves there is no way off it for one that is wholly on it.
        for (std::size_t stop = 0; stop < mover.stops.size(); stop++) {
            if (!mover.IsAt(stop, *state)) {
                continue;
            }

            for (const NavBoarding &boarding : mover.stops[stop].boardings) {
                if (!graph.FindPath(boarding.feet, m_goal, ability, m_path, query)) {
                    continue;
                }

                std::vector<NavWaypoint> rest;
                NavGraph::Smooth(boarding.feet, m_goal, m_path, rest);
                m_points.push_back({ input.feet, NavMove::Walk, NavKey(), {} });
                m_points.push_back({ mover.Inside(boarding.feet), NavMove::Walk, NavKey(), {} });
                m_points.insert(m_points.end(), rest.begin(), rest.end());
                m_next = 1;
                return true;
            }
        }

        // One across the edge goes back to the ground beside it: there it would be
        // caught, and hold the lift up for good.
        if (!mover.IsOver(input.feet, HullHalfWidth)) {
            continue;
        }

        return true;
    }

    return false;
}

void Route::Advance(const NavGraph &graph, const RouteInput &input, const Bsp *map, const NavLive *live) {
    while (m_next < m_points.size() && !Special(m_points[m_next].move) && !IsObstacle(m_points[m_next], live)) {
        const Vec3 &from = m_points[m_next - 1].point;
        const Vec3 &to = m_points[m_next].point;
        // A learned way leads the bot to its start itself. That lies back from the
        // edge, and one that is on its other side would walk on over that. Beside a
        // lift others may stand where it would wait.
        const bool startsWay = m_next + 1 < m_points.size()
            && (m_points[m_next + 1].move == NavMove::Way || m_points[m_next + 1].move == NavMove::Ride);
        // A jump begins from the floor of its takeoff, not from steps below that.
        const bool startsHop = m_next + 1 < m_points.size() && Leaps(m_points[m_next + 1].move);
        if (startsHop && input.feet.z < to.z - StepHeight) {
            if (StandsUnder(input, to)) {
                Avoid(m_points[m_next + 1].key, input.time);
            }

            break;
        }

        const float arriveDistance = startsWay ? TakeoffDistance : ArriveDistance;
        const bool near =
            (Length2D(input.feet - to) <= arriveDistance && std::fabs(input.feet.z - to.z) <= ArriveHeight)
            || (startsWay && IsByLift(graph, m_points[m_next + 1].key, input.feet, map));
        const bool passed = Along(from, to, input.feet) >= 1.0f;
        if (!near && !passed) {
            break;
        }

        // Round a corner the bot goes on to that until the way on is clear: from before
        // it, it would run into the wall.
        const bool bends = m_next + 1 < m_points.size() && !Special(m_points[m_next + 1].move);
        if (bends && !passed && !IsLedPlainly(input.time) && Length2D(input.feet - to) > CornerReached
            && !IsClearAhead(input.feet, m_points[m_next + 1].point, Hull::Ducking, map,
                live != nullptr ? &live->brushes : nullptr)) {
            break;
        }

        m_next++;
    }
}

void Route::Avoid(const NavKey &key, float time) {
    Close(key, time + FailureSeconds, IsClosed(key, time));
    m_plannedAt = std::min(m_plannedAt, time - ReplanSeconds);
}

bool Route::StandsUnder(const RouteInput &input, const Vec3 &takeoff) {
    const bool under = input.onGround && Length2D(input.feet - takeoff) <= ArriveDistance;
    if (!under || !(input.time - m_underAt >= 0.0f && input.time - m_underAt <= HopGapSeconds)) {
        m_underSince = input.time;
    }

    if (under) {
        m_underAt = input.time;
    }

    return input.time - m_underSince > UnderSeconds;
}

bool Route::IsObstacle(NavWaypoint &waypoint, const NavLive *live) {
    NavModels whole {};
    std::size_t count = 0;
    for (const int model : waypoint.breaks) {
        if (model != 0 && (live == nullptr || !live->brushes.Gone(model))) {
            whole[count] = model;
            count++;
        }
    }

    waypoint.breaks = whole;
    return count > 0;
}

std::size_t Route::NextObstacle(const NavLive *live) {
    if (m_next == 0 || m_next >= m_points.size()) {
        return m_points.size();
    }

    if (IsObstacle(m_points[m_next], live)) {
        return m_next;
    }

    // Players shoot before they get there.
    const std::size_t after = m_next + 1;
    const bool walks = !Special(m_points[m_next].move);
    return walks && after < m_points.size() && IsObstacle(m_points[after], live) ? after : m_points.size();
}

float Route::FindAim(const RouteInput &input, const Bsp &map, const Breakable &breakable, const Vec3 &from,
    const Vec3 &to, bool search, Vec3 &aim) const {
    // The view stays where it was as long as that shows the breakable.
    if (m_break.aimed && m_break.model == breakable.model) {
        aim = m_break.aim;
        const float distance = Meets(map, breakable, input.eye, Direction(input.eye, aim));
        if (distance != Never) {
            return distance;
        }
    }

    aim = AimPoint(breakable, from, to, input.eye.z);
    const float distance = Meets(map, breakable, input.eye, Direction(input.eye, aim));
    return distance == Never && search ? SearchAim(map, breakable, from, to, input.eye, aim) : distance;
}

bool Route::MaySearch(float time) {
    if (std::fabs(time - m_searchedAt) < SearchSeconds) {
        return false;
    }

    m_searchedAt = time;
    return true;
}

int Route::ModelToBegin(const NavGraph &graph, const RouteInput &input, const Bsp &map, const NavLive &live,
    std::size_t obstacle, int only, Vec3 &aim) {
    const Vec3 &takeoff = m_points[obstacle - 1].point;
    const float distance = input.knife ? TakeoffDistance : ShootDistance;
    if (!input.onGround || input.onLadder || Length2D(input.feet - takeoff) > distance
        || std::fabs(input.feet.z - takeoff.z) > TakeoffHeight) {
        return 0;
    }

    const bool search = MaySearch(input.time);
    int first = 0;
    float nearest = Never;
    for (const int model : m_points[obstacle].breaks) {
        const Breakable *breakable = graph.FindBreakable(model);
        if (breakable == nullptr || (only != 0 && model != only)
            || std::isinf(graph.BreakSeconds(model, &live.brushes))) {
            continue;
        }

        // Of two as near the first counts.
        Vec3 point;
        const float met = FindAim(input, map, *breakable, takeoff, m_points[obstacle].point, search, point);
        if (met < nearest) {
            first = model;
            nearest = met;
            aim = point;
        }
    }

    return first;
}

void Route::TurnTo(int model, std::size_t obstacle, const NavLive &live, float time) {
    if (model != m_break.model || !(std::fabs(time - m_break.lastAt) <= BreakMemorySeconds)) {
        const NavBrushState *state = live.brushes.Find(model);
        m_break = Break();
        m_break.model = model;
        m_break.health = state != nullptr ? state->health : 0.0f;
    }

    m_break.lastAt = time;
    m_break.from = m_points[obstacle - 1].point;
    m_break.to = m_points[obstacle].point;
}

void Route::WaitForSight(const RouteInput &input, NavLive &live, std::size_t obstacle, int model, float elapsed,
    RouteOutput &output) {
    const Vec3 &takeoff = m_points[obstacle - 1].point;
    const Vec3 &landing = m_points[obstacle].point;
    const Vec3 nearest = takeoff + (landing - takeoff) * std::clamp(Along(takeoff, landing, input.feet), 0.0f, 1.0f);
    if (!input.onGround || input.onLadder || Length2D(input.feet - nearest) > TakeoffDistance) {
        return;
    }

    TurnTo(model, obstacle, live, input.time);
    m_break.hidden += elapsed;
    if (m_break.hidden >= HiddenSeconds) {
        Close({ BrushArea, model }, input.time + FailureSeconds, true);
        Report(input, &live, { BrushArea, model });
        EndBreak(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TIME, m_break.seconds + m_break.hidden, output.event);
        Drop();
    }
}

void Route::BreakThrough(const NavGraph &graph, const RouteInput &input, const Bsp &map, NavLive &live,
    float elapsed, bool broke, RouteOutput &output) {
    const std::size_t obstacle = NextObstacle(&live);
    if (obstacle >= m_points.size()) {
        m_break.active = false;
        return;
    }

    if ((input.flags & BB_MOVEMENT_BREAKS) == 0) {
        // The bot may not or cannot break it any more: another way.
        for (const int model : m_points[obstacle].breaks) {
            if (model != 0) {
                Close({ BrushArea, model }, input.time + FailureSeconds, true);
            }
        }

        m_break = Break();
        Drop();
        return;
    }

    if ((input.flags & BB_MOVEMENT_BUSY) != 0) {
        m_break.active = false;
        return;
    }

    // The bot keeps to one brush until that is done with.
    const NavModels &models = m_points[obstacle].breaks;
    const bool goesOn =
        broke && m_break.model != 0 && std::find(models.begin(), models.end(), m_break.model) != models.end();
    m_break.active = m_break.active && goesOn;
    int model = goesOn ? m_break.model : 0;
    if (!m_break.active && !(goesOn && std::isinf(graph.BreakSeconds(model, &live.brushes)))) {
        Vec3 aim;
        const int begun = ModelToBegin(graph, input, map, live, obstacle, model, aim);
        if (begun == 0) {
            WaitForSight(input, live, obstacle, goesOn ? model : models[0], elapsed, output);
            return;
        }

        model = begun;
        TurnTo(model, obstacle, live, input.time);
        m_break.aim = aim;
        m_break.aimed = true;
    }

    m_break.active = true;
    TurnTo(model, obstacle, live, input.time);
    if (goesOn) {
        const bool teammate = (input.flags & BB_MOVEMENT_NO_SHOT) != 0;
        (teammate ? m_break.waited : m_break.seconds) += elapsed;
    }

    const NavKey key { BrushArea, model };
    const float limit = BreakPatience + BreakSlowness * m_break.health / SlashHealthPerSecond;
    if (m_break.seconds >= limit || std::isinf(graph.BreakSeconds(model, &live.brushes))) {
        Close(key, input.time + FailureSeconds, true);
        Report(input, &live, key);
        EndBreak(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TIME, m_break.seconds, output.event);
        Drop();
        return;
    }

    if (m_break.waited >= CrowdSeconds) {
        Close(key, input.time + CrowdDelaySeconds, false);
        EndBreak(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_WAITED, m_break.seconds + m_break.waited, output.event);
        Drop();
        return;
    }

    AimAndAttack(*graph.FindBreakable(model), input, map, output);
}

void Route::AimAndAttack(const Breakable &breakable, const RouteInput &input, const Bsp &map, RouteOutput &output) {
    const Vec3 &takeoff = m_break.from;
    const Vec3 &landing = m_break.to;
    const float pitch = input.pitch / DegreesPerRadian;
    const float yaw = input.yaw / DegreesPerRadian;
    const Vec3 view(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch));
    const float distance = Meets(map, breakable, input.eye, view);
    if (distance == Never) {
        // What the bot turns to may be hidden from where it is by now.
        Vec3 aim;
        if (FindAim(input, map, breakable, takeoff, landing, MaySearch(input.time), aim) != Never) {
            m_break.aim = aim;
        }
    }

    const Vec3 &aim = m_break.aim;
    output.breaking = true;
    output.steering = true;
    output.looks = true;
    output.look = aim;
    const Vec3 eyeThere(takeoff.x, takeoff.y, takeoff.z + input.eye.z - input.feet.z);
    output.knifeReaches = Length(aim - eyeThere) <= KnifeReach;

    // To the takeoff, and past it toward the breakable.
    const Vec3 ahead = Direction(Vec3(takeoff.x, takeoff.y, 0.0f), Vec3(landing.x, landing.y, 0.0f));
    const Vec3 offset(input.feet.x - takeoff.x, input.feet.y - takeoff.y, 0.0f);
    const float past = Dot(offset, ahead);
    const bool passed = Length2D(offset) <= PassTakeoffDistance
        || (past > 0.0f && Length2D(offset - ahead * past) <= PassTakeoffDistance);
    const bool stands = !input.knife && Length(aim - input.eye) <= BreakStandOff;
    output.moveYaw = YawTo(input.feet, passed ? landing : takeoff);
    output.moveSpeed = stands ? 0.0f : input.movement.maxSpeed;
    if (distance > (input.knife ? KnifeReach : std::numeric_limits<float>::max())) {
        return;
    }

    if (!m_break.attacked) {
        m_break.attacked = true;
        m_break.attackSince = input.time;
    }

    output.attack = std::fmod(input.time - m_break.attackSince, 2.0f * AttackSeconds) < AttackSeconds;
}

void Route::EndBreak(bb_route_event_kind kind, bb_route_cause cause, float seconds, bb_route_event &event) {
    event.kind = kind;
    event.move = BreakMove;
    event.cause = cause;
    event.from = ToBbVec3(m_break.from);
    event.to = ToBbVec3(m_break.to);
    event.seconds = seconds;
    event.at = ToBbVec3(m_feet);
    m_break = Break();
}

void Route::Steer(const NavGraph &graph, const RouteInput &input, const Bsp *map, NavLive *live,
    RouteOutput &output) {
    const NavMove move = m_points[m_next].move;
    const Vec3 &takeoff = m_points[m_next - 1].point;
    const Vec3 &landing = m_points[m_next].point;
    const bool turns = move == NavMove::Ladder && TakesTurns(input, live);
    if (m_special && turns && !KeepTurn(graph, input, *live)) {
        m_special = false;
        m_held = false;
        return;
    }

    // One that no longer takes ways, as while something else moves it, would run
    // past the takeoff without the jump. In the air it goes on.
    if (move == NavMove::Way && (input.flags & BB_MOVEMENT_WAYS) == 0
        && (!m_special || (input.onGround && !m_way.leftGround))) {
        m_special = false;
        m_plannedAt = std::min(m_plannedAt, input.time - ReplanSeconds);
        return;
    }

    // Nobody waits for a lift in a fight. One that no longer takes lifts, as with
    // hostages behind it, takes another way, unless it is on one.
    if (move == NavMove::Ride && !m_held) {
        const bool rides = live != nullptr && (input.flags & BB_MOVEMENT_RIDES) != 0;
        if (!rides) {
            m_plannedAt = std::min(m_plannedAt, input.time - ReplanSeconds);
        }

        if (!rides || (input.flags & BB_MOVEMENT_BUSY) != 0) {
            m_special = false;
            return;
        }
    }

    if (!m_special) {
        const bool atTakeoff = Length2D(input.feet - takeoff) <= TakeoffDistance
            && std::fabs(input.feet.z - takeoff.z) <= TakeoffHeight;
        if (!atTakeoff && !IsByLift(graph, m_points[m_next].key, input.feet, map)) {
            return;
        }

        // Nor does a hop from below its takeoff's floor, where the bot fell off that. It
        // may do so again.
        if (Leaps(move) && input.feet.z < takeoff.z - StepHeight) {
            Avoid(m_points[m_next].key, input.time);
            return;
        }

        // Nor does it line up in the air.
        const bool jumped = Leaps(move) && HasJumped(PlayerOf(input), input.movement);
        if (Leaps(move) && !input.onGround && !jumped) {
            return;
        }

        // No jump begins from a ladder.
        if (input.onLadder && !input.onGround && move != NavMove::Ladder && move != NavMove::Drop) {
            return;
        }

        // Nor a climb from behind a wall, where a bot that went past the takeoff
        // may be: a new way leads round it.
        if (move == NavMove::Ladder && !input.onLadder && Length2D(input.feet - takeoff) > ArriveDistance
            && IsWayFree(input.feet, input.feet, map) && !IsWayFree(input.feet, takeoff, map)) {
            m_plannedAt = std::min(m_plannedAt, input.time - ReplanSeconds);
            return;
        }

        if (move == NavMove::Gap && m_restsFor == m_points[m_next].key && input.time < m_restsUntil
            && input.staminaMs > 0.0f && input.onGround) {
            RestUnlessBusy(input, output);
            return;
        }

        // A jump that did not cross says nothing of the gap from the ground: it waits until it stands again.
        if (move == NavMove::Gap && m_missesInAir) {
            RestUnlessBusy(input, output);
            return;
        }

        // Nor over a gap that it would not cross from here, with any run-up there is room for.
        int frameBudget = GapUpdateFrames;
        if (move == NavMove::Gap && map != nullptr
            && !ChooseGap(*map, PlayerOf(input), input.movement, takeoff, landing, m_gap, m_gapProgress, frameBudget)) {
            if (!input.onGround) {
                m_missesInAir = true;
                RestUnlessBusy(input, output);
                return;
            }

            if (RestsForGap(input, *map, takeoff, landing, frameBudget)) {
                RestUnlessBusy(input, output);
                return;
            }

            Shut(graph, m_points[m_next].key, input.time, FailureSeconds, SameMoveDistance, true);
            m_plannedAt = std::min(m_plannedAt, input.time - ReplanSeconds);
            return;
        }

        Begin(input.time);
        if (move == NavMove::Ladder) {
            m_climbTo = InsideLedge(landing, map);
        }

        if (IsHop(move)) {
            PlaceHop(graph, input, map);

            // The bot jumped by itself as it came: that may do.
            if (jumped) {
                m_hopProgress.phase = HopPhase::Air;
                m_hopProgress.ducks = m_hop.ducks;
                m_flight.asked = true;
            }
        }

        // The bot may still be ducked where the takeoff's area lets it stand.
        m_creeps = move == NavMove::Drop
            && (CrouchOnly(graph, m_points[m_next].key.area)
                || CrouchOnly(graph, graph.AreaAt(input.feet, live != nullptr ? &live->brushes : nullptr)));
    }

    FollowAttempt();
    if (IsHop(move)) {
        TakeHop(graph, input, map, live, output);
        return;
    }

    if (move == NavMove::Gap && map != nullptr) {
        TakeGap(graph, input, *map, live, output);
        return;
    }

    if (move == NavMove::Way) {
        TakeWay(graph, input, live, output);
        return;
    }

    if (move == NavMove::Ride) {
        TakeRide(graph, input, map, live, output);
        return;
    }

    m_held = m_hasLive && move == NavMove::Ladder && (input.onLadder || (m_held && !input.onGround));
    m_leftGround = m_leftGround || !input.onGround || input.onLadder;
    if (move == NavMove::Ladder && input.onLadder) {
        m_climbed = true;
        m_goes = false;
        m_waited = 0.0f;
    }

    // Off a ladder to one side of its landing the bot plans again anyway. Its
    // foot is often so near that a player standing there still touches it.
    const float landingDistance = m_climbed ? StrayDistance : LandingDistance;
    // Drops too end beside ladders.
    const bool stands =
        input.onGround && (!input.onLadder || move == NavMove::Ladder || move == NavMove::Drop);
    const bool landed = stands && std::fabs(input.feet.z - landing.z) <= LandingHeight
        && Length2D(input.feet - landing) <= landingDistance;
    const bool teleported = move == NavMove::Teleport && std::fabs(input.feet.z - landing.z) <= FallDistance
        && Length2D(input.feet - landing) <= LandingDistance;
    if ((landed && (m_leftGround || move == NavMove::Ladder || landing.z <= takeoff.z)) || teleported) {
        if (move == NavMove::Ladder) {
            m_leaves = true;
            m_leavesSince = input.time;
            m_gotOffAt = input.feet;
            const NavLink *link = LinkOf(graph, m_points[m_next].key);
            m_gotOffLadder = link != nullptr ? link->record : -1;
        }

        if (m_turnsBack) {
            FailMove(graph, input, live, m_turnCause, output.event);
            return;
        }

        // Getting off a ladder is no move of a way: it began anywhere on it.
        if (!m_getsOff) {
            Pass(input, live, m_points[m_next].key);
        }

        EndMove(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME, input.time, output.event);
        m_next++;
        return;
    }

    const float limit = LimitSeconds(move, m_creeps, input.movement.maxSpeed);
    if (!turns || !Hangs(input) || m_turnsBack) {
        m_holds = false;
    } else {
        // One that cannot get there in time tries to get back before it lets go.
        const bool blocked = IsInTheWay(graph, input, *live);
        if (blocked || input.time - m_specialSince > limit) {
            TurnBack(input, map, m_holds ? BB_ROUTE_CAUSE_TURNED_BACK : BB_ROUTE_CAUSE_TIME);
        }
    }

    const float since = m_turnsBack ? m_turnedAt : m_specialSince;
    if (turns && Hangs(input) && m_turnsBack && input.time - since > limit) {
        JumpOff(graph, input, *live, output);
        return;
    }

    // A drop with that much time is over once the bot stands below its landing,
    // a climb not before it stands below both its ends: at the foot of a ladder
    // it goes up again.
    const float fallDistance = m_creeps ? LandingHeight : FallDistance;
    const bool startsLower = move == NavMove::Ladder || move == NavMove::Teleport;
    const float lowest = startsLower ? std::min(takeoff.z, landing.z) : landing.z;
    const bool fell = input.onGround && !input.onLadder && m_leftGround
        && (input.feet.z < lowest - fallDistance || IsCutOff(graph, input, map, lowest));
    const bool backOnGround = m_turnsBack && input.onGround && !input.onLadder;
    if (input.time - since > limit || fell || backOnGround) {
        // Failed: plan again from wherever the bot is now, another way.
        FailMove(graph, input, live, m_turnsBack ? m_turnCause : BB_ROUTE_CAUSE_TIME, output.event);
        return;
    }

    Vec3 direction(landing.x - takeoff.x, landing.y - takeoff.y, 0.0f);
    const float length = Length2D(direction);
    direction = length > 0.0f ? direction * (1.0f / length) : Vec3();
    output.steering = true;
    output.walks = false;
    output.moveYaw = YawTo(input.feet, landing);
    output.moveSpeed = input.movement.maxSpeed;
    const float past = Dot(Vec3(input.feet.x - takeoff.x, input.feet.y - takeoff.y, 0.0f), direction);
    switch (move) {
    case NavMove::Drop:
        // The ground under the feet changes at the edge, while the body is
        // still where standing does not fit.
        output.duck = CrouchOnly(graph, m_points[m_next].key.area);
        output.jump = HopsOffEdge(input, map)
            && takeoff.z - landing.z + input.movement.JumpHeight() <= input.movement.SafeFallHeight();
        if (input.onLadder && !input.onGround) {
            // Nobody falls past a ladder: down it instead.
            SlideDown(graph, input, landing, output);
            output.duck = false;
        }

        break;
    case NavMove::Gap:
        // Onto the line through the takeoff and straight across, jumping at
        // the takeoff, and ducking over a higher landing as the arc comes
        // down.
        if (length > 0.0f) {
            const Vec3 onLine = takeoff + direction * std::min(past + GapLineLead, 0.0f);
            output.moveYaw = past < 0.0f && Length2D(onLine - input.feet) > GapLead ? YawTo(input.feet, onLine)
                                                                                     : YawTo(Vec3(), direction);
        }

        output.jump = input.onGround && past >= -GapLead;
        output.duck = !input.onGround && input.velocity.z < 0.0f && landing.z > takeoff.z;
        break;
    case NavMove::Teleport: {
        // To its near side, and on into it.
        const NavLink *link = LinkOf(graph, m_points[m_next].key);
        const Vec3 middle = link != nullptr ? link->edgeA : takeoff;
        const bool there =
            Length2D(input.feet - takeoff) <= StandDistance || Along(takeoff, middle, input.feet) > 0.0f;
        output.moveYaw = YawTo(input.feet, there ? middle : takeoff);
        break;
    }
    case NavMove::Ladder:
        SteerClimb(graph, input, map, output);
        if (m_holds) {
            output.moveSpeed = 0.0f;
            output.jump = false;
        }

        break;
    default:
        break;
    }
}

void Route::ShareWays(const NavGraph &graph, const RouteInput &input, const Bsp *map, NavLive &live) {
    std::size_t next = m_next;
    if (next < m_points.size() && !Special(m_points[next].move)) {
        next++;
    }

    if (next >= m_points.size() || m_points[next].move != NavMove::Way) {
        return;
    }

    const NavKey key = m_points[next].key;
    const NavLink *link = LinkOf(graph, key);
    if (link == nullptr || Length2D(input.feet - link->from) > WayTurnDistance
        || live.ways.Take(input.entity, input.team, link->from, input.time)) {
        return;
    }

    // Where there is no other way worth it, it follows close behind.
    const bool knows = std::any_of(m_closures.begin(), m_closures.end(),
        [&key](const Closure &closure) { return closure.key == key; });
    if (!knows) {
        Close(key, input.time + WayTurnSeconds, false);
        Plan(graph, input, map, &live);
        Advance(graph, input, map, &live);
    }
}

void Route::PlaceHop(const NavGraph &graph, const RouteInput &input, const Bsp *map) {
    const Vec3 &takeoff = m_points[m_next - 1].point;
    const Vec3 &landing = m_points[m_next].point;
    const bool ducks = m_points[m_next].move == NavMove::CrouchJump;
    const NavLink *link = LinkOf(graph, m_points[m_next].key);
    const HopStart start = link != nullptr ? link->hopStart : HopStart::AtWall;
    if (!PlanHop(map, takeoff, landing, start, ducks, m_hop)) {
        PlanHop(map, takeoff, landing, HopStart::AtWall, ducks, m_hop);
    }

    if (map != nullptr && input.onGround) {
        ChooseStart(*map, PlayerOf(input), input.movement, m_hop);
        m_hopRun = m_hopProgress.tries + m_hopProgress.tooLow;
    }
}

void Route::TakeHop(const NavGraph &graph, const RouteInput &input, const Bsp *map, NavLive *live,
    RouteOutput &output) {
    const float elapsed = input.time - m_hopSeenAt;
    m_hopSeenAt = input.time;
    if (!(elapsed >= 0.0f && elapsed <= HopGapSeconds)) {
        // Something else moved the bot. In the air it may have jumped already.
        m_hopProgress = HopProgress();
        m_hopRun = NoHopRun;
        if (!input.onGround) {
            m_hopProgress.phase = HopPhase::Air;
            m_hopProgress.tries = 1;
            m_hopProgress.ducks = m_hop.ducks;
        }
    }

    // It lines up for each run from somewhere else.
    if (input.onGround && m_hopProgress.phase == HopPhase::LineUp
        && m_hopRun != m_hopProgress.tries + m_hopProgress.tooLow) {
        PlaceHop(graph, input, map);
    }

    HopSteps steps;
    HopOutcome outcome = HopOutcome::Failed;
    if (Hangs(input) && IsUp(m_hop, input.feet)) {
        // It caught a ladder beside the ledge, and goes on from there.
        outcome = HopOutcome::Landed;
    } else if (input.time - m_specialSince <= HopSeconds) {
        outcome = SteerHop(m_hop, PlayerOf(input), input.movement, std::clamp(elapsed, 0.0f, HopGapSeconds),
            HopTries, m_hopProgress, steps);
    }

    FollowSteps(graph, input, live, outcome, steps, output);
}

// Whether only tired legs keep the bot from crossing the gap ahead: then it rests until they are not.
bool Route::RestsForGap(const RouteInput &input, const Bsp &map, const Vec3 &takeoff, const Vec3 &landing,
    int &frameBudget) {
    if (!input.movement.stamina || input.staminaMs <= 0.0f || !input.onGround) {
        return false;
    }

    PlayerMoveState rested = PlayerOf(input);
    rested.staminaMs = 0.0f;
    rested.velocity = Vec3();
    if (!ChooseGap(map, rested, input.movement, takeoff, landing, m_gap, m_gapProgress, frameBudget)) {
        return false;
    }

    m_restsFor = m_points[m_next].key;
    m_restsUntil = input.time + input.staminaMs / MillisecondsPerSecond;
    return true;
}

// Comes to a stand, and stays there.
void Route::Rest(const RouteInput &input, RouteOutput &output) const {
    const float speed = Length2D(input.velocity);
    output.steering = true;
    output.walks = false;
    output.moveYaw = std::atan2(-input.velocity.y, -input.velocity.x) * DegreesPerRadian;
    output.moveSpeed = speed > RestBrakeAbove ? std::min(RestBrakeSpeed, input.movement.maxSpeed) : 0.0f;
}

// One in a fight moves as it likes meanwhile, and the gap stays open to it. Where it only follows the way,
// that leads it to the takeoff, not over the gap.
void Route::RestUnlessBusy(const RouteInput &input, RouteOutput &output) {
    m_staysOffGap = true;
    if ((input.flags & BB_MOVEMENT_BUSY) == 0) {
        Rest(input, output);
    }
}

void Route::TakeGap(const NavGraph &graph, const RouteInput &input, const Bsp &map, NavLive *live,
    RouteOutput &output) {
    const float elapsed = input.time - m_hopSeenAt;
    m_hopSeenAt = input.time;
    HopSteps steps;
    HopOutcome outcome = HopOutcome::Failed;
    // Something else moved the bot for a while: it crosses from where it is now, if it can.
    const bool known = elapsed >= 0.0f && elapsed <= HopGapSeconds;
    int frameBudget = GapUpdateFrames;
    const bool places = known
        || ChooseGap(map, PlayerOf(input), input.movement, m_points[m_next - 1].point, m_points[m_next].point, m_gap,
            m_gapProgress, frameBudget);
    if (places && input.time - m_specialSince <= GapSeconds) {
        outcome = SteerGap(
            m_gap, PlayerOf(input), input.movement, known ? elapsed : 0.0f, m_gapProgress, steps);
    }

    FollowSteps(graph, input, live, outcome, steps, output);
}

void Route::FollowSteps(const NavGraph &graph, const RouteInput &input, NavLive *live, HopOutcome outcome,
    const HopSteps &steps, RouteOutput &output) {
    if (outcome == HopOutcome::Failed) {
        FailMove(graph, input, live, BB_ROUTE_CAUSE_TIME, output.event);
        return;
    }

    if (outcome == HopOutcome::Landed) {
        Pass(input, live, m_points[m_next].key);
        EndMove(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME, input.time, output.event);
        m_next++;
        return;
    }

    output.steering = true;
    output.walks = false;
    output.moveYaw = steps.yaw;
    output.moveSpeed = steps.speed;
    output.jump = steps.jump;
    output.duck = steps.duck;
}

void Route::TakeWay(const NavGraph &graph, const RouteInput &input, NavLive *live, RouteOutput &output) {
    const NavKey key = m_points[m_next].key;
    const NavLink *link = LinkOf(graph, key);
    WaySteps steps;
    WayOutcome outcome = WayOutcome::Failed;
    if (!m_way.begun || !input.onGround || Length2D(input.feet - m_wayAt) > WayHeldDistance) {
        m_wayAt = input.feet;
        m_wayAtSince = input.time;
    }

    // Two that push each other away from the start would stay there: a bot goes
    // on from where it is. One that jumped too short gives up.
    const bool held = input.time - m_wayAtSince >= WayHeldSeconds;
    m_way.running = m_way.running || held;
    const bool stranded = held && m_way.leftGround;
    if (live != nullptr && link != nullptr && input.onGround && !m_way.leftGround) {
        live->ways.Take(input.entity, input.team, link->from, input.time);
    }

    if (link != nullptr && link->move == NavMove::Way && !stranded
        && input.time - m_specialSince <= WaySeconds) {
        outcome = SteerWay(graph.Ways()[static_cast<std::size_t>(link->record)], input.feet, input.velocity,
            input.onGround, input.movement.maxSpeed, m_way, steps);
    }

    if (outcome == WayOutcome::Failed) {
        FailMove(graph, input, live, BB_ROUTE_CAUSE_TIME, output.event);
        return;
    }

    if (outcome == WayOutcome::Landed) {
        Pass(input, live, key);
        EndMove(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME, input.time, output.event);
        m_next++;
        return;
    }

    output.steering = true;
    output.walks = false;
    output.moveYaw = steps.yaw;
    output.moveSpeed = steps.speed;
    output.jump = steps.jump;
    output.duck = steps.duck;
}

Route::RideView Route::ViewRide(const NavMover &mover, std::size_t stop, const NavBrushState &state,
    const RouteInput &input) {
    const NavStop &start = mover.stops[stop];
    RideView view;
    view.mover = &mover;
    view.stop = stop;
    view.offset = mover.Offset(state);
    view.speed = state.velocity.z;
    view.rests = NavMover::Rests(state);
    view.atStart = mover.IsAt(stop, state);
    view.atEnd = mover.IsAt(1 - stop, state);
    view.at = view.atStart ? stop : (view.atEnd ? 1 - stop : MoverUse::None);
    view.over = mover.IsOver(input.feet, -HullHalfWidth);
    const float floorZ = start.floorZ + view.offset - start.offset;
    view.floorZ = floorZ;
    // Off the ground a player is still on it.
    const bool on = IsOnMover(mover, floorZ, input.feet, m_ride.on ? BodyHeight : StepHeight);
    if (on && !m_ride.on) {
        m_ride.onSince = input.time;
    }

    m_ride.on = on;
    m_ride.rode = m_ride.rode || on;
    view.inside = on && mover.IsOver(input.feet, RideMargin);
    view.lowest = std::min(floorZ, m_points[m_next - 1].point.z);
    if (!view.rests) {
        m_ride.restsSince = input.time;
        m_ride.pressed = false;
        m_ride.full = false;
    }

    const bool stranded = view.rests && !view.atStart && !view.atEnd;
    if (stranded && !m_ride.stranded) {
        m_ride.strandedSince = input.time;
    }

    m_ride.stranded = stranded;
    return view;
}

bool Route::StandAt(const Vec3 &place, bool mayStand, const RouteInput &input, RouteOutput &output) {
    const auto restart = [this, &place, &input] {
        m_ride.place = place;
        m_ride.settled = false;
        m_ride.slowSince = input.time;
    };
    if (Length2D(place - m_ride.place) > 1.0f
        || (m_ride.settled && Length2D(input.feet - m_ride.settledAt) > StandStray)) {
        restart();
    }

    m_ride.settled = m_ride.settled && mayStand;

    if (Length2D(input.velocity) >= StandSpeed) {
        m_ride.slowSince = input.time;
    }

    const bool there = Length2D(input.feet - place) <= (m_ride.on ? RideDistance : StandDistance);
    if (!m_ride.settled && mayStand && (there || input.time - m_ride.slowSince >= StandSeconds)) {
        m_ride.settled = true;
        m_ride.settledSince = input.time;
        m_ride.settledAt = input.feet;
    }

    // It slows down in time, so it does not glide past the place.
    const Vec3 way = place - input.feet - input.velocity * BrakeSeconds;
    output.moveYaw = YawTo(Vec3(), way);
    output.moveSpeed =
        m_ride.settled ? 0.0f : std::min(Length2D(way) * StandSlowdown, input.movement.maxSpeed);
    return m_ride.settled;
}

void Route::WaitForMover(const RideView &view, const RouteInput &input, NavLive &live, RouteOutput &output) {
    const NavMover &mover = *view.mover;
    const NavStop &start = mover.stops[view.stop];
    const std::size_t place = live.lifts.WaitAt(input.entity, mover);
    const Vec3 &wait = place != MoverUse::None ? start.waits[place] : m_points[m_next - 1].point;
    const bool stands = StandAt(wait, !view.over, input, output);
    // Where it found somebody in its way it may be in another's.
    if (stands && Length2D(input.feet - wait) > StandDistance && input.time - m_ride.settledSince >= RetrySeconds) {
        live.lifts.WaitElsewhere(input.entity);
        m_ride.settled = false;
        m_ride.slowSince = input.time;
    }

    const float left = start.offset - view.offset;
    const bool comes = !view.rests && (left > 0.0f) == (view.speed > 0.0f)
        && std::fabs(left) <= std::fabs(view.speed) * WatchSeconds;
    if (stands && (comes || input.time - m_ride.settledSince < WatchSeconds)) {
        output.looks = true;
        output.look = (mover.mins + mover.maxs) * 0.5f;
        output.look.z = input.eye.z;
    }
}

void Route::PressButton(const RideView &view, const RouteInput &input, const Bsp *map, NavLive &live,
    RouteOutput &output) {
    const Vec3 &takeoff = m_points[m_next - 1].point;
    const NavButton &button = view.mover->stops[view.stop].button;
    const bool clear = live.lifts.IsClear(*view.mover, view.floorZ, view.at, input.entity, input.team, input.time);
    const float calls = input.time - live.lifts.CallsSince(input.entity);
    // One that teammates can take where it is comes by itself.
    const bool comes = !view.atStart && live.lifts.OthersCome(input.entity)
        && input.time - m_ride.restsSince <= YieldSeconds && calls <= YieldSeconds;
    const bool holds = comes || (view.atStart && live.lifts.OthersBoard(input.entity) && calls <= HoldLiftSeconds);
    // Others get off first, and on where it would stand in their way.
    if (view.atStart && !m_ride.on && !view.over && (!clear || (holds && view.mover->stops[view.stop].busyButton))) {
        if (!clear) {
            live.lifts.HoldCall(input.entity, input.time);
        }

        WaitForMover(view, input, live, output);
        return;
    }

    bool passes = false;
    if (m_ride.on) {
        const Vec3 inside = view.mover->Inside(takeoff);
        RunAlong(Through(input.feet, inside, takeoff), inside, takeoff, input, output);
    } else if (view.over || (Length2D(input.feet - takeoff) > GateDistance
                   && !IsWayFree(input.feet, button.feet, map))) {
        RunTo(takeoff, input, output);
    } else {
        StandAt(button.feet, false, input, output);
        // Somebody stands there.
        const bool held = input.time - m_ride.slowSince >= StandSeconds
            && Length2D(input.feet - button.feet) > StandDistance;
        output.moveSpeed = held ? 0.0f : output.moveSpeed;
        passes = held;
    }

    output.looks = true;
    output.look = button.point;
    if (!clear) {
        live.lifts.HoldCall(input.entity, input.time);
    }

    const bool late = clear && calls > (view.atStart ? HoldLiftSeconds : YieldSeconds) + CallSeconds;
    if (!((passes || late) && live.lifts.PassCall(input.entity)) && late) {
        // There is nobody else: it tries again.
        live.lifts.HoldCall(input.entity, input.time);
        m_ride.slowSince = input.time;
    }

    // The middle of a standing player.
    const Vec3 origin = input.feet + Vec3(0.0f, 0.0f, StandingHalfHeight);
    const auto within = [](float value, float low, float high) { return std::max(low, std::min(value, high)); };
    const Vec3 nearest(within(origin.x, button.mins.x, button.maxs.x), within(origin.y, button.mins.y, button.maxs.y),
        within(origin.z, button.mins.z, button.maxs.z));
    const float pitch = input.pitch / DegreesPerRadian;
    const float yaw = input.yaw / DegreesPerRadian;
    const Vec3 seen(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch));
    const bool aims = Dot(seen, Direction(input.eye, button.point)) >= std::cos(UseDegrees / DegreesPerRadian);
    if (!aims || !clear || holds || m_ride.on || view.over || Length(nearest - origin) > UseDistance) {
        return;
    }

    output.use = true;
    m_ride.pressed = true;
    m_ride.pressedAt = input.time;
    live.lifts.Press(view.mover->model, input.time, button.delay);
}

void Route::RideMoving(const RideView &view, const RouteInput &input, NavLive &live, RouteOutput &output) {
    live.lifts.Goes(input.entity, Never, input.time);
    if (!m_ride.on) {
        live.lifts.GiveUpSpot(input.entity);
        m_ride.missed = m_ride.missed || live.lifts.OthersRide(input.entity, *view.mover, view.floorZ);
    }

    if (view.inside) {
        return;
    }

    if (m_ride.on) {
        // Off its edge at once.
        RunTo(view.mover->Inside(input.feet), input, output);
        return;
    }

    if (view.over) {
        RunTo(m_points[m_next - 1].point, input, output);
        return;
    }

    WaitForMover(view, input, live, output);
}

void Route::RideAtRest(const RideView &view, const RouteInput &input, const Bsp *map, NavLive &live,
    RouteOutput &output) {
    const NavMover &mover = *view.mover;
    const NavButton &button = mover.stops[view.stop].button;
    const Vec3 takeoff = NearestGate(mover, view.stop, m_points[m_next - 1].point, input.feet);
    if (m_ride.on && !view.atStart) {
        // Stuck between its stops it is not left.
        if (view.atEnd) {
            GetOff(view, input, live, output);
        }

        return;
    }

    MoverUse &lifts = live.lifts;
    const float startsIn = lifts.StartsIn(mover.model, input.time);
    const bool called = !std::isinf(startsIn);
    const float pressSeconds = std::max({ LeastPressSeconds, button.wait, button.delay + PressSlack });
    if (!called && !(std::fabs(input.time - m_ride.pressedAt) < pressSeconds)) {
        // The others get on in the meantime, if it is there.
        if (lifts.Calls(input.entity, m_ride.on, button.feet, input.time)) {
            m_ride.full = false;
            lifts.Goes(input.entity, Never, input.time);
            lifts.GiveUpSpot(input.entity);
            PressButton(view, input, map, live, output);
            return;
        }
    }

    const std::size_t spot = m_ride.full ? MoverUse::None
                                         : lifts.StandOn(input.entity, mover, view.floorZ, !called, input.time);
    const Vec3 inside = mover.Inside(takeoff);
    if (m_ride.on && !m_ride.full) {
        const Vec3 &place = spot != MoverUse::None ? mover.spots[spot] : mover.ride;
        const bool stands = StandAt(place, view.inside, input, output);
        lifts.Goes(input.entity, stands ? Never : (view.inside ? 0.0f : Length2D(inside - input.feet)), input.time);
        const bool held = input.time - std::max(m_ride.onSince, m_ride.slowSince) >= StandSeconds;
        // Half on it one that will not make it gets off again.
        const Vec3 edge = mover.Inside(input.feet);
        const float pace = Dot(input.velocity, Direction(input.feet, edge));
        const bool late = startsIn < LastSeconds && Length2D(edge - input.feet) > startsIn * pace;
        m_ride.full = !view.inside && (held || late || input.time - m_ride.onSince > BoardSeconds);
        return;
    }

    const Vec3 &next = Through(input.feet, takeoff, inside);
    const bool first = Length2D(next - takeoff) == 0.0f;
    const float left = Length2D(next - input.feet) + (first ? Length2D(inside - takeoff) : 0.0f);
    const Vec3 place(inside.x, inside.y, mover.stops[view.stop].floorZ);
    const float spare = m_ride.pressed ? 0.0f : BoardSpareSeconds;
    // Near its start one that is held up gets off its edge again.
    const float pace = startsIn < LastSeconds ? Dot(input.velocity, Direction(input.feet, next)) : BoardSpeed;
    const bool inTime = left <= (startsIn - spare) * pace;
    const bool free = view.over || !lifts.OthersLeave(input.entity, mover, view.floorZ);
    if (view.atStart && inTime && free && spot != MoverUse::None && input.time >= m_ride.waitsUntil
        && lifts.HasRoom(input.entity, input.team, place, input.time)) {
        // One after the other.
        const bool goes = lifts.Goes(input.entity, left, input.time);
        if (!goes || !m_ride.boards || Length2D(input.velocity) >= StandSpeed) {
            m_ride.slowSince = input.time;
        }

        m_ride.boards = true;
        if (goes) {
            RunAlong(next, takeoff, inside, input, output);
        }

        // Who is in its way may want to go where it is.
        if (input.time - m_ride.slowSince >= StandSeconds) {
            m_ride.waitsUntil = input.time + RetrySeconds;
        }

        return;
    }

    m_ride.boards = false;

    lifts.Goes(input.entity, Never, input.time);
    if (view.over) {
        RunAlong(m_ride.on ? Through(input.feet, inside, takeoff) : takeoff, inside, takeoff, input, output);
        return;
    }

    lifts.GiveUpSpot(input.entity);
    WaitForMover(view, input, live, output);
}

void Route::GetOff(const RideView &view, const RouteInput &input, NavLive &live, RouteOutput &output) {
    const Vec3 landing = NearestGate(*view.mover, 1 - view.stop, m_points[m_next].point, input.feet);
    const Vec3 inside = view.mover->Inside(landing);
    const Vec3 &next = m_ride.on ? Through(input.feet, inside, landing) : landing;
    const float beyond = Length2D(next - landing) > 0.0f ? Length2D(landing - inside) : 0.0f;
    if (live.lifts.Goes(input.entity, Length2D(next - input.feet) + beyond, input.time)) {
        RunAlong(next, inside, landing, input, output);
    }
}

bool Route::IsRideOver(const RideView &view, const RouteInput &input) {
    const NavMover &mover = *view.mover;
    const float delay = mover.stops[view.stop].button.delay;
    const float pressSeconds =
        std::max({ LeastPressSeconds, mover.stops[view.stop].button.wait, delay + PressSlack });
    if (m_ride.pressed && !(std::fabs(input.time - m_ride.pressedAt) < pressSeconds)) {
        m_ride.pressed = false;
        m_ride.failedPresses++;
    }

    // Who got onto it late still gets there and off.
    const float trip = m_ride.rode ? mover.travelSeconds + GetOffSeconds : 0.0f;
    // Once it waits until the lift is back from a trip it was too full for.
    const float trips = m_ride.missed ? 4.0f : 2.0f;
    const float limit = RidePatience + trips * (mover.travelSeconds + delay) + mover.travelSeconds + trip;
    return m_ride.seconds > limit || m_ride.failedPresses >= MaxFailedPresses
        || input.feet.z < view.lowest - FallDistance
        || (m_ride.on && m_ride.stranded && input.time - m_ride.strandedSince >= StrandedSeconds);
}

void Route::TakeRide(const NavGraph &graph, const RouteInput &input, const Bsp *map, NavLive *live,
    RouteOutput &output) {
    const NavLink *link = LinkOf(graph, m_points[m_next].key);
    if (live == nullptr || link == nullptr || link->move != NavMove::Ride) {
        Drop();
        return;
    }

    const NavMover &mover = graph.Movers()[static_cast<std::size_t>(link->record)];
    const NavKey key { BrushArea, mover.model };
    if (m_ride.model != mover.model || !(std::fabs(input.time - m_ride.lastAt) <= RideMemorySeconds)) {
        m_ride = Ride();
        m_ride.model = mover.model;
    } else {
        m_ride.seconds += std::clamp(input.time - m_ride.lastAt, 0.0f, LostSeconds);
    }

    m_ride.lastAt = input.time;
    live->lifts.Come(input.entity, input.team, mover.model, link->stop, input.feet, Length2D(input.velocity),
        input.time);
    const NavBrushState *state = live->brushes.Find(mover.model);
    const bool lost = state == nullptr || state->gone;
    const RideView view = ViewRide(mover, link->stop, lost ? NavBrushState() : *state, input);
    m_ride.on = m_ride.on && !lost;
    m_held = m_ride.on || (m_ride.rode && view.over && !lost);
    // One about to leave is not left any more.
    const bool leaves = m_ride.on && view.rests && !std::isinf(live->lifts.StartsIn(mover.model, input.time));
    const bool mayLeave = lost || (view.rests && !leaves) || !m_ride.on;
    const Vec3 &landing = m_points[m_next].point;
    const bool atLanding = m_ride.rode && !m_ride.on && std::fabs(input.feet.z - landing.z) <= LandingHeight;
    if (m_ride.failed) {
        // Reported already: on until it stops, and then another way.
        if (mayLeave || input.time - m_ride.failedAt > mover.travelSeconds + LeastPressSeconds) {
            m_ride = Ride();
            Drop();
            return;
        }
    } else if (atLanding && !view.over && input.onGround && Length2D(input.feet - landing) <= LandingDistance) {
        Pass(input, live, key);
        m_ride = Ride();
        EndMove(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME, input.time, output.event);
        m_next++;
        return;
    } else if (lost || IsRideOver(view, input)) {
        Close(key, input.time + RideFailureSeconds, true);
        Report(input, live, key);
        if (mayLeave) {
            m_ride = Ride();
            EndMove(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TIME, input.time, output.event);
            Drop();
            return;
        }

        TellMove(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TIME, input.time, output.event);
        m_ride.failed = true;
        m_ride.failedAt = input.time;
    }

    // While it rests one that fights does as it likes.
    if ((input.flags & BB_MOVEMENT_BUSY) != 0 && view.rests) {
        return;
    }

    output.rides = true;
    output.steering = true;
    output.walks = false;
    output.moveYaw = YawTo(input.feet, landing);
    output.moveSpeed = 0.0f;
    if (atLanding) {
        GetOff(view, input, *live, output);
    } else if (view.rests) {
        RideAtRest(view, input, map, *live, output);
    } else {
        RideMoving(view, input, *live, output);
    }
}

void Route::GetOffLadder(const NavGraph &graph, const RouteInput &input, const Bsp *map) {
    if (m_special || !input.onLadder || input.onGround) {
        m_hangs = false;
        return;
    }

    if (!m_hangs) {
        m_hangs = true;
        m_wandersSince = input.time;
        m_hangsSince = input.time;
        m_hangsAt = input.feet.z;
    }

    // One that gets on by itself is left alone.
    if (std::fabs(input.feet.z - m_hangsAt) > HangHeight) {
        m_hangsSince = input.time;
        m_hangsAt = input.feet.z;
    }

    if (input.time - m_hangsSince < HangSeconds && input.time - m_wandersSince < WanderSeconds) {
        return;
    }

    m_hangs = false;
    const NavLink *nearest = nullptr;
    NavKey key;
    for (std::size_t area = 0; area < graph.Areas().size(); area++) {
        const std::vector<NavLink> &links = graph.Areas()[area].links;
        for (std::size_t index = 0; index < links.size(); index++) {
            const NavLink &link = links[index];
            const NavKey candidate { static_cast<int>(area), static_cast<int>(index) };
            if (link.move != NavMove::Ladder
                || !Touches(graph.Ladders()[static_cast<std::size_t>(link.record)], input.feet)
                || IsClosed(candidate, input.time)) {
                continue;
            }

            const float height = std::fabs(link.to.z - input.feet.z);
            if (nearest == nullptr || height < std::fabs(nearest->to.z - input.feet.z)) {
                nearest = &link;
                key = candidate;
            }
        }
    }

    if (nearest == nullptr) {
        return;
    }

    Drop();
    m_points.push_back({ nearest->from, NavMove::Walk, NavKey(), {} });
    m_points.push_back({ nearest->to, NavMove::Ladder, key, {} });
    m_next = 1;
    m_getsOff = true;
    Begin(input.time);
    m_climbTo = InsideLedge(m_climbTo, map);
}

const LadderShape *Route::LadderAhead(const NavGraph &graph) const {
    const NavLink *link = LinkOf(graph, m_points[m_next].key);
    if (link == nullptr || link->move != NavMove::Ladder || link->record < 0
        || static_cast<std::size_t>(link->record) >= graph.Ladders().size()) {
        return nullptr;
    }

    return &graph.Ladders()[static_cast<std::size_t>(link->record)];
}

bool Route::IsCutOff(const NavGraph &graph, const RouteInput &input, const Bsp *map, float lowest) const {
    const LadderShape *ladder = m_climbed ? LadderAhead(graph) : nullptr;
    if (ladder == nullptr || input.feet.z >= lowest - LandingHeight) {
        return false;
    }

    const Climb climb = FaceLadder(*ladder, m_points[m_next - 1].point, m_points[m_next].point);
    return !IsWayFree(input.feet, climb.middle + climb.out * (climb.halfDepth + OverEdge), map);
}

void Route::SteerClimb(const NavGraph &graph, const RouteInput &input, const Bsp *map, RouteOutput &output) {
    const LadderShape *shape = LadderAhead(graph);
    if (shape == nullptr) {
        return;
    }

    const Vec3 &takeoff = m_points[m_next - 1].point;
    const Vec3 &landing = m_climbTo;
    const LadderShape &ladder = *shape;
    const NavKey &key = m_points[m_next].key;
    const bool lowLanding = CrouchOnly(graph, m_turnsBack ? key.area : TargetOf(graph, key));
    const Climb climb = FaceLadder(ladder, takeoff, landing);
    const bool hangs = input.onLadder && !input.onGround;
    const float above = input.feet.z - landing.z;
    const float along = Dot(landing - input.feet, climb.across);
    const float outward = Dot(landing - input.feet, climb.out);
    const float bottom = landing.z - LandingHeight;
    const bool inFront = Dot(input.feet - climb.middle, climb.out) > 0.0f;
    // At its landing it lowers itself onto the floor, or moves along the face
    // to where there is one. Nothing but a jump gets it away from the face, and
    // that begins higher by what it falls on the way.
    const bool nearLanding = hangs && std::fabs(above) <= StandingHalfHeight;
    const bool lowers = nearLanding && HasFloor(input.feet, bottom, map);
    const bool slides = nearLanding && !lowers && HasFloor(input.feet + climb.across * along, bottom, map);
    const bool jumps = nearLanding && !lowers && !slides && outward > std::fabs(along) * JumpSlope;
    const float flight = jumps ? std::min(outward / LadderJumpSpeed, MostFlightSeconds) : 0.0f;
    const float lead = 0.5f * input.movement.gravity * flight * flight;
    // On the way down onto a floor it need not stay above that of its landing.
    const float lowestDown = lowers ? -LandingHeight : (input.onGround ? -LevelUp : 0.0f);
    // One that only gets off is not to rise again when it is down there.
    const float lowestUp = m_getsOff && lowers ? -LevelUp : LevelUp;
    const float lowest = lead + (climb.up ? lowestUp : lowestDown);
    // Ducking lifts the feet by half a body, which may be above the way into a
    // low place.
    const bool level = above >= lowest && ((climb.up && !(m_climbDucks && lowLanding)) || above <= lead + LevelDown);
    // It may have gone down through a hatch beside its landing.
    const bool rises = above < lowest;
    // Where the forward key alone would move a bot that looked there. On the
    // ladder it looks elsewhere, and presses what comes nearest to that.
    const Vec3 face = IsBeforeLean(ladder, climb, MiddleOf(input)) ? climb.out : FaceOf(ladder, MiddleOf(input));
    Vec3 wanted;
    const auto head = [&output, &input, &face, &wanted](const Vec3 &direction, float pitch) {
        output.moveYaw = YawTo(Vec3(), direction);
        wanted = LadderVelocity(ViewAlong(pitch, output.moveYaw), face, input.onGround);
    };
    const auto toward = [&head, &input](const Vec3 &place) {
        head(place - input.feet, 0.0f);
    };
    // The same in the air, stopping there.
    const auto glide = [&](const Vec3 &place, float pitch) {
        const Vec3 way = place - input.feet - input.velocity * AirBrakeSeconds;
        head(way, pitch);
        output.moveSpeed = Length2D(way) < 1.0f ? 0.0f : output.moveSpeed;
    };
    // How far along the face the climb's line is.
    const auto asideOf = [&] {
        return m_climbLine != NoClimbLine ? m_climbLine - Dot(input.feet - climb.middle, climb.across) : 0.0f;
    };
    // It looks the same way when it has to turn back: people press back then.
    if (!m_looksOn && input.onLadder) {
        m_looksOn = true;
        m_looksUp = climb.up;
    }

    float lookYaw = YawTo(Vec3(), climb.out * ((m_looksOn ? m_looksUp : climb.up) ? -1.0f : 1.0f));
    // Up or down, drifting sideways to that line: hatches are not always in the
    // ladder's middle.
    const auto climbOn = [&](bool up, float aside) {
        const Vec3 onward = climb.out * (up ? -GapLineLead : GapLineLead) + climb.across * aside;
        head(onward, up ? -LadderPitch : LadderPitch);
        // As fast as it may to the line, by a key to the side while it is far off,
        // and by where it looks for the rest.
        const bool onClimbFace = Dot(face, climb.out) > 0.0f;
        if (hangs && onClimbFace) {
            const float step = LadderKeySpeed * StepsToLine * std::max(m_sinceUpdate, LeastLineSeconds);
            wanted = climb.across * std::clamp(aside / step, -1.0f, 1.0f);
            lookYaw = YawTo(Vec3(), up == m_looksUp ? onward : onward * -1.0f);
        } else if (hangs && face.z == 0.0f) {
            // Round a corner of the ladder, going on along the face it is on.
            lookYaw = YawTo(Vec3(), m_looksUp ? face * -1.0f : face);
        }

        if (hangs && face.z == 0.0f) {
            wanted.z = up ? 1.0f + LadderShare : -1.0f - LadderShare;
        }
    };
    const auto before = [&climb](float distance) {
        return climb.middle + climb.out * (climb.halfDepth + distance);
    };
    // At the foot. A ladder that leans away is touched only some way inside its box: one
    // that has come to its place before the box and touches nothing goes on into the face.
    // Turned back to that place it would touch the ladder with its keys away from it, which
    // throws a player off, again and again.
    // Only before such a ladder: from behind one the face is the other way.
    const auto mount = [&] {
        const Vec3 place = before(MountInset);
        const bool isBeforeFace = ladder.lean > 0.0f && inFront
            && std::fabs(Dot(input.feet - climb.middle, climb.across)) <= climb.halfWidth;
        if (isBeforeFace && Dot(input.feet - place, climb.out) <= LineReached) {
            head(climb.out * -1.0f, 0.0f);
        } else {
            toward(place);
        }
    };
    // Before the ladder, not over its top.
    const bool below = inFront && input.feet.z < climb.top - LadderFloorGap;
    // On a floor the ladder leads through, and the way down is a hatch in it.
    const bool onTheWay = !climb.up && below && input.onLadder && input.onGround && above > LandingHeight;
    if (!hangs && !onTheWay) {
        m_climbLine = NoClimbLine;
    } else if (m_climbLine == NoClimbLine) {
        m_climbLine = FindClimbLine(climb, input.feet, landing, map);
    }

    // Off the ladder and not down yet.
    const bool flies = m_climbed && !input.onGround && !input.onLadder;
    m_jumpedOff = m_jumpedOff && flies;
    // Over the edge with the ladder still to catch, on the way down.
    const bool falls = !climb.up && inFront && !m_jumpedOff && !input.onGround && !input.onLadder && above > LevelDown
        && input.feet.z > ladder.mins.z - StandingHalfHeight;
    // A ducked climber is slow, and never gets off the ground at the foot. One
    // that got to its landing ducked stands up there, not before: its feet would
    // sink, back onto the ladder. Nor does it while the landing is near, as
    // ducking has just lifted its feet above that.
    if (hangs && !level) {
        m_climbDucks = (m_climbDucks && nearLanding && lowLanding) || (rises && NeedsDuck(input, map));
    } else if (hangs || flies) {
        m_climbDucks = m_climbDucks || lowLanding;
    } else {
        m_climbDucks = false;
    }

    output.duck = m_climbDucks;
    if (hangs && !m_getsOff && !climb.up && !inFront && input.feet.z > climb.top - LadderFloorGap) {
        // Up and over the top to the side it climbs down on.
        toward(before(OverEdge));
    } else if (hangs && climb.up && nearLanding && face.z > 0.0f) {
        // It sank onto the ladder's top, where no key moves it: a jump from there goes
        // straight up, and on over the top.
        head(climb.out * -1.0f, 0.0f);
        output.jump = true;
    } else if (hangs && !level) {
        climbOn(rises, asideOf());
    } else if (hangs) {
        if (lowers) {
            climbOn(false, 0.0f);
        } else if (slides) {
            head(climb.across * along, 0.0f);
        } else if (jumps) {
            toward(landing);
            output.jump = true;
            m_jumpedOff = true;
        } else if (climb.up && outward < -BehindDistance) {
            // Over the top to a landing behind the ladder.
            climbOn(true, asideOf());
        } else if (nearLanding && std::fabs(along) > LineReached) {
            // Off its side.
            head(climb.across * along, 0.0f);
        } else {
            climbOn(false, asideOf());
        }
    } else if (onTheWay && std::fabs(asideOf()) > LineReached) {
        head(climb.across * asideOf(), 0.0f);
    } else if (falls && !m_climbed && HasFloor(input.feet, takeoff.z - StepHeight, map)) {
        // It hopped, and is not over the edge yet.
        toward(before(OverEdge));
    } else if (falls) {
        // Into the ladder, looking down at it already: with a level view the
        // first touch would throw the bot up.
        const float aside =
            std::clamp(Dot(input.feet - climb.middle, climb.across), -climb.halfWidth, climb.halfWidth);
        glide(before(MountInset) + climb.across * aside, LadderPitch);
    } else if (flies) {
        glide(landing, 0.0f);
    } else if (level) {
        toward(landing);
    } else if (!m_climbed && !input.onLadder && input.time - m_specialSince < TakeoffSeconds
        && IsWayFree(input.feet, input.feet, map) && !IsWayFree(input.feet, before(OverEdge), map)) {
        // Not round a corner, but by way of the takeoff. Where it can only duck
        // nothing is known of the way.
        toward(takeoff);
        output.moveSpeed = std::min(output.moveSpeed,
            std::max(LeastTakeoffSpeed, Length2D(takeoff - input.feet) * TakeoffSlowdown));
    } else if (climb.up || (rises && input.onGround)) {
        if (input.onLadder) {
            // Straight at the side it touches: only the full speed gets it off
            // the ground.
            head(SideOf(ladder, input.feet) * -1.0f, -LadderPitch);
        } else {
            mount();
        }
    } else if (below) {
        mount();
    } else {
        const Vec3 edge = before(OverEdge);
        toward(edge);
        // Where it can only duck it is slow enough.
        if (Length2D(input.velocity) >= HeldSpeed && IsWayFree(input.feet, input.feet, map)) {
            output.moveSpeed = std::min(output.moveSpeed,
                std::max(LeastEdgeSpeed, std::fabs(Dot(edge - input.feet, climb.out)) * EdgeSlowdown));
        }

        // With no ground under its middle it does not get away from the face.
        output.jump = inFront && input.onLadder && input.onGround && IsOverEdge(input.feet, map);
        output.jump = output.jump || HopsOffEdge(input, map);
    }

    if (!input.onLadder && !falls) {
        return;
    }

    const bool looksUp = m_looksOn ? m_looksUp : climb.up;
    const float lookPitch = std::fabs(above) <= LookOffHeight ? 0.0f : (looksUp ? LookUpPitch : LookDownPitch);
    LookOnLadder(input, output, lookPitch, lookYaw);

    // Where it has come to touch the ladder the next command moves it by its keys.
    if (input.onLadder || Touches(ladder, input.feet, 0.0f)) {
        output.moveYaw = KeysAlong(wanted, output.pitch, output.yaw, face, input.onGround, m_ladderKeys);
    }
}

void Route::SlideDown(const NavGraph &graph, const RouteInput &input, const Vec3 &landing, RouteOutput &output) {
    const LadderShape *ladder = LadderAt(graph, input.feet);
    const Vec3 face = ladder != nullptr ? FaceOf(*ladder, MiddleOf(input)) : Vec3();
    const bool knowsFace = ladder != nullptr && face.z == 0.0f && Length2D(face) > 0.0f;
    // One way for the whole slide: the landing lies nearly below, now on this side
    // and now on that.
    if (!m_looksOn) {
        m_looksOn = true;
        m_looksUp = false;
        m_slideYaw = knowsFace ? YawTo(Vec3(), face) : output.moveYaw;
    }

    LookOnLadder(input, output, LookDownPitch, m_slideYaw);
    if (!knowsFace) {
        output.moveYaw = m_slideYaw;
        return;
    }

    const Vec3 across(-face.y, face.x, 0.0f);
    const float step = LadderKeySpeed * StepsToLine * std::max(m_sinceUpdate, LeastLineSeconds);
    Vec3 wanted = across * std::clamp(Dot(landing - input.feet, across) / step, -1.0f, 1.0f);
    wanted.z = -1.0f - LadderShare;
    output.moveYaw = KeysAlong(wanted, output.pitch, output.yaw, face, input.onGround, m_ladderKeys);
}

bool Route::HopsOffEdge(const RouteInput &input, const Bsp *map) const {
    // The key has to be let go between two jumps.
    return input.ducked && input.onGround && !m_askedJump && Length2D(input.velocity) < HeldSpeed
        && IsOverEdge(input.feet, map);
}

void Route::LookOnLadder(const RouteInput &input, RouteOutput &output, float pitch, float yaw) const {
    // Looking half down at the face, or half up away from it, no key moves a player
    // up or down: it turns round with a level view. A little more than a quarter
    // turn, which a view along the face would cross to and fro.
    constexpr float HalfRound = 100.0f;
    const bool turnsRound = std::fabs(WrapDegrees(yaw - input.yaw)) > HalfRound;
    output.aims = true;
    output.pitch = EaseToward(input.pitch, turnsRound ? 0.0f : pitch, MostPitchRate, m_sinceUpdate);
    output.yaw = WrapDegrees(EaseToward(input.yaw, yaw, MostYawRate, m_sinceUpdate));
}

bool Route::LeadsOver(const NavGraph &graph, int ladder) const {
    return std::any_of(m_path.begin(), m_path.end(), [&graph, ladder](const NavStep &step) {
        const NavLink *link = LinkOf(graph, step.key);
        return step.move == NavMove::Ladder && link != nullptr && link->record == ladder;
    });
}

std::size_t Route::ClimbAhead(const NavLive *live) {
    for (std::size_t index = std::max<std::size_t>(m_next, 1); index < m_points.size(); index++) {
        if (IsObstacle(m_points[index], live)) {
            break;
        }

        if (Special(m_points[index].move)) {
            return m_points[index].move == NavMove::Ladder ? index : m_points.size();
        }
    }

    return m_points.size();
}

LadderReply Route::AskForTurn(const NavLink &link, const RouteInput &input, NavLive &live) {
    LadderRequest &request = m_request;
    request.entity = input.entity;
    request.team = input.team;
    request.ladder = link.record;
    request.up = link.to.z > link.from.z;
    request.entry = link.from;
    request.climbSeconds = NavGraph::LinkSeconds(link, NavAbility::From(input.movement));
    m_asks = true;
    return live.ladders.Request(request, input.time);
}

bool Route::TakeTurn(const NavGraph &graph, const RouteInput &input, const Bsp *map, NavLive *live,
    RouteOutput &output) {
    const std::size_t climb = TakesTurns(input, live) ? ClimbAhead(live) : m_points.size();
    const NavLink *link = climb < m_points.size() ? LinkOf(graph, m_points[climb].key) : nullptr;
    if (link == nullptr) {
        m_waits = false;
        m_goes = false;
        return true;
    }

    // Along the way, or straight there once the bot has passed the takeoff.
    const Vec3 takeoff = m_points[climb - 1].point;
    Vec3 last = input.feet;
    float left = 0.0f;
    for (std::size_t index = m_next; index < climb; index++) {
        left += Length(m_points[index].point - last);
        last = m_points[index].point;
    }

    left += Length(takeoff - last);
    if (left > AskDistance) {
        m_waits = false;
        m_goes = false;
        return false;
    }

    if (link->record != m_waitedLadder || std::fabs(input.time - m_waitedAt) > WaitMemorySeconds) {
        m_waits = false;
        m_waitedLadder = link->record;
        m_waited = 0.0f;
    }

    const bool busy = (input.flags & BB_MOVEMENT_BUSY) != 0;
    const LadderReply reply = AskForTurn(*link, input, *live);
    // Nobody waits on a ladder.
    if (reply.go || Hangs(input)) {
        m_waits = false;
        if (!m_goes) {
            m_goes = true;
            m_goesSince = input.time;
            m_ledSince = input.time;
        }

        if (busy) {
            m_ledSince = input.time;
        }

        // With its turn it does not dawdle. One that does not get there is left
        // to the host, which frees bots that are blocked.
        if (!busy && input.onGround && input.time - m_ledSince < MountSeconds) {
            output.steering = true;
            output.walks = true;
            // A corner counts as passed before it is reached: when a wall is in the
            // way beside the bot's line, back onto that first.
            const Vec3 &next = m_points[std::min(m_next, climb - 1)].point;
            const Vec3 &corner = m_points[m_next > 0 ? m_next - 1 : 0].point;
            const Vec3 line = corner + (next - corner) * std::clamp(Along(corner, next, input.feet), 0.0f, 1.0f);
            const bool cuts = Length2D(line - input.feet) > LineReached && IsWalledOff(input.feet, next, map);
            output.moveYaw = YawTo(input.feet, cuts ? line : next);
            output.moveSpeed = input.movement.maxSpeed;
        }

        return true;
    }

    if (m_goes) {
        LoseTurn(m_goesSince, input.time);
    }

    // As far as it glides when it lets go of its keys, it is there already. From
    // its place it may be pushed some way; those that share the last one stand
    // around it.
    const bool shares = reply.ahead > MostInLine;
    const float distance =
        LadderStandOff + LineSpacing * static_cast<float>(std::min(reply.ahead, MostInLine));
    const float glide = Length2D(input.velocity) / std::max(input.movement.friction, 1.0f);
    m_freeIn = reply.freeIn;
    const float strays = shares ? AskDistance - distance : LineSpacing;
    const bool there = left <= distance + (m_waits ? std::max(glide, strays) : glide);
    if (there) {
        m_waited += m_waits ? input.time - m_waitedAt : 0.0f;
        m_waitedAt = input.time;
    }

    if (m_waited >= MaxWaitSeconds && output.event.kind == BB_ROUTE_EVENT_NONE) {
        GiveUpTurn(input, climb, link->record, output.event);
        return false;
    }

    if (!there) {
        m_waits = false;
        return false;
    }

    m_waitReach = shares ? LineSpacing : ArriveDistance;
    if (!m_waits || distance != m_waitDistance) {
        m_waitDistance = distance;
        ChoosePlace(graph, input, *live, climb, left);
    }

    if (!m_waits) {
        // Another way may be quicker now.
        m_waits = true;
        m_plannedAt = std::numeric_limits<float>::lowest();
    }

    if (!busy) {
        WaitAtPlace(input, climb, left, output);
    }

    return false;
}

void Route::ChoosePlace(const NavGraph &graph, const RouteInput &input, const NavLive &live, std::size_t climb,
    float left) {
    const Vec3 &takeoff = m_points[climb - 1].point;
    m_waitPlace = input.feet;
    m_waitsOnWay = left >= m_waitDistance;
    if (m_waitsOnWay) {
        // Back from the takeoff along the way.
        float rest = m_waitDistance;
        Vec3 place = takeoff;
        for (std::size_t index = climb - 1; index > m_next; index--) {
            const Vec3 &before = m_points[index - 1].point;
            const float step = Length(before - place);
            if (step >= rest) {
                m_waitPlace = place + (before - place) * (rest / step);
                return;
            }

            rest -= step;
            place = before;
        }

        const float step = Length(input.feet - place);
        m_waitPlace = step > rest ? place + (input.feet - place) * (rest / step) : input.feet;
        return;
    }

    if (left >= m_waitDistance - ArriveDistance) {
        return;
    }

    // Beside the way: the bot came out of nowhere, or somebody else goes first.
    constexpr float FullTurn = 6.28318531f;
    constexpr float LeastGain = 0.01f;
    const Vec3 offset = input.feet - takeoff;
    const float ahead = Length2D(offset) > 0.0f ? std::atan2(offset.y, offset.x) : 0.0f;
    float nearest = Never;
    for (int direction = 0; direction < WaitDirections; direction++) {
        const float angle = ahead + FullTurn * static_cast<float>(direction) / static_cast<float>(WaitDirections);
        Vec3 place = takeoff + Vec3(std::cos(angle), std::sin(angle), 0.0f) * m_waitDistance;
        const float away = Length2D(place - input.feet);
        if (away < nearest - LeastGain && IsOpenGround(graph, live.brushes, input.feet, takeoff, place)) {
            nearest = away;
            m_waitPlace = place;
        }
    }
}

void Route::WaitAtPlace(const RouteInput &input, std::size_t climb, float left, RouteOutput &output) const {
    // Round a corner that is still before the place.
    const Vec3 &next = m_points[std::min(m_next, climb - 1)].point;
    const bool byWay = m_waitsOnWay && left > m_waitDistance + Length(next - input.feet);
    const float rest = byWay ? left - m_waitDistance : Length2D(m_waitPlace - input.feet);
    output.waits = true;
    output.steering = true;
    output.walks = true;
    output.moveYaw = YawTo(input.feet, byWay ? next : m_waitPlace);
    output.moveSpeed = rest <= m_waitReach ? 0.0f : std::min(rest * PlaceSlowdown, input.movement.maxSpeed);
}

void Route::GiveUpTurn(const RouteInput &input, std::size_t climb, int ladder, bb_route_event &event) {
    event.kind = BB_ROUTE_EVENT_FAILED;
    event.move = static_cast<std::int32_t>(NavMove::Ladder);
    event.cause = BB_ROUTE_CAUSE_WAITED;
    event.from = ToBbVec3(m_points[climb - 1].point);
    event.to = ToBbVec3(m_points[climb].point);
    event.seconds = m_waited;
    event.at = ToBbVec3(m_feet);
    Close({ NavKey(), input.time + FailureSeconds, true, ladder, false });
    m_waits = false;
    m_waited = 0.0f;
    Drop();
}

bool Route::KeepTurn(const NavGraph &graph, const RouteInput &input, NavLive &live) {
    const NavLink *link = LinkOf(graph, m_points[m_next].key);
    if (link == nullptr || AskForTurn(*link, input, live).go || m_climbed || Hangs(input)) {
        return true;
    }

    LoseTurn(m_goes ? m_goesSince : m_specialSince, input.time);
    return false;
}

void Route::LoseTurn(float since, float time) {
    // As long as nobody else wants the ladder a turn is had again and again, and
    // the bot did not wait then. Only the last one was lost.
    m_waited += std::clamp(time - since, 0.0f, MountSeconds);
    m_waitedAt = time;
    m_goes = false;
}

bool Route::IsInTheWay(const NavGraph &graph, const RouteInput &input, const NavLive &live) {
    const NavLink *link = LinkOf(graph, m_points[m_next].key);
    const bool up = m_points[m_next].point.z > m_points[m_next - 1].point.z;
    const LadderPlayer *ahead = link != nullptr
        ? live.ladders.Ahead(input.entity, input.team, link->record, input.feet, up)
        : nullptr;
    const float gap = ahead != nullptr ? std::fabs(ahead->feet.z - input.feet.z) : Never;
    // One a body beyond the place where the bot gets off is not in its way, also
    // when it is a little past that itself.
    const float left = up ? m_climbTo.z - input.feet.z : input.feet.z - m_climbTo.z;
    if (gap > HoldGap || gap >= left + LevelUp + BodyHeight) {
        m_holds = false;
        return false;
    }

    const bool stands = ahead->motion == LadderMotion::Still;
    // One that stands on something beside a ladder touches it on and off.
    if (!stands || (!m_holds && std::fabs(input.time - m_heldAt) > HoldGapSeconds)) {
        m_standsSince = input.time;
    }

    m_holds = true;
    m_heldAt = input.time;
    const bool comes = ahead->motion == (up ? LadderMotion::Down : LadderMotion::Up);
    return comes || input.time - m_standsSince >= HoldSeconds;
}

void Route::TurnBack(const RouteInput &input, const Bsp *map, bb_route_cause cause) {
    std::swap(m_points[m_next - 1].point, m_points[m_next].point);
    m_turnsBack = true;
    m_turnedAt = input.time;
    m_turnCause = cause;
    m_holds = false;
    m_climbTo = InsideLedge(m_points[m_next].point, map);
    m_climbLine = NoClimbLine;
    m_climbDucks = false;
    m_jumpedOff = false;
}

void Route::JumpOff(const NavGraph &graph, const RouteInput &input, NavLive &live, RouteOutput &output) {
    const LadderShape *ladder = LadderAhead(graph);
    const Vec3 away = ladder != nullptr ? SideOf(*ladder, input.feet) : Vec3(1.0f, 0.0f, 0.0f);
    FailMove(graph, input, &live, BB_ROUTE_CAUSE_JUMPED_OFF, output.event);
    output.steering = true;
    output.jump = true;
    output.moveYaw = YawTo(Vec3(), away);
    output.moveSpeed = input.movement.maxSpeed;
    // The jump leads off the face wherever it looks.
    LookOnLadder(input, output, 0.0f, input.yaw);
}

void Route::LeaveLadder(const NavGraph &graph, const RouteInput &input, const Bsp *map, RouteOutput &output) {
    if (!m_leaves || m_special) {
        m_leaves = m_leaves && !m_special;
        return;
    }

    const bool clear = Length2D(input.feet - m_gotOffAt) >= LeaveDistance;
    if ((clear && std::fabs(input.pitch) <= LevelPitch) || input.time - m_leavesSince > LeaveSeconds
        || (input.flags & (BB_MOVEMENT_BUSY | BB_MOVEMENT_FROZEN)) != 0 || output.breaking) {
        m_leaves = false;
        return;
    }

    const bool leads = output.hasPath && m_next < m_points.size();
    const float yaw = (leads ? output.pathYaw : input.yaw) / DegreesPerRadian;
    output.looks = true;
    output.look = input.eye + Vec3(std::cos(yaw), std::sin(yaw), 0.0f) * LeaveDistance;
    // One that waits for the next ladder, or goes there, moves already.
    if (leads && !clear && !output.steering) {
        output.steering = true;
        output.walks = true;
        output.moveYaw = output.pathYaw;
        output.moveSpeed = input.movement.maxSpeed;
        // Off the ladder first: on a floor half way up, its hole is beside the
        // bot, and the way may lead past that. The bot may still be a little
        // above the ground.
        const bool known = m_gotOffLadder >= 0 && static_cast<std::size_t>(m_gotOffLadder) < graph.Ladders().size();
        if (!known || std::fabs(input.feet.z - m_gotOffAt.z) > LandingHeight) {
            return;
        }

        const LadderShape &ladder = graph.Ladders()[static_cast<std::size_t>(m_gotOffLadder)];
        Vec3 off;
        if (Touches(ladder, input.feet)) {
            off = WayOffFace(ladder, input.feet, map);
        } else if (!HasGroundAlong(input.feet, Vec3(std::cos(yaw), std::sin(yaw), 0.0f), LeaveDistance, map)) {
            const Vec3 away = SideOf(ladder, input.feet);
            off = HasFloor(input.feet + away * OffFaceDistance, input.feet.z - LandingHeight, map) ? away : Vec3();
        }

        if (off.x != 0.0f || off.y != 0.0f) {
            output.moveYaw = YawTo(Vec3(), off);
        }
    }
}

bool Route::IsLedPlainly(float time) const {
    // One from before the clock went back does not count.
    return time < m_plainUntil && m_plainUntil <= time + PlainSeconds;
}

void Route::FollowHeadway(const RouteInput &input, float remaining, float elapsed) {
    // What is left of the way to another place says nothing of the headway so far. A goal that
    // moves on step by step, as a teammate that is followed, is another place too.
    if (Length(m_goal - m_headwayGoal) > HeadwayDistance) {
        m_headwayGoal = m_goal;
        m_leastLeft = std::numeric_limits<float>::infinity();
        m_vainSeconds = 0.0f;
    }

    // By a lift or a ladder it may have to wait, and in a fight it moves for other reasons.
    const bool walks = m_next < m_points.size() && !Special(m_points[m_next].move);
    if (!walks || remaining < m_leastLeft - HeadwayDistance || remaining > m_leastLeft + OtherWayDistance) {
        m_leastLeft = !walks ? std::numeric_limits<float>::infinity() : remaining;
        m_vainSeconds = 0.0f;
        return;
    }

    const bool runs = input.onGround && (input.flags & BB_MOVEMENT_BUSY) == 0 && Length2D(input.velocity) >= VainSpeed;
    m_vainSeconds += runs ? elapsed : 0.0f;
    if (m_vainSeconds >= VainSeconds) {
        m_vainSeconds = 0.0f;
        m_leastLeft = std::numeric_limits<float>::infinity();
        m_plainUntil = input.time + PlainSeconds;
        m_plannedAt = std::min(m_plannedAt, input.time - ReplanSeconds);
    }
}

bool Route::RunsUp(const RouteInput &input, const Vec3 &next, const Bsp &map) {
    // One from before the clock went back does not count.
    const float since = input.time - m_runUpAt;
    if (since >= 0.0f && since < RunUpGapSeconds) {
        return since < m_runUpSeconds;
    }

    // Whoever starts to run is faster after one command.
    constexpr float RestSpeed = 5.0f;
    const Vec3 way(next.x - input.feet.x, next.y - input.feet.y, 0.0f);
    const float distance = Length2D(way);
    if (input.ducked || Length2D(input.velocity) >= RestSpeed || !(distance > 0.0f)) {
        return false;
    }

    PlayerMoveState player = PlayerOf(input);
    player.velocity = Vec3();
    const Vec3 ahead = way * (1.0f / distance);
    const PlayerMover mover(map, input.movement, TraceMask::Navigation);
    if (!IsHeld(mover, player, ahead, map)) {
        return false;
    }

    // Where there is no run-up it is not looked for all the time.
    m_runUpAt = input.time;
    m_runUpSeconds = 0.0f;
    return FindRunUp(mover, player, ahead, distance, m_runUpYaw, m_runUpSeconds);
}

float Route::WayYaw(const RouteInput &input, const Bsp *map, const NavLive *live) {
    m_wallAhead = false;
    if (m_next == 0 || m_next >= m_points.size()) {
        return YawTo(input.feet, m_points[std::min(m_next, m_points.size() - 1)].point);
    }

    const Vec3 &next = m_points[m_next].point;
    // What the bot is about to break is no wall to go round.
    if (!input.onGround || IsLedPlainly(input.time) || Special(m_points[m_next].move)
        || IsObstacle(m_points[m_next], live)) {
        return YawTo(input.feet, next);
    }

    const NavBrushes *brushes = live != nullptr ? &live->brushes : nullptr;
    const bool bends = m_next + 1 < m_points.size() && !Special(m_points[m_next + 1].move);
    // By a slope a standing body is stopped where a ducked one is not. Under what it has to
    // duck for only that one gets on.
    for (const Hull body : { Hull::Standing, Hull::Ducking }) {
        if (body == Hull::Standing && input.ducked) {
            continue;
        }

        Vec3 place = next;
        if (map != nullptr && Length2D(input.velocity) < HeldSpeed
            && FindSidestep(input.feet, next, body, *map, brushes, place)) {
            return YawTo(input.feet, place);
        }

        if (IsClearAhead(input.feet, next, body, map, brushes)) {
            if (map != nullptr && body == Hull::Standing && RunsUp(input, next, *map)) {
                return m_runUpYaw;
            }

            const Vec3 &beyond = m_points[bends ? m_next + 1 : m_next].point;
            return YawTo(input.feet, bends ? LeanIn(input.feet, next, beyond, body, map, brushes) : next);
        }

        if (FindClearPlace(input.feet, m_points[m_next - 1].point, next, body, map, brushes, place)) {
            return YawTo(input.feet, place);
        }
    }

    m_wallAhead = true;
    return YawTo(input.feet, next);
}

void Route::FollowPath(const NavGraph &graph, const RouteInput &input, NavLive &live) {
    if (m_path.empty() || !input.onGround) {
        return;
    }

    // A path enters no area twice.
    const int area = graph.AreaAt(input.feet, &live.brushes);
    std::size_t step = m_step;
    if (area == m_path[0].key.area) {
        step = 0;
    } else {
        const auto entered =
            std::find_if(m_path.begin(), m_path.end(), [area](const NavStep &value) { return value.area == area; });
        if (entered != m_path.end()) {
            step = static_cast<std::size_t>(entered - m_path.begin()) + 1;
        }
    }

    for (; m_step < step; m_step++) {
        const NavStep &taken = m_path[m_step];
        if (Special(taken.move)) {
            continue;
        }

        m_clocks.erase(std::remove_if(m_clocks.begin(), m_clocks.end(),
                           [&taken](const StuckClock &clock) { return clock.key == taken.key; }),
            m_clocks.end());
        if (live.blocks.All().empty()) {
            continue;
        }

        live.blocks.Pass(taken.key);
        for (const NavKey &back : WaysBack(graph, taken.key)) {
            live.blocks.Pass(back);
        }
    }

    m_step = step;
}

bool Route::PushesInVain(const RouteInput &input, const RoutePush &push) const {
    constexpr float FullTurn = 360.0f;
    if (m_points.empty() || m_special || !input.onGround || input.onLadder || !(push.speed > 0.0f)
        || !(std::fabs(std::remainder(push.yaw - m_wayYaw, FullTurn)) <= OnWayDegrees)) {
        return false;
    }

    const float yaw = push.yaw / DegreesPerRadian;
    const float along = input.velocity.x * std::cos(yaw) + input.velocity.y * std::sin(yaw);
    return along < BB_PUSH_STUCK_SHARE * std::min(push.speed, input.movement.maxSpeed);
}

Route::StuckClock &Route::ClockOf(const NavKey &key, float time) {
    auto place = std::find_if(
        m_clocks.begin(), m_clocks.end(), [&key](const StuckClock &clock) { return clock.key == key; });
    if (place != m_clocks.end() && !(std::fabs(time - place->lastAt) <= ForgetSeconds)) {
        m_clocks.erase(place);
        place = m_clocks.end();
    }

    if (place == m_clocks.end()) {
        if (m_clocks.size() >= MaxStuckClocks) {
            m_clocks.erase(std::min_element(m_clocks.begin(), m_clocks.end(),
                [](const StuckClock &left, const StuckClock &right) { return left.lastAt < right.lastAt; }));
        }

        place = m_clocks.insert(m_clocks.end(), StuckClock());
        place->key = key;
    }

    place->lastAt = time;
    return *place;
}

bool Route::IsClosed(const NavKey &key, float time) const {
    return std::any_of(m_closures.begin(), m_closures.end(), [&key, time](const Closure &closure) {
        return closure.key == key && closure.until > time && closure.until <= time + MaxClosureSeconds;
    });
}

bool Route::Push(const NavGraph &graph, const RouteInput &input, const RoutePush &push, NavLive &live,
    NavBlock &block) {
    if (!SharesBlocks(input, &live) || (input.flags & BB_MOVEMENT_FROZEN) != 0) {
        return false;
    }

    const float elapsed = std::max(0.0f, std::min(input.time - m_pushedAt, MaxPushSeconds));
    m_pushedAt = input.time;
    FollowPath(graph, input, live);
    if (m_step >= m_path.size() || !PushesInVain(input, push)) {
        return false;
    }

    std::size_t next = m_step;
    if (!IsOpenWalk(m_path[next], live.brushes)) {
        return false;
    }

    // Where the way runs along a border the bot is at it already, and what
    // stops it is not on the border but before the next one. The last walk
    // before anything else counts for what stands behind it too.
    while (next + 1 < m_path.size() && IsAtBorder(m_path[next], input.feet)
        && IsOpenWalk(m_path[next + 1], live.brushes)) {
        next++;
    }

    const NavStep &step = m_path[next];
    // Others may have found it blocked since the route was planned.
    const NavBlock *known = live.blocks.Find(step.key, input.time);
    bool stuck = known != nullptr && known->reportedAt > m_plannedAt;
    block = known != nullptr ? *known : NavBlock();
    block.key = step.key;
    block.strikes = 0;
    const bool map = !push.person && !push.moving;
    StuckClock &clock = ClockOf(step.key, input.time);
    float &seconds = map ? clock.map : clock.crowd;
    seconds += elapsed;
    if (seconds >= (map ? StuckSeconds : PersonSeconds)) {
        seconds = 0.0f;
        if (!IsClosed(step.key, input.time)) {
            stuck = true;
            const float until = input.time + (map ? FailureSeconds : PersonDelaySeconds);
            block.opensAt = std::max(block.opensAt, until);
            Close(step.key, until, false);
            if (map) {
                const NavBlock *reported = live.blocks.Report(step.key, input.entity, input.time);
                if (reported != nullptr) {
                    block = *reported;
                }

                for (const NavKey &back : WaysBack(graph, step.key)) {
                    Close(back, until, false);
                    live.blocks.Report(back, input.entity, input.time);
                }
            }
        }
    }

    if (stuck) {
        m_plannedAt = std::numeric_limits<float>::lowest();
    }

    return stuck;
}

void Route::Update(const NavGraph &graph, const RouteInput &input, RouteOutput &output, const Bsp *map,
    NavLive *live) {
    m_asks = false;
    m_missesInAir = m_missesInAir && !input.onGround;
    m_staysOffGap = false;
    Lead(graph, input, output, map, live);
    m_askedJump = output.jump;
    LeaveLadder(graph, input, map, output);
    // One that has just got off is in the way of those that come from there: it
    // keeps its turn until it is not.
    if (live != nullptr && m_leaves && m_hasTurn && !m_asks) {
        live->ladders.Request(m_request, input.time);
        m_asks = true;
    }

    // A turn that is over, or for a way that is no longer the route's.
    if (live != nullptr && m_hasTurn && !m_asks) {
        live->ladders.Release(input.entity);
    }

    m_hasTurn = m_asks;
}

void Route::Lead(const NavGraph &graph, const RouteInput &input, RouteOutput &output, const Bsp *map,
    NavLive *live) {
    output = RouteOutput();
    float elapsed = input.time - m_updatedAt;
    if (live != nullptr) {
        // Nothing failed when the bot is suddenly somewhere else: what it was
        // doing is dropped without an event.
        const bool newRound = live->round != m_round;
        const bool teleports = m_special && m_next < m_points.size() && m_points[m_next].move == NavMove::Teleport;
        const bool jumped = Length(input.feet - m_feet) > MaxTravelSpeed * elapsed + TeleportMargin;
        if (newRound || elapsed < 0.0f || elapsed > LostSeconds || (jumped && !teleports)) {
            Drop();
            m_break = Break();
            m_ride = Ride();
            m_clocks.clear();
            m_landings.clear();
            m_hangs = false;
            m_leaves = false;
            m_goes = false;
            m_waits = false;
            m_waitedLadder = -1;
            m_onGround = input.onGround;
            m_groundSince = std::numeric_limits<float>::lowest();
            m_flight = Flight();
            m_flight.open = !input.onGround;
            elapsed = 0.0f;
        }

        if (newRound) {
            m_closures.clear();
            m_round = live->round;
        }
    }

    m_hasLive = live != nullptr;
    // The server updates a route again at the same time when it gave no way: the view
    // turns, and the keys lead, in that update as in the one before.
    if (input.time != m_updatedAt) {
        m_sinceUpdate = std::clamp(elapsed, 0.0f, MostLookSeconds);
    }

    m_updatedAt = input.time;
    m_lastFeet = m_feet;
    m_feet = input.feet;
    FollowFlight(input);
    const bool frozen = m_hasLive && (input.flags & BB_MOVEMENT_FROZEN) != 0;
    if (frozen && m_special) {
        m_specialSince += elapsed;
        m_turnedAt += elapsed;
        m_wayAtSince += elapsed;
        m_hopSeenAt += elapsed;
        // Whoever holds the player may have moved it past the landing, and it may be sent
        // elsewhere by then. A move it stands on the ground in is over, and a new way leads
        // on from there. A climb and a ride go on.
        const NavMove move = m_next < m_points.size() ? m_points[m_next].move : NavMove::Walk;
        if (input.onGround && move != NavMove::Ladder && move != NavMove::Ride) {
            m_special = false;
            m_plannedAt = std::min(m_plannedAt, input.time - ReplanSeconds);
        }
    }

    m_waits = m_waits && !frozen && input.time - m_waitedAt <= WaitGapSeconds;

    // What the bot broke until now may be gone; else BreakThrough goes on.
    const bool broke = m_break.active && !frozen && m_hasGoal;
    m_break.active = broke;
    if (broke && live != nullptr && live->brushes.Gone(m_break.model)) {
        EndBreak(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME, m_break.seconds, output.event);
    }

    if (!m_hasGoal) {
        // Only a climb and a ride outlive their goal, for as long as the bot is on
        // the ladder or the lift.
        if (m_special && !frozen) {
            Steer(graph, input, map, live, output);
            if (!m_held) {
                if (m_special) {
                    output = RouteOutput();
                }

                Drop();
            }
        }

        m_goes = m_goes && m_special;
        return;
    }

    // One that waits for a lift goes where it is sent now, one on it rides on.
    if (m_special && !m_held && m_next < m_points.size() && m_points[m_next].move == NavMove::Ride
        && Length(m_goal - m_plannedGoal) > GoalMoveDistance) {
        Drop();
    }

    if (!frozen) {
        GetOffLadder(graph, input, map);
    }

    if (!m_special) {
        const float since = input.time - m_plannedAt;
        const bool escorts = live != nullptr && (input.flags & BB_MOVEMENT_ESCORTS) != 0;
        bool replan = Length(m_goal - m_plannedGoal) > GoalMoveDistance || escorts != m_plannedEscorts
            || since >= (m_points.empty() ? RetrySeconds : ReplanSeconds)
            || (live != nullptr && live->brushes.Version() != m_plannedVersion && since >= RetrySeconds)
            || (m_wallAhead && since >= WallSeconds);
        if (!replan && m_next > 0 && m_next < m_points.size()) {
            const Vec3 &from = m_points[m_next - 1].point;
            const Vec3 &to = m_points[m_next].point;
            const float fraction = std::clamp(Along(from, to, input.feet), 0.0f, 1.0f);
            const Vec3 nearest = from + (to - from) * fraction;
            replan = Length2D(input.feet - nearest) > StrayDistance
                || (input.onGround && input.feet.z < std::min(from.z, to.z) - FallDistance);
        }

        if (replan) {
            Plan(graph, input, map, live);
            if (m_waits && !LeadsOver(graph, m_waitedLadder)) {
                // Another way is quicker than waiting. Free the next moment, the
                // ladder would turn the bot round again.
                if (!m_points.empty()) {
                    const float until = input.time + std::clamp(m_freeIn, MaxWaitSeconds, MaxClosureSeconds);
                    Close({ NavKey(), until, false, m_waitedLadder, true });
                }

                m_waits = false;
            }
        }

        Advance(graph, input, map, live);
        if (live != nullptr && !frozen) {
            ShareWays(graph, input, map, *live);
        }

        if (map != nullptr && live != nullptr && !frozen) {
            BreakThrough(graph, input, *map, *live, elapsed, broke, output);
        }
    }

    if (m_points.empty()) {
        return;
    }

    const bool mayClimb = frozen || m_special || TakeTurn(graph, input, map, live, output);
    if (m_points.empty()) {
        return;
    }

    // One event an update: a move after a break begins in the next one.
    if (!frozen && output.event.kind == BB_ROUTE_EVENT_NONE && m_next < m_points.size()
        && Special(m_points[m_next].move) && !IsObstacle(m_points[m_next], live)
        && (mayClimb || m_points[m_next].move != NavMove::Ladder)) {
        Steer(graph, input, map, live, output);
        if (m_points.empty()) {
            return;
        }

        if (m_getsOff && !m_special) {
            // On the ground: the next update plans from here.
            Drop();
            return;
        }

        Advance(graph, input, map, live);
    }

    if (m_getsOff) {
        return;
    }

    // The goal: reach along the route from the bot's place on it.
    output.hasPath = true;
    Vec3 point = m_points.back().point;
    float remaining = Length(point - input.feet);
    m_wayYaw = WayYaw(input, map, live);
    float yaw = m_wayYaw;
    if (m_next < m_points.size()) {
        const Vec3 &from = m_points[m_next - 1].point;
        const Vec3 &to = m_points[m_next].point;
        const float fraction =
            Special(m_points[m_next].move) ? 0.0f : std::clamp(Along(from, to, input.feet), 0.0f, 1.0f);
        point = from + (to - from) * fraction;
        remaining = 0.0f;
        float left = input.reach;
        bool placed = false;
        // One that fights stays beside a lift: the way over it leads under it, or
        // into its shaft. So does one before a gap that it does not cross yet.
        const bool staysOff = m_hasLive && !m_held && (input.flags & BB_MOVEMENT_BUSY) != 0;
        if (staysOff && m_points[m_next].move == NavMove::Ride) {
            yaw = YawTo(input.feet, from);
        } else if (m_staysOffGap && m_points[m_next].move == NavMove::Gap) {
            yaw = YawTo(input.feet, from);
        }

        Vec3 goal = m_points.back().point;
        for (std::size_t index = m_next; index < m_points.size(); index++) {
            if (!placed && staysOff && m_points[index].move == NavMove::Ride) {
                goal = point;
                placed = true;
            }

            const float step = Length(m_points[index].point - point);
            if (!placed && step >= left) {
                goal = step > 0.0f ? point + (m_points[index].point - point) * (left / step) : point;
                placed = true;
            }

            left -= step;
            remaining += step;
            point = m_points[index].point;
        }

        point = goal;
    }

    output.goal = output.waits ? m_waitPlace : point;
    output.remaining = remaining;
    FollowHeadway(input, remaining, frozen ? 0.0f : std::clamp(elapsed, 0.0f, MostLookSeconds));
    output.pathYaw = yaw;
    const NavWaypoint &next = m_points[std::min(m_next, m_points.size() - 1)];
    output.next = next.point;
    output.nextMove = next.move;

    // Duck where standing does not fit, and just before. The ground behind an
    // obstacle is not there yet. Before a jump or a drop through one the bot
    // does not duck for what is behind it: from a floor below a vent that would
    // hide the grate it has to look at, and the move ducks by itself. So does a
    // climb, and so do a jump onto something higher and a learned way: slower than
    // it was checked, it may fall short. On a lift the ground is that of the pit.
    const bool climbs = m_special && input.onLadder && m_points[m_next].move == NavMove::Ladder;
    const bool onWay = m_special && m_next < m_points.size()
        && (Leaps(m_points[m_next].move) || m_points[m_next].move == NavMove::Way
            || m_points[m_next].move == NavMove::Ride);
    if (!output.duck && !climbs && !onWay) {
        const NavBrushes *brushes = live != nullptr ? &live->brushes : nullptr;
        int areaAhead = -1;
        if (m_next < m_points.size()) {
            const Vec3 toward = m_points[m_next].point - input.feet;
            const float distance = Length2D(toward);
            const bool obstacle = IsObstacle(m_points[m_next], live);
            if (distance > CrouchLookahead) {
                areaAhead = graph.AreaAt(input.feet + toward * (CrouchLookahead / distance), brushes);
            } else if (!obstacle) {
                areaAhead = graph.AreaAt(m_points[m_next].point, brushes);
            } else if (!Special(m_points[m_next].move)) {
                areaAhead = TargetOf(graph, m_points[m_next].key);
            }
        }

        output.duck = CrouchOnly(graph, graph.AreaAt(input.feet, brushes)) || CrouchOnly(graph, areaAhead);
    }
}

} // namespace cse::botbrain
