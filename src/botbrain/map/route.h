#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "map/bsp.h"
#include "map/gaps.h"
#include "map/hops.h"
#include "map/live.h"
#include "map/navgraph.h"
#include "vec3.h"

namespace cse::botbrain {

// Where a bot is and how it moves, each time its route is updated.
struct RouteInput {
    Vec3 feet;
    Vec3 velocity;
    bool onGround = false;
    bool onLadder = false;
    float time = 0.0f;
    // How far along the route the goal for the policy lies.
    float reach = 0.0f;
    MovementParams movement;
    std::uint32_t flags = 0;   // bb_movement_flags
    Vec3 eye;
    // The view (degrees).
    float pitch = 0.0f;
    float yaw = 0.0f;
    // A knife is in hand, or a gun with an empty clip.
    bool knife = false;
    // Who the bot is, for what it tells others.
    int entity = 0;
    int team = 0;
    // What is left of the last jump's stamina, in milliseconds (the engine's
    // fuser2), and whether the bot is ducked.
    float staminaMs = 0.0f;
    bool ducked = false;
};

// Where the bot's movement keys took it with one command, and what stood
// there: a person or nothing that was seen, a moving brush, else the map.
struct RoutePush {
    float yaw = 0.0f;     // degrees
    float speed = 0.0f;   // 0: it pressed nothing
    bool person = false;
    bool moving = false;
};

// The number of a breakable in a route's events, after the graph's moves.
constexpr int BreakMove = BB_ROUTE_MOVES - 1;

// What the route asks of the bot.
struct RouteOutput {
    bool hasPath = false;
    // The point reach along the route from the bot, or its end.
    Vec3 goal;
    // How far the route still runs, along it; negative without one.
    float remaining = -1.0f;
    // Toward the next point of the route (degrees), with a path. Beside a lift
    // it does not take while it fights: toward where it would walk onto it.
    float pathYaw = 0.0f;
    // While a special move is under way, or the bot breaks something, waits for
    // a ladder or goes to it on its turn, the route moves the bot: toward moveYaw
    // (degrees) at moveSpeed, with jump and duck.
    bool steering = false;
    float moveYaw = 0.0f;
    float moveSpeed = 0.0f;
    // Steering, the bot only walks: it may step around others in its way.
    bool walks = false;
    bool jump = false;
    // Duck: in a crouch jump's arc, and where standing does not fit, steering
    // or not.
    bool duck = false;
    // Climbing a ladder, the route also aims the view (degrees), turning it from
    // that of the input; moveYaw then is a way of keys pressed from there.
    bool aims = false;
    float pitch = 0.0f;
    float yaw = 0.0f;
    // How a special move or a break ended, for the one update in which it did.
    bb_route_event event {};
    // The next point of the route and the move that leads there, with a path.
    Vec3 next;
    NavMove nextMove = NavMove::Walk;
    // Turn the view toward look, at a player's pace.
    bool looks = false;
    Vec3 look;
    // The bot breaks what stands in its way: with attack where its view is on
    // it, and with a knife if one reaches it.
    bool breaking = false;
    bool knifeReaches = false;
    bool attack = false;
    // The bot waits for its turn on a ladder, at goal.
    bool waits = false;
    // The bot waits beside a lift, is on it or gets off it; use: it presses the
    // button it looks at, for this one update.
    bool rides = false;
    bool use = false;
};

// A bot's way to a goal over a NavGraph: planned for how the bot can move,
// pulled tight, and replanned when the goal moves or the bot strays. Walking
// is left to the bot, which is given a goal ahead on the route; jumps, crouch
// jumps, gaps, drops, ladders, learned ways, lifts and teleports the route steers
// through itself, from their takeoff to their landing. Before a jump onto something
// high the bot steps back, rests its legs and runs up; it tries it twice.
//
// Where a breakable stands in the way the route has the bot shoot or cut it
// from some way off, on its way to it, and then walk on.
//
// A move that failed is closed to the route for a while, also when it is
// given another goal. So is, less strictly, a walk on which the bot pushed and
// did not get on; what two bots found blocked, all routes of a world plan
// around. A climb goes on while the bot is on the ladder although its goal is
// taken away: left alone there, it would hang or fall.
//
// With BB_MOVEMENT_LADDER_TURNS the bots of a team take turns on ladders: one
// that finds a ladder in use waits some way before it, goes another way where
// that is quicker, and gives the ladder up after a while, whatever others do. On
// a ladder it keeps behind the teammate ahead of it, and climbs back from one
// that does not get out of its way.
//
// A ride by lift is worked out anew in each update from where the lift is: the
// bot calls it, waits beside the shaft, sends it off, gets on, stands and gets
// off. While the lift is away or moves nobody goes where it comes down. Like a
// climb a ride goes on without a goal while the bot is on the lift.
class Route {
public:
    void SetGoal(const Vec3 &goal);
    // Leaves the route without a goal, and without a move under way unless
    // that is a climb or a ride the bot is on.
    void Clear();

    bool HasGoal() const {
        return m_hasGoal;
    }

    // map is what graph was built from, live the state of their world.
    // Without live a route does not know of rounds or of what is broken:
    // input's flags count for nothing, Clear ends every move and forgets what
    // failed, and nothing starts the route afresh. Without map it breaks
    // nothing.
    void Update(const NavGraph &graph, const RouteInput &input, RouteOutput &output, const Bsp *map = nullptr,
        NavLive *live = nullptr);

    // What the bot pushed toward after the last update; input is as for that.
    // Returns whether the bot is stuck and the route plans anew in its next
    // update. block then says what is blocked and until when; its strikes are 0
    // unless this began or prolonged a block that others plan around too.
    // Does nothing without BB_MOVEMENT_SHARES_BLOCKS.
    bool Push(const NavGraph &graph, const RouteInput &input, const RoutePush &push, NavLive &live, NavBlock &block);

    const std::vector<NavWaypoint> &Points() const {
        return m_points;
    }

    // The point of Points() the bot heads for; Points().size() past the end.
    std::size_t Next() const {
        return m_next;
    }

private:
    static constexpr int NoHopRun = -1;

    // What the bot breaks. The times belong to the brush and outlive a plan
    // that leads to it again.
    struct Break {
        int model = 0;
        // Its health when the bot began.
        float health = 0.0f;
        // How long the bot broke it, how long a teammate in the line of fire
        // kept it from that, and how long it was there without a view of it.
        float seconds = 0.0f;
        float waited = 0.0f;
        float hidden = 0.0f;
        // What the bot looks at to hit it, once it found that.
        bool aimed = false;
        Vec3 aim;
        // Whether the bot breaks it now, and when it last did.
        bool active = false;
        float lastAt = 0.0f;
        bool attacked = false;
        float attackSince = 0.0f;
        // Where from and where to its way leads through it.
        Vec3 from;
        Vec3 to;
    };

    // The bot's time off the ground, in the air or on a ladder, or its last one. This
    // and Tries are for what the route tells of a move: it decides nothing by them.
    struct Flight {
        // It is off the ground, and was seen to leave it.
        bool open = false;
        bool seen = false;
        // The route had it jump. The flight is a try of the move under way.
        bool asked = false;
        bool counts = false;
        bool touched = false;
        Vec3 tookOff;
        Vec3 touch;
        float speed = 0.0f;
        float rest = 0.0f;
        float highest = 0.0f;
        float lowest = 0.0f;
    };

    // The tries of the move under way: how many, the one to tell of, how high the
    // move begins and whether it leads up or down.
    struct Tries {
        int count = 0;
        Flight told;
        float fromZ = 0.0f;
        bool rises = false;
        bool falls = false;
    };

    void Plan(const NavGraph &graph, const RouteInput &input, const Bsp *map, const NavLive *live);
    void Advance(const NavGraph &graph, const RouteInput &input, const Bsp *map, const NavLive *live);
    // Plans again, with the link as one that opens later: nothing failed, but another
    // way may be better. Where the bot comes back to it meanwhile the link closes: with
    // no other way the bot would only plan it again and again.
    void Avoid(const NavKey &key, float time);
    // Whether the bot has been on a floor under a hop's takeoff for some time.
    bool StandsUnder(const RouteInput &input, const Vec3 &takeoff);
    // Whether something the way needs broken stands before the point; forgets
    // what is gone.
    static bool IsObstacle(NavWaypoint &waypoint, const NavLive *live);
    // The point the bot has to break its way to next: the one it heads for or,
    // when it walks there, the one after; Points().size() for none.
    std::size_t NextObstacle(const NavLive *live);
    // How far from the bot's eye it hits a breakable on the way from one point
    // to another, infinite when it cannot, and what it looks at for that. With
    // search it looks for one that does not fill its box.
    float FindAim(const RouteInput &input, const Bsp &map, const Breakable &breakable, const Vec3 &from,
        const Vec3 &to, bool search, Vec3 &aim) const;
    // Whether it is time for such a search, which is then the last one.
    bool MaySearch(float time);
    // Which of an obstacle's brushes the bot hits first from where it is, with
    // what it looks at for that; 0 when it is too far off or hits none. only
    // names the one that counts, 0 for all.
    int ModelToBegin(const NavGraph &graph, const RouteInput &input, const Bsp &map, const NavLive &live,
        std::size_t obstacle, int only, Vec3 &aim);
    // Makes a brush of an obstacle the one the bot breaks. The times spent on
    // it go on if they are not too old.
    void TurnTo(int model, std::size_t obstacle, const NavLive &live, float time);
    // The bot cannot begin to break an obstacle: gives the brush up when it has
    // been by it for too long.
    void WaitForSight(const RouteInput &input, NavLive &live, std::size_t obstacle, int model, float elapsed,
        RouteOutput &output);
    // Breaks what stands in the way. elapsed is the time since the last update,
    // broke whether the bot broke something then.
    void BreakThrough(const NavGraph &graph, const RouteInput &input, const Bsp &map, NavLive &live,
        float elapsed, bool broke, RouteOutput &output);
    // Reports how the break under way ended, and forgets it.
    void EndBreak(bb_route_event_kind kind, bb_route_cause cause, float seconds, bb_route_event &event);
    // Has the bot look at what it breaks, go to it and attack it.
    void AimAndAttack(const Breakable &breakable, const RouteInput &input, const Bsp &map, RouteOutput &output);
    void Steer(const NavGraph &graph, const RouteInput &input, const Bsp *map, NavLive *live, RouteOutput &output);
    // Leads the bot over a jump or crouch jump under way, until it stands on top
    // or fails.
    void TakeHop(const NavGraph &graph, const RouteInput &input, const Bsp *map, NavLive *live, RouteOutput &output);
    // Whether a rested bot would cross the gap ahead, and this one only is not: then it rests first.
    bool RestsForGap(const RouteInput &input, const Bsp &map, const Vec3 &takeoff, const Vec3 &landing,
        int &frameBudget);
    void Rest(const RouteInput &input, RouteOutput &output) const;
    void RestUnlessBusy(const RouteInput &input, RouteOutput &output);
    // Leads the bot over a gap, until it stands on the other side.
    void TakeGap(const NavGraph &graph, const RouteInput &input, const Bsp &map, NavLive *live, RouteOutput &output);
    // Has the bot do what a hop or a gap asks next, or ends that.
    void FollowSteps(const NavGraph &graph, const RouteInput &input, NavLive *live, HopOutcome outcome,
        const HopSteps &steps, RouteOutput &output);
    // Places the hop under way, for a bot that stands from where that is now.
    void PlaceHop(const NavGraph &graph, const RouteInput &input, const Bsp *map);
    // Leads the bot over a learned way under way, until it lands or fails.
    void TakeWay(const NavGraph &graph, const RouteInput &input, NavLive *live, RouteOutput &output);
    // A ride. What the bot pressed and how long it has been at it belong to the
    // mover and outlive a plan that leads to it again.
    struct Ride {
        int model = 0;
        float seconds = 0.0f;
        float lastAt = std::numeric_limits<float>::lowest();
        // When the bot last pressed the button, whether it is still to be seen
        // what comes of that, and how many presses did nothing.
        float pressedAt = std::numeric_limits<float>::lowest();
        bool pressed = false;
        int failedPresses = 0;
        // Whether the bot is on the mover and since when, and whether it was.
        bool on = false;
        bool rode = false;
        float onSince = 0.0f;
        // There was no room on it for the bot: it takes the next one.
        bool full = false;
        // It walks onto it. After it was held up on the way it waits until a time.
        bool boards = false;
        float waitsUntil = std::numeric_limits<float>::lowest();
        // The mover stands between its stops, since when.
        bool stranded = false;
        float strandedSince = 0.0f;
        // When the lift last moved.
        float restsSince = std::numeric_limits<float>::lowest();
        // Teammates left without it: there was no room.
        bool missed = false;
        // The ride failed while the mover moves, when: the bot only waits for
        // it to stop.
        bool failed = false;
        float failedAt = 0.0f;
        // Where the bot goes to stand, since when it hardly moves on the way
        // there, and whether it stands, since when and where.
        Vec3 place;
        float slowSince = 0.0f;
        bool settled = false;
        float settledSince = 0.0f;
        Vec3 settledAt;
    };

    // Where the mover of the ride under way is, and the bot on or by it.
    struct RideView {
        const NavMover *mover = nullptr;
        std::size_t stop = 0;
        float offset = 0.0f;
        float speed = 0.0f;   // upward
        bool rests = false;
        bool atStart = false;
        bool atEnd = false;
        // The bot's hull is at least partly over the mover's box, or under it;
        // the bot is on the mover; all of its hull is over it.
        bool over = false;
        bool inside = false;
        // The stop it rests at, or MoverUse::None.
        std::size_t at = 0;
        // How high its floor is, and the lower of that and the takeoff.
        float floorZ = 0.0f;
        float lowest = 0.0f;
    };

    // Leads the bot by lift, until it is off it at the other stop or fails.
    void TakeRide(const NavGraph &graph, const RouteInput &input, const Bsp *map, NavLive *live,
        RouteOutput &output);
    RideView ViewRide(const NavMover &mover, std::size_t stop, const NavBrushState &state, const RouteInput &input);
    // What the bot does on or by a mover that rests, and by one that moves.
    void RideAtRest(const RideView &view, const RouteInput &input, const Bsp *map, NavLive &live,
        RouteOutput &output);
    void RideMoving(const RideView &view, const RouteInput &input, NavLive &live, RouteOutput &output);
    // Leads the bot off the mover at its other stop, behind the teammates ahead.
    void GetOff(const RideView &view, const RouteInput &input, NavLive &live, RouteOutput &output);
    // Whether the ride can go no further.
    bool IsRideOver(const RideView &view, const RouteInput &input);
    // Sends the bot to a button, and has it press that.
    void PressButton(const RideView &view, const RouteInput &input, const Bsp *map, NavLive &live,
        RouteOutput &output);
    // Has the bot wait beside the shaft, where it is in nobody's way.
    void WaitForMover(const RideView &view, const RouteInput &input, NavLive &live, RouteOutput &output);
    // Leads the bot to a place and has it stand there, or where it gets no
    // further if it may stand there. Whether it stands.
    bool StandAt(const Vec3 &place, bool mayStand, const RouteInput &input, RouteOutput &output);
    // Plans the way of a bot that stands on a mover, which has no ground of the
    // graph. False when it stands on none.
    bool PlanFromMover(const NavGraph &graph, const RouteInput &input, const NavAbility &ability,
        const NavQuery &query);
    // Plans another way when a teammate is about to go the learned one that the
    // bot is coming to.
    void ShareWays(const NavGraph &graph, const RouteInput &input, const Bsp *map, NavLive &live);
    // Begins a climb to the nearest end of the ladder a bot hangs on that is
    // on no move.
    void GetOffLadder(const NavGraph &graph, const RouteInput &input, const Bsp *map);
    // Leads the bot onto a ladder, up or down it and off it to the landing.
    void SteerClimb(const NavGraph &graph, const RouteInput &input, const Bsp *map, RouteOutput &output);
    // Leads a bot that fell onto a ladder down it, to its landing.
    void SlideDown(const NavGraph &graph, const RouteInput &input, const Vec3 &landing, RouteOutput &output);
    // Whether the bot gets off a ledge by a hop. Ducked it is too slow for the friction
    // there, which all but stops it, and in the air there is none.
    bool HopsOffEdge(const RouteInput &input, const Bsp *map) const;
    // Aims the view on a ladder: from where the bot looks toward these angles
    // (degrees), as fast as people turn there.
    void LookOnLadder(const RouteInput &input, RouteOutput &output, float pitch, float yaw) const;
    // The ladder of the climb the bot heads for or is on, or null.
    const LadderShape *LadderAhead(const NavGraph &graph) const;
    // Whether a bot that was on its ladder stands under both ends of the climb,
    // the lower of which is at the height lowest, and does not get back to it.
    bool IsCutOff(const NavGraph &graph, const RouteInput &input, const Bsp *map, float lowest) const;
    // Has a bot that got off a ladder make room for the next, and look ahead
    // again.
    void LeaveLadder(const NavGraph &graph, const RouteInput &input, const Bsp *map, RouteOutput &output);
    // Update without that.
    void Lead(const NavGraph &graph, const RouteInput &input, RouteOutput &output, const Bsp *map, NavLive *live);
    // Whether the bot goes straight from point to point for some time, as it got nowhere before.
    bool IsLedPlainly(float time) const;
    // Watches whether a bot that walks gets on along its way, remaining units long.
    void FollowHeadway(const RouteInput &input, float remaining, float elapsed);
    // Whether a bot that a step holds as long as it starts from a stand takes a run-up for it now,
    // along m_runUpYaw.
    bool RunsUp(const RouteInput &input, const Vec3 &next, const Bsp &map);
    // Toward the next point of the way (degrees).
    float WayYaw(const RouteInput &input, const Bsp *map, const NavLive *live);
    // Finds the step of the path the bot has to take next, from the area it
    // stands in. The walks it has taken since are not blocked.
    void FollowPath(const NavGraph &graph, const RouteInput &input, NavLive &live);
    // Whether the bot pushes along its way and hardly moves.
    bool PushesInVain(const RouteInput &input, const RoutePush &push) const;
    // How long the bot has pushed in vain on a link; of a few links the route
    // forgets the one that is longest ago.
    struct StuckClock {
        NavKey key;
        // Against the map, and against anything that goes away by itself.
        float map = 0.0f;
        float crowd = 0.0f;
        float lastAt = 0.0f;
    };
    StuckClock &ClockOf(const NavKey &key, float time);
    // Whether the route itself keeps a key closed at time.
    bool IsClosed(const NavKey &key, float time) const;
    // Drops the way and any move under way, so the next update with a goal plans.
    void Drop();
    // Whether a way of the plan climbs a ladder.
    bool LeadsOver(const NavGraph &graph, int ladder) const;
    // The point of the way at the end of the ladder that is its next special
    // move, unless something has to be broken before; Points().size() for none.
    std::size_t ClimbAhead(const NavLive *live);
    // Asks for a turn on the ladder a link climbs.
    LadderReply AskForTurn(const NavLink &link, const RouteInput &input, NavLive &live);
    // Has the bot wait for its turn on the ladder ahead, or go there when it has
    // it. False while it may not begin to climb.
    bool TakeTurn(const NavGraph &graph, const RouteInput &input, const Bsp *map, NavLive *live,
        RouteOutput &output);
    // Leads the bot to where it waits, left units of way before the ladder's
    // takeoff, and has it stand there.
    void WaitAtPlace(const RouteInput &input, std::size_t climb, float left, RouteOutput &output) const;
    // Picks that place, m_waitDistance before the takeoff.
    void ChoosePlace(const NavGraph &graph, const RouteInput &input, const NavLive &live, std::size_t climb,
        float left);
    // The bot has waited for a ladder in vain.
    void GiveUpTurn(const RouteInput &input, std::size_t climb, int ladder, bb_route_event &event);
    // The bot lost its turn, which it had since then, before it got onto the
    // ladder: that was waiting too.
    void LoseTurn(float since, float time);
    // Whether the climb under way may go on: false when the bot lost its turn
    // before it got onto the ladder.
    bool KeepTurn(const NavGraph &graph, const RouteInput &input, NavLive &live);
    // Finds out whether a teammate on the ladder keeps the climber where it is.
    // True when it has to climb back.
    bool IsInTheWay(const NavGraph &graph, const RouteInput &input, const NavLive &live);
    // Makes the climb under way one back to its takeoff, which it then failed
    // with cause.
    void TurnBack(const RouteInput &input, const Bsp *map, bb_route_cause cause);
    // Throws the bot off a ladder on which it gets neither up nor down.
    void JumpOff(const NavGraph &graph, const RouteInput &input, NavLive &live, RouteOutput &output);
    // Begins the special move the bot heads for.
    void Begin(float time);
    // Notes how the bot leaves the ground and comes back to it.
    void FollowFlight(const RouteInput &input);
    // Counts the flight under way as a try of the special move under way, if it is.
    void FollowAttempt();
    // The try to tell of, with the last flight.
    Flight ToldTry() const;
    // Reports how the special move under way ended.
    void TellMove(bb_route_event_kind kind, bb_route_cause cause, float time, bb_route_event &event) const;
    // Ends the special move under way and reports it.
    void EndMove(bb_route_event_kind kind, bb_route_cause cause, float time, bb_route_event &event);
    // Ends it as failed and closes it for a while: a climb that others were in
    // the way of with the whole ladder. The next update plans from there.
    void FailMove(const NavGraph &graph, const RouteInput &input, NavLive *live, bb_route_cause cause,
        bb_route_event &event);
    // Leaves the special link key names out of plans for some seconds from
    // time, with the area's others between places no farther aside: a jump and a
    // crouch jump from one takeoff fail together. With shut false they only count as open
    // after that time.
    void Shut(const NavGraph &graph, const NavKey &key, float time, float seconds, float aside, bool shut);
    // A special move that landed, and how often in a row: each time soon after the one before.
    struct Landing {
        NavKey key;
        Vec3 from;
        Vec3 to;
        int count = 0;
        float lastAt = 0.0f;
    };
    // Notes that the special move the bot heads for landed.
    void CountLanding(float time);
    // Puts off the moves that landed again and again: the bot falls off where they lead.
    void ShutVainMoves(const NavGraph &graph, float time);
    // What the route avoids by itself until a time. Shut: not in a plan at
    // all until then; else a plan may wait for it.
    struct Closure {
        NavKey key;
        float until = 0.0f;
        bool shut = false;
        // Not negative: all links of this ladder rather than key.
        int ladder = -1;
        // The bot left the ladder for a way that was quicker than waiting. While
        // it waits at another one it does not turn round.
        bool left = false;
    };
    // Keeps a key out of plans until a time, or with shut false as a delay.
    void Close(const NavKey &key, float until, bool shut);
    void Close(const Closure &closure);

    bool m_hasGoal = false;
    Vec3 m_goal;
    Vec3 m_plannedGoal;
    std::vector<NavWaypoint> m_points;
    // The way area by area, and the step of it the bot has to take next.
    std::vector<NavStep> m_path;
    std::size_t m_step = 0;
    // The point the bot heads for: m_points[m_next], reached from the one before.
    std::size_t m_next = 0;
    // When the route was last planned; long ago before the first time.
    float m_plannedAt = std::numeric_limits<float>::lowest();
    // A special move under way, and since when.
    bool m_special = false;
    float m_specialSince = 0.0f;
    bool m_leftGround = false;
    // The special move is a jump or crouch jump: where it leads over the map, how
    // far the bot is on it, and when it was last led.
    HopPlan m_hop;
    HopProgress m_hopProgress;
    // The same for a gap.
    GapPlan m_gap;
    GapProgress m_gapProgress;
    // The gap the bot rests before, and until when.
    NavKey m_restsFor;
    float m_restsUntil = 0.0f;
    // It is in a jump that does not cross the gap ahead.
    bool m_missesInAir = false;
    // In this update it must not walk on over the gap ahead.
    bool m_staysOffGap = false;
    float m_hopSeenAt = 0.0f;
    // The run at the ledge the hop was last placed for, by number.
    int m_hopRun = NoHopRun;
    // Since when the bot is under the takeoff of the hop ahead, and when it last was.
    float m_underSince = 0.0f;
    float m_underAt = std::numeric_limits<float>::lowest();
    // The special move is a learned way: how far the bot is on it.
    WayProgress m_way;
    // Where and since when it has hardly moved there.
    Vec3 m_wayAt;
    float m_wayAtSince = 0.0f;
    // The special move is a climb and the bot has been on its ladder.
    bool m_climbed = false;
    // Where along the ladder's face, from its middle, it climbs; found when it
    // gets onto it.
    float m_climbLine = 0.0f;
    // It jumped off the ladder toward its landing.
    bool m_jumpedOff = false;
    // It ducks on the ladder.
    bool m_climbDucks = false;
    // Whether the climb aims the view already, and up at the ladder or down away
    // from it.
    bool m_looksOn = false;
    bool m_looksUp = false;
    // Which way SlideDown looks (degrees).
    float m_slideYaw = 0.0f;
    // Which of the eight ways its keys led last, less than 0 before the first.
    int m_ladderKeys = -1;
    // Where a climb leads: its landing, or beside it off a ledge's edge.
    Vec3 m_climbTo;
    // The bot is on a ladder and on no move, since when, and since when at
    // about which height.
    bool m_hangs = false;
    float m_wandersSince = 0.0f;
    float m_hangsSince = 0.0f;
    float m_hangsAt = 0.0f;
    // The bot has got off a ladder, when, where and which, and is still in the way.
    bool m_leaves = false;
    float m_leavesSince = 0.0f;
    Vec3 m_gotOffAt;
    int m_gotOffLadder = -1;
    // The climb under way only gets the bot off a ladder; it is no part of a
    // way to the goal.
    bool m_getsOff = false;
    // The special move is a drop that began ducked: the edge may hold the bot up.
    bool m_creeps = false;
    // The special move is a climb and the bot on its ladder, or off the ground
    // since it was, or a ride and the bot on the lift: it outlives the goal.
    bool m_held = false;
    Ride m_ride;
    // The climb leads back to where it began, since when, and what for.
    bool m_turnsBack = false;
    float m_turnedAt = 0.0f;
    bb_route_cause m_turnCause = BB_ROUTE_CAUSE_TIME;
    // A teammate on the ladder keeps the bot from climbing on; since when it
    // stands there, and when it last did.
    bool m_holds = false;
    float m_standsSince = 0.0f;
    float m_heldAt = 0.0f;
    // The route asked for a turn in this update, and has one from the last.
    bool m_asks = false;
    bool m_hasTurn = false;
    LadderRequest m_request;
    // The bot has its turn, since when, and is not on the ladder yet. The route
    // leads it there for some time, which a fight does not count for.
    bool m_goes = false;
    float m_goesSince = 0.0f;
    float m_ledSince = 0.0f;
    // It waits for its turn: how far from the takeoff, where, how near it stands
    // to that, whether that is on its way, and in how long it expects to go.
    bool m_waits = false;
    float m_waitDistance = 0.0f;
    Vec3 m_waitPlace;
    float m_waitReach = 0.0f;
    bool m_waitsOnWay = false;
    float m_freeIn = 0.0f;
    // For which ladder it waited last, how long in all, and until when. They
    // outlive plans and goals: the bot gives up by them.
    int m_waitedLadder = -1;
    float m_waited = 0.0f;
    float m_waitedAt = 0.0f;
    std::vector<Closure> m_closures;
    std::vector<StuckClock> m_clocks;
    std::vector<Landing> m_landings;
    // The last push; long ago before the first one.
    float m_pushedAt = std::numeric_limits<float>::lowest();
    Break m_break;
    // When the bot last searched for a breakable it could not see; long ago
    // before the first time.
    float m_searchedAt = std::numeric_limits<float>::lowest();
    // What of the world's brushes the plan knew.
    std::uint32_t m_plannedVersion = 0;
    // Whether it was for a bot that hostages follow.
    bool m_plannedEscorts = false;
    // The last update: whether it had the world's live state, the round, when
    // it was (long ago before the first one) and where the bot stood.
    bool m_hasLive = false;
    std::uint32_t m_round = 0;
    float m_updatedAt = std::numeric_limits<float>::lowest();
    // How long before the last update the one before it was, within bounds; of
    // updates at the same time, before the first of them.
    float m_sinceUpdate = 0.0f;
    Vec3 m_feet;
    // Where its way last led it, in degrees.
    float m_wayYaw = 0.0f;
    // Whether a wall keeps it from every place of its line.
    bool m_wallAhead = false;
    // The least that was left of its way since it last got on (infinite before), for how long
    // it has walked since, and until when it is led without a look at walls.
    float m_leastLeft = std::numeric_limits<float>::infinity();
    float m_vainSeconds = 0.0f;
    // Where its goal was when that began.
    Vec3 m_headwayGoal;
    float m_plainUntil = std::numeric_limits<float>::lowest();
    // The last run-up for a step: when it began (long ago before the first), for how long, and which way.
    float m_runUpAt = std::numeric_limits<float>::lowest();
    float m_runUpSeconds = 0.0f;
    float m_runUpYaw = 0.0f;
    // For Flight: where the bot stood in the update before, whether on the ground and
    // since when (long ago when nobody saw it land), and whether the route had it jump.
    Vec3 m_lastFeet;
    bool m_onGround = true;
    float m_groundSince = std::numeric_limits<float>::lowest();
    bool m_askedJump = false;
    Flight m_flight;
    Tries m_tries;
};

} // namespace cse::botbrain
